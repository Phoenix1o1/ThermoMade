#include "net.h"
#include <Arduino.h>
#include <WiFi.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_netif_sntp.h>
#include <esp_wifi.h>
#include <sys/time.h>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <memory>
#include <new>
#include "base_config.h"
#include "logger.h"
#include "mqtt_client.h"
#include "radio_base.h"
#include "settings.h"
#include "shared.h"
#include "timekeeper.h"

// lwIP calls this (a weak function of ESP-IDF) with the time from the internet. The timekeeper decides,
// as for every other source; the default would set the clock behind its back.
extern "C" void sntp_sync_time(struct timeval* tv) { timekeeper::offer(TimeSrc::Ntp, static_cast<uint32_t>(tv->tv_sec)); }

namespace {
using net::State;

constexpr uint32_t kHeapToConnect = 60000;     // free before a TLS connection (2 x 17 kB blocks + certificates)
constexpr size_t kTlsBlock = 17000;
constexpr uint32_t kHeapToStay = 20000;        // below this the connection is dropped: the control comes first
constexpr uint32_t kJoinTimeoutMs = 20000, kBrokerTimeoutMs = 40000;
constexpr uint32_t kStateEveryMs = 60000, kStateMinMs = 5000;
constexpr uint32_t kGoodRunS = tmy::CrashGuard::kGoodS;

RTC_NOINIT_ATTR tmy::CrashGuard g_guard;
uint32_t g_boot = 0;
TaskHandle_t g_task = nullptr;
SemaphoreHandle_t g_mtx = nullptr;             // g_cfg, g_view
tmy::NetCfg g_cfg;
net::View g_view;
std::atomic<bool> g_cfg_changed{false};
bool g_held = false;

// ---- messages from the broker (copied out of the MQTT task) ----
struct Msg { uint8_t kind; uint8_t len; char data[150]; };   // kind 0 = log/want, 1 = cmd
QueueHandle_t g_in = nullptr;
std::atomic<bool> g_mqtt_up{false}, g_mqtt_down{false};

struct Lock {
    Lock() { xSemaphoreTake(g_mtx, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(g_mtx); }
};

void setState(State s) {
    Lock l;
    if (g_view.state == s) return;
    g_view.state = s;
    Serial.printf("[net] %s\n", net::stateName(s));
}
void setError(const char* e) {
    Lock l;
    if (strcmp(g_view.last_error, e)) Serial.printf("[net] %s\n", e);
    strncpy(g_view.last_error, e, sizeof g_view.last_error - 1);
}

uint32_t freeHeap() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
uint32_t bigBlock() { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
bool roomForTls() {
    if (freeHeap() < kHeapToConnect) return false;
    void* a = malloc(kTlsBlock);
    void* b = malloc(kTlsBlock);
    const bool ok = a && b;
    free(a);
    free(b);
    return ok;
}

// JSON text in a fixed buffer; p > cap means it did not fit.
struct Json {
    char* o;
    size_t cap, p = 0;
    void add(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        va_list ap;
        va_start(ap, fmt);
        const int n = p < cap ? vsnprintf(o + p, cap - p, fmt, ap) : 0;
        va_end(ap);
        p += n > 0 ? static_cast<size_t>(n) : 0;
    }
    void num(const char* k, double v, int dec, bool ok) {
        if (ok && std::isfinite(v)) add("\"%s\":%.*f,", k, dec, v);
        else add("\"%s\":null,", k);
    }
};

// ============================================================= network task
class Task {
public:
    void run() {
        apply();
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(online_ ? 50 : 250));
            if (g_cfg_changed.exchange(false)) apply();
            if (!cfg_.enabled) break;
            const uint32_t now = millis();
            wifi(now);
            broker(now);
            health(now);
        }
        shutdown();
    }

private:
    tmy::NetCfg cfg_;
    tmy::ScanPlan plan_;
    tmy::Backoff back_;
    tmy::GateState gate_;
    enum class Wf : uint8_t { Idle, Scanning, Joining, Up } wf_ = Wf::Idle;
    uint32_t wf_ms_ = 0;
    int slot_ = -1;
    uint32_t clash_until_ms_ = 0;
    bool clash_ = false;
    bool sntp_ = false;

    esp_mqtt_client_handle_t mq_ = nullptr;
    bool online_ = false;
    uint32_t mq_ms_ = 0, online_ms_ = 0;
    char base_[24] = "";            // "tm/<device>/"

    uint32_t state_ms_ = 0;
    uint32_t state_sig_ = 0;
    bool state_due_ = false;
    tmy::Want want_;
    uint8_t want_left_ = 0;
    logger::ListReader list_;
    bool listing_ = false;
    int list_page_ = 0;
    uint32_t sent_bytes_ = 0;
    uint32_t start_ms_ = millis();
    uint8_t buf_[tmy::kPieceMax];    // one log piece, or a page of the file list, or the state

    // ---- settings
    void apply() {
        dropBroker("settings changed", false);   // first: the client points into cfg_
        if (wf_ != Wf::Idle) leaveWifi();
        {
            Lock l;
            cfg_ = g_cfg;
        }
        back_.ok();
        clash_ = false;
        settings::loadGate(&gate_);
        snprintf(base_, sizeof base_, "tm/%s/", cfg_.device);
        plan_.begin(millis());
        WiFi.persistent(false);
        WiFi.setAutoReconnect(false);          // it would scan all the time and deafen the base
        WiFi.mode(WIFI_AP_STA);                // the access point stays as it is
        esp_wifi_set_ps(WIFI_PS_NONE);
    }

    void shutdown() {
        dropBroker("switched off", false);
        leaveWifi();
        if (sntp_) esp_netif_sntp_deinit();
        sntp_ = false;
        WiFi.scanDelete();
        WiFi.mode(WIFI_AP);
        setState(State::Off);
    }

    // ---- Wi-Fi
    bool haveNet() const {
        for (const auto& n : cfg_.net)
            if (n.ssid[0]) return true;
        return false;
    }

    void leaveWifi() {
        WiFi.disconnect(false, false);
        wf_ = Wf::Idle;
        const Snapshot s = shared::read();
        if (s.seq) radio_base::setTxPower(s.cfg.wifi_tx_qdbm);   // back to the cool setting
        Lock l;
        g_view.ssid[0] = 0;
        g_view.rssi = 0;
    }

    void wifi(uint32_t now) {
        switch (wf_) {
            case Wf::Idle: {
                if (!haveNet()) { setState(State::NoConfig); return; }
                if (clash_ && static_cast<int32_t>(now - clash_until_ms_) < 0) return;
                clash_ = false;
                setState(State::Searching);
                const bool quiet = WiFi.softAPgetStationNum() == 0 && !radio_base::pairingOpen();
                const tmy::Scan k = plan_.next(now, radio_base::anyNodeAgeMs(), quiet);
                if (k == tmy::Scan::No || radio_base::pairingOpen()) return;
                const uint8_t ch = k == tmy::Scan::All ? 0 : radio_base::channel();
                if (WiFi.scanNetworks(true, false, false, 110, ch) == WIFI_SCAN_FAILED) return;
                wf_ = Wf::Scanning;
                wf_ms_ = now;
                return;
            }
            case Wf::Scanning: {
                const int n = WiFi.scanComplete();
                if (n == WIFI_SCAN_RUNNING && now - wf_ms_ < 10000) return;
                wf_ = Wf::Idle;
                int best = -1, best_slot = -1;
                for (int i = 0; i < n; ++i)
                    for (int k = 0; k < tmy::kNets; ++k)
                        if (cfg_.net[k].ssid[0] && WiFi.SSID(i) == cfg_.net[k].ssid && (best < 0 || WiFi.RSSI(i) > WiFi.RSSI(best))) {
                            best = i;
                            best_slot = k;
                        }
                if (best >= 0) {
                    slot_ = best_slot;
                    radio_base::setTxPower(cfg_.tx_qdbm);
                    const uint8_t* bssid = WiFi.BSSID(best);
                    WiFi.begin(cfg_.net[slot_].ssid, cfg_.net[slot_].pass, WiFi.channel(best), bssid);
                    wf_ = Wf::Joining;
                    wf_ms_ = now;
                    setState(State::Joining);
                }
                WiFi.scanDelete();
                return;
            }
            case Wf::Joining:
                followChannel();
                if (WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0)) {
                    const uint32_t mask = WiFi.subnetMask(), a = WiFi.localIP(), ap = WiFi.softAPIP();
                    if ((a & mask) == (ap & mask) || (a & 0x00FFFFFFu) == (ap & 0x00FFFFFFu)) {
                        setError("the Wi-Fi uses 192.168.4.x like the thermostat: change it on the router");
                        leaveWifi();
                        clash_ = true;
                        clash_until_ms_ = now + 15u * 60000u;
                        setState(State::AddressClash);
                        return;
                    }
                    wf_ = Wf::Up;
                    joined();
                } else if (now - wf_ms_ > kJoinTimeoutMs) {
                    setError(WiFi.status() == WL_CONNECT_FAILED ? "Wi-Fi password refused" : "Wi-Fi did not answer");
                    leaveWifi();
                }
                return;
            case Wf::Up:
                if (WiFi.status() != WL_CONNECTED) {
                    // stay on this channel: going back would make the node search twice per visit
                    dropBroker("Wi-Fi lost", false);
                    leaveWifi();
                    plan_.begin(now);
                    return;
                }
                followChannel();
                return;
        }
    }

    void followChannel() {
        uint8_t ch = 0;
        wifi_second_chan_t second;
        if (esp_wifi_get_channel(&ch, &second) != ESP_OK || ch == radio_base::channel() || wf_ != Wf::Up) return;
        radio_base::setChannel(ch);
        Request r;
        r.type = ReqType::SetApChannel;
        r.i = ch;
        r.remote = true;                       // not a person's change
        shared::postRequest(r, 100);
    }

    void joined() {
        followChannel();
        {
            Lock l;
            strncpy(g_view.ssid, cfg_.net[slot_].ssid, sizeof g_view.ssid - 1);
        }
        Serial.printf("[net] on '%s', %s, channel %u, %d dBm\n", cfg_.net[slot_].ssid, WiFi.localIP().toString().c_str(),
                      radio_base::channel(), WiFi.RSSI());
        if (!sntp_) {
            esp_sntp_config_t c = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            sntp_ = esp_netif_sntp_init(&c) == ESP_OK;
        } else {
            esp_netif_sntp_start();
        }
        back_.ok();
    }

    // ---- broker
    static void onMqtt(void*, esp_event_base_t, int32_t id, void* data) {
        const auto* e = static_cast<esp_mqtt_event_handle_t>(data);
        if (id == MQTT_EVENT_CONNECTED) g_mqtt_up = true;
        else if (id == MQTT_EVENT_DISCONNECTED) g_mqtt_down = true;
        else if (id == MQTT_EVENT_ERROR && e->error_handle) {
            if (e->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) setError("the VPS refused the login");
            else if (e->error_handle->esp_tls_cert_verify_flags) setError("the VPS certificate does not match");
        } else if (id == MQTT_EVENT_DATA) {
            Msg m;
            if (e->data_len != e->total_data_len || e->data_len <= 0 || e->data_len > static_cast<int>(sizeof m.data)) return;
            const char* t = e->topic;
            const int n = e->topic_len;
            if (n >= 4 && !memcmp(t + n - 4, "/cmd", 4)) m.kind = 1;
            else if (n >= 9 && !memcmp(t + n - 9, "/log/want", 9)) m.kind = 0;
            else return;
            m.len = static_cast<uint8_t>(e->data_len);
            memcpy(m.data, e->data, static_cast<size_t>(e->data_len));
            xQueueSend(g_in, &m, 0);
        }
    }

    const char* topic(const char* leaf) {
        static char t[48];
        snprintf(t, sizeof t, "%s%s", base_, leaf);
        return t;
    }

    void dropBroker(const char* why, bool failed) {
        if (mq_) {
            esp_mqtt_client_destroy(mq_);      // stops its task and frees the TLS memory
            mq_ = nullptr;
            if (why) Serial.printf("[net] VPS connection closed: %s\n", why);
        }
        online_ = false;
        want_left_ = 0;
        listing_ = false;
        list_.reset();
        if (g_in) xQueueReset(g_in);
        g_mqtt_up = g_mqtt_down = false;
        if (failed) back_.fail(millis());
    }

    void broker(uint32_t now) {
        if (wf_ != Wf::Up) return;
        if (!mq_) {
            if (!cfg_.brokerReady()) { setState(State::NoBroker); return; }
            setState(State::Connecting);
            if (!back_.ready(now)) return;
            if (!timekeeper::valid() && now - wf_ms_ < 15000) return;   // give the clock a moment
            if (!roomForTls()) {
                setError("not enough free memory for a secure connection");
                back_.fail(now);
                return;
            }
            connect(now);
            return;
        }
        if (g_mqtt_up.exchange(false)) {
            online_ = true;
            online_ms_ = now;
            back_.ok();
            setState(State::Online);
            setError("");
            esp_mqtt_client_subscribe_single(mq_, topic("log/want"), 0);
            esp_mqtt_client_subscribe_single(mq_, topic("cmd"), 1);
            esp_mqtt_client_publish(mq_, topic("online"), "1", 1, 1, 1);
            state_ms_ = now - kStateEveryMs;
        }
        if (g_mqtt_down.exchange(false)) { dropBroker("lost", true); return; }
        if (!online_) {
            if (now - mq_ms_ > kBrokerTimeoutMs) { setError("the VPS does not answer"); dropBroker("timeout", true); }
            return;
        }
        Msg m;
        while (xQueueReceive(g_in, &m, 0) == pdTRUE) {
            if (m.kind == 1) command(m);
            else wantMsg(m);
        }
        sendState(now);
        if (listing_) sendList();
        else if (want_left_) sendPiece();
    }

    void connect(uint32_t now) {
        static char will[48];
        snprintf(will, sizeof will, "%sonline", base_);
        esp_mqtt_client_config_t c = {};
        c.broker.address.hostname = cfg_.host;
        c.broker.address.port = cfg_.port;
        c.broker.address.transport = MQTT_TRANSPORT_OVER_SSL;
        c.broker.verification.certificate = cfg_.ca;      // our own authority only; the name is checked too
        c.credentials.username = cfg_.user;
        c.credentials.client_id = cfg_.device;
        c.credentials.authentication.password = cfg_.pass;
        c.session.last_will.topic = will;
        c.session.last_will.msg = "0";
        c.session.last_will.msg_len = 1;
        c.session.last_will.qos = 1;
        c.session.last_will.retain = 1;
        c.session.keepalive = 60;
        c.network.disable_auto_reconnect = true;          // Backoff decides
        c.network.timeout_ms = 15000;
        c.task.priority = 1;
        c.task.stack_size = 6144;
        c.buffer.size = 512;
        c.buffer.out_size = tmy::kPieceMax + 64;
        c.outbox.limit = 4096;
        mq_ms_ = now;
        mq_ = esp_mqtt_client_init(&c);
        if (!mq_) { setError("cannot start the MQTT client"); back_.fail(now); return; }
        esp_mqtt_client_register_event(mq_, MQTT_EVENT_ANY, &Task::onMqtt, nullptr);
        if (esp_mqtt_client_start(mq_) != ESP_OK) dropBroker("start failed", true);
    }

    void publish(const char* leaf, const void* d, size_t n, int qos, bool retain) {
        if (mq_) esp_mqtt_client_publish(mq_, topic(leaf), static_cast<const char*>(d), static_cast<int>(n), qos, retain ? 1 : 0);
    }

    // ---- remote requests
    void command(const Msg& m) {
        tmy::Cmd c;
        char a[96];
        if (!tmy::parseCmd(m.data, m.len, &c)) {
            publish("ack", "0;bad_format", 12, 1, false);
            return;
        }
        const uint32_t now = timekeeper::now();
        const TimeSrc src = timekeeper::source();
        const bool clock_ok = src == TimeSrc::Ntp || src == TimeSrc::Manual || src == TimeSrc::NodeRtc;
        const bool repeated = c.seq == gate_.last_seq;
        tmy::Verdict v = tmy::checkCmd(c, gate_, now, clock_ok, shared::lastLocalChange());
        if (!repeated && v == tmy::Verdict::Applied) {
            // remembered first: after a reset at the wrong moment a request is lost, never done twice
            const tmy::GateState before = gate_;
            tmy::commitCmd(c, v, now, &gate_);
            if (!settings::saveGate(gate_) || !post(c)) {
                gate_ = before;
                settings::saveGate(gate_);
                v = tmy::Verdict::Busy;
            } else {
                snprintf(a, sizeof a, "remote request: type %u value %.1f", static_cast<unsigned>(c.type), c.value);
                logger::text(a, now);
            }
            state_due_ = true;
        } else if (!repeated) {
            const uint64_t seq = gate_.last_seq;
            tmy::commitCmd(c, v, now, &gate_);
            if (gate_.last_seq != seq) settings::saveGate(gate_);
        }
        const int n = snprintf(a, sizeof a, "%llu;%s", static_cast<unsigned long long>(c.seq), tmy::verdictName(v));
        publish("ack", a, static_cast<size_t>(n), 1, false);
        Serial.printf("[net] request %s\n", a);
    }

    static bool post(const tmy::Cmd& c) {
        Request r;
        r.remote = true;
        switch (c.type) {
            case tmy::CmdType::Mode: r.type = ReqType::SetMode; r.i = static_cast<int32_t>(c.value); break;
            case tmy::CmdType::Setpoint: r.type = ReqType::SetSetpoint; r.d = c.value; break;
            case tmy::CmdType::Arrive: r.type = ReqType::Arrive; break;
            case tmy::CmdType::Boost: r.type = ReqType::StartBoost; r.i = static_cast<int32_t>(c.value); break;
            case tmy::CmdType::Stop: r.type = ReqType::StopBoost; break;
            case tmy::CmdType::Window: r.type = ReqType::ResumeWindow; break;
            case tmy::CmdType::Return: r.type = ReqType::SetReturn; r.u = static_cast<uint32_t>(c.value); break;
            case tmy::CmdType::ReturnCancel: r.type = ReqType::CancelReturn; break;
        }
        return shared::postRequest(r, 200);
    }

    // ---- state
    static uint32_t signature(const Snapshot& s) {   // what is worth telling at once
        const tmc::Status& t = s.st;
        uint32_t h = static_cast<uint32_t>(s.mode) | (t.valve_open ? 8u : 0u) | (t.boost ? 16u : 0u) | (t.arrival ? 32u : 0u) |
                     (t.limp ? 64u : 0u) | (t.window_open ? 128u : 0u) | (static_cast<uint32_t>(t.alarms) << 8) | (s.sd_ok ? 1u << 24 : 0u);
        h = h * 31u + static_cast<uint32_t>(std::lround(t.sp * 10.0));
        return h * 31u + s.ret.at + s.ret.started;
    }

    void sendState(uint32_t now) {
        const uint32_t since = now - state_ms_;
        if (since < kStateMinMs) return;
        const Snapshot s = shared::read();
        if (s.seq == 0) return;
        const uint32_t sig = signature(s);
        if (since < kStateEveryMs && sig == state_sig_ && !state_due_) return;
        state_ms_ = now;
        state_sig_ = sig;
        state_due_ = false;
        const tmc::Status& t = s.st;
        const tmc::FusionOut& f = t.fusion;
        Json j{reinterpret_cast<char*>(buf_), sizeof buf_};
        j.add("{\"v\":1,\"ts\":%lu,\"clock\":%u,\"fw\":\"%d.%d\",\"boot\":%lu,\"up\":%lu,\"reset\":\"%s\",",
            static_cast<unsigned long>(timekeeper::now()), static_cast<unsigned>(s.time_src), TM_FW_MAJOR, TM_FW_MINOR,
            static_cast<unsigned long>(g_boot), static_cast<unsigned long>(t.uptime_ms / 1000u), s.reset_reason);
        j.num("t", f.t_c, 2, f.src != tmc::TempSource::None);
        j.num("t_room", f.t_room, 2, f.room_ok);
        j.num("t_base", f.t_base_corr, 2, f.base_ok);
        j.num("rh", f.rh_room, 1, f.rh_room >= 0);
        j.num("dew", t.dew_point_c, 1, f.rh_room >= 0);
        j.num("sp", t.sp, 2, t.heating_enabled);
        j.num("u", t.u, 3, true);
        j.add("\"mode\":%u,\"period\":%u,\"valve\":%d,\"boost\":%d,\"arrival\":%d,\"limp\":%d,\"held\":%d,\"window\":%d,\"sim\":%d,",
            static_cast<unsigned>(s.mode), static_cast<unsigned>(t.period), t.valve_open, t.boost, t.arrival, t.limp, t.held,
            t.window_open, s.sim.active);
        j.add("\"billed_s\":%lu,\"pulses\":%lu,\"alarms\":%u,\"hum\":%u,", static_cast<unsigned long>(t.billed_today_s),
            static_cast<unsigned long>(t.pulses_today), t.alarms, static_cast<unsigned>(t.humidity));
        j.add("\"node_age\":%ld,\"node_rssi\":%d,\"node_err\":%d,", s.node_age_s == UINT32_MAX ? -1L : static_cast<long>(s.node_age_s),
            s.node_rssi, s.node.valid && s.node.sensor_error);
        j.num("node_bat", s.node.battery_pct, 0, s.node.valid && s.node.battery_pct >= 0);
        j.add("\"ret_at\":%lu,\"ret_on\":%u,\"wifi\":%d,\"ch\":%u,\"chip\":%.0f,\"heap\":%lu,\"heap_min\":%lu,\"heap_big\":%lu,",
            static_cast<unsigned long>(s.ret.at), s.ret.started, WiFi.RSSI(), radio_base::channel(), static_cast<double>(s.chip_c),
            static_cast<unsigned long>(freeHeap()), static_cast<unsigned long>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
            static_cast<unsigned long>(bigBlock()));
        j.add("\"card\":\"%08lx\",\"files\":{", static_cast<unsigned long>(logger::cardId()));
        for (int i = 0, n = 0; i < 2; ++i) {
            const logger::CurFile c = logger::current(i);
            if (c.name[0]) j.add("%s\"%s\":%lu", n++ ? "," : "", c.name, static_cast<unsigned long>(c.size));
        }
        j.add("}}");
        if (j.p < sizeof buf_) publish("state", buf_, j.p, 0, true);
        else setError("state message too long");
    }

    // ---- log files
    void wantMsg(const Msg& m) {
        tmy::Want w;
        switch (tmy::parseWant(m.data, m.len, &w)) {
            case tmy::WantKind::List:
                list_.reset();
                listing_ = true;
                list_page_ = 0;
                break;
            case tmy::WantKind::File:
                want_ = w;                     // the newest request replaces an older one
                want_left_ = w.count;
                break;
            case tmy::WantKind::Bad: break;
        }
    }

    void sendList() {   // "<card>;<page>;<last 0/1>\n" + "name;size\n" lines
        char* o = reinterpret_cast<char*>(buf_);
        bool last = false;
        const uint32_t card = logger::cardId();
        constexpr size_t kHead = 32;
        char files[tmy::kPieceData - kHead];
        if (!card || !list_.next(files, sizeof files, &last)) {
            listing_ = false;                  // no card: the VPS asks again later
            list_.reset();
            return;
        }
        const int n = snprintf(o, sizeof buf_, "%08lx;%d;%d\n%s", static_cast<unsigned long>(card), list_page_++, last ? 1 : 0, files);
        publish("log/list", o, static_cast<size_t>(n), 0, false);
        if (last) listing_ = false;
    }

    void sendPiece() {
        if (want_.card != logger::cardId()) { want_left_ = 0; return; }   // another card: the state tells the VPS
        const size_t nl = strlen(want_.name);
        uint8_t* data = buf_ + tmy::kPieceHeader + nl;
        const int n = logger::readPiece(want_.name, want_.offset, data, tmy::kPieceData);
        if (n <= 0) { want_left_ = 0; return; }
        const size_t len = tmy::buildPiece(buf_, sizeof buf_, want_.card, want_.name, want_.offset, data, static_cast<size_t>(n));
        publish("log/data", buf_, len, 0, false);
        want_.offset += static_cast<uint32_t>(n);
        --want_left_;
        sent_bytes_ += static_cast<uint32_t>(n);
        if (n < static_cast<int>(tmy::kPieceData)) want_left_ = 0;        // end of the file
    }

    // ---- memory, view, crash guard
    void health(uint32_t now) {
        if (online_ && freeHeap() < kHeapToStay) {
            setError("memory low: connection closed");
            logger::text("net: memory low; connection closed", timekeeper::now());
            dropBroker("low memory", true);
        }
        if ((now - start_ms_) / 1000u > kGoodRunS) g_guard.good();
        Lock l;
        g_view.rssi = wf_ == Wf::Up ? static_cast<int8_t>(WiFi.RSSI()) : 0;
        g_view.channel = radio_base::channel();
        g_view.online_s = online_ ? (now - online_ms_) / 1000u : 0;
        g_view.retry_s = back_.leftS(now);
        g_view.sent_kb = sent_bytes_ / 1024u;
        g_view.min_heap = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        g_view.big_block = bigBlock();
    }
};

void taskMain(void*) {
    for (;;) {
        g_guard.started();
        Task* t = new (std::nothrow) Task();
        if (t) {
            t->run();                          // returns when switched off
            delete t;
        }
        g_guard.stopped();
        {
            Lock l;
            if (!g_cfg.enabled || !t) {
                g_task = nullptr;
                break;
            }
        }
    }
    vTaskDelete(nullptr);
}

void startTask() {   // with the lock held
    if (g_task || !g_cfg.enabled || g_held) return;
    if (!g_in) g_in = xQueueCreate(6, sizeof(Msg));
    if (!g_in || xTaskCreatePinnedToCore(taskMain, "net", 8192, nullptr, 1, &g_task, 0) != pdPASS) {
        g_task = nullptr;
        strcpy(g_view.last_error, "not enough memory for the network task");
    }
}

// A copy to change (3 kB: on the heap, the screen task has a small stack). Null: no memory.
std::unique_ptr<tmy::NetCfg> draft() { return std::unique_ptr<tmy::NetCfg>(new (std::nothrow) tmy::NetCfg(g_cfg)); }

bool store(const tmy::NetCfg& c) {   // with the lock held
    if (!settings::saveNet(c)) return false;
    g_cfg = c;
    g_cfg_changed = true;
    startTask();
    return true;
}
}  // namespace

namespace net {

void begin(uint32_t boot, bool crashed) {
    g_boot = boot;
    g_mtx = xSemaphoreCreateMutex();
    g_cfg = settings::loadNet();
    g_held = g_guard.atBoot(crashed);
    if (!g_cfg.enabled) return;
    if (g_held) {
        g_view.state = State::Held;
        Serial.println("[net] OFF after 3 crashes in a row: 'net on' to try again (automatic after 24 h)");
        logger::text("net: kept off after 3 crashes", timekeeper::now());
        return;
    }
    Lock l;
    startTask();
}

View view() {
    if (!g_mtx) return View{};
    if (g_held && millis() / 1000u > tmy::CrashGuard::kHoldS) {   // polled by the screen task
        Lock l;
        g_held = false;
        g_guard.good();
        startTask();
    }
    Lock l;
    return g_view;
}

const char* stateName(State s) {
    switch (s) {
        case State::Off: return "off";
        case State::Held: return "held";
        case State::NoConfig: return "no_wifi_configured";
        case State::Searching: return "searching";
        case State::Joining: return "joining";
        case State::AddressClash: return "address_clash";
        case State::NoBroker: return "no_vps_configured";
        case State::Connecting: return "connecting";
        case State::Online: return "online";
    }
    return "?";
}

void stateIt(const View& v, char* out, size_t n) {
    switch (v.state) {
        case State::Off: snprintf(out, n, "Spenta"); break;
        case State::Held: snprintf(out, n, "Fermata dopo 3 blocchi: ACCENDI per riprovare"); break;
        case State::NoConfig: snprintf(out, n, "Manca il Wi-Fi: pagina 192.168.4.1"); break;
        case State::Searching: snprintf(out, n, "Cerco il Wi-Fi di casa"); break;
        case State::Joining: snprintf(out, n, "Mi collego al Wi-Fi..."); break;
        case State::AddressClash: snprintf(out, n, "Il router usa 192.168.4.x: va cambiato"); break;
        case State::NoBroker: snprintf(out, n, "Wi-Fi ok, manca il server"); break;
        case State::Connecting:
            if (v.retry_s) snprintf(out, n, "Server non raggiunto, riprovo tra %lu min", static_cast<unsigned long>((v.retry_s + 59) / 60));
            else snprintf(out, n, "Wi-Fi ok, chiamo il server...");
            break;
        case State::Online: snprintf(out, n, "Collegata al server"); break;
    }
}

Shown shown() {
    Lock l;
    Shown s;
    s.enabled = g_cfg.enabled;
    s.ready = g_cfg.brokerReady();
    strcpy(s.device, g_cfg.device);
    strcpy(s.host, g_cfg.host);
    s.port = g_cfg.port;
    for (int i = 0; i < tmy::kNets; ++i) strcpy(s.ssid[i], g_cfg.net[i].ssid);
    return s;
}

bool setEnabled(bool on) {
    Lock l;
    if (on) {
        g_held = false;
        g_guard.good();
    }
    auto c = draft();
    if (!c) return false;
    c->enabled = on ? 1 : 0;
    if (!on) g_view = View{};
    return store(*c);
}

bool setWifi(int slot, const char* ssid, const char* pass, char* err, size_t n) {
    if (slot < 0 || slot >= tmy::kNets || !ssid || strlen(ssid) > 32) { snprintf(err, n, "bad network name"); return false; }
    const size_t pl = pass ? strlen(pass) : 0;
    if (ssid[0] && pl != 0 && (pl < 8 || pl > 63)) { snprintf(err, n, "password: 8 to 63 characters"); return false; }
    Lock l;
    auto c = draft();
    if (!c) { snprintf(err, n, "no memory"); return false; }
    // same name and no password given: keep the stored one
    const bool keep = ssid[0] && pl == 0 && !strcmp(c->net[slot].ssid, ssid);
    strcpy(c->net[slot].ssid, ssid);
    if (!keep) strcpy(c->net[slot].pass, ssid[0] && pl ? pass : "");
    const bool ok = store(*c);
    snprintf(err, n, ok ? "saved" : "storage full");
    return ok;
}

bool setBrokerText(const char* text, char* err, size_t n) {
    Lock l;
    auto c = draft();
    if (!c) { snprintf(err, n, "no memory"); return false; }
    if (!tmy::parseConfigText(text, c.get(), err, n)) return false;
    const bool ok = store(*c);
    snprintf(err, n, ok ? "saved" : "storage full");
    return ok;
}

bool setHost(const char* host, uint16_t port, char* err, size_t n) {
    if (!tmy::hostOk(host) || port == 0) { snprintf(err, n, "bad address"); return false; }
    Lock l;
    auto c = draft();
    if (!c) { snprintf(err, n, "no memory"); return false; }
    strcpy(c->host, host);
    c->port = port;
    const bool ok = store(*c);
    snprintf(err, n, ok ? "saved" : "storage full");
    return ok;
}

}  // namespace net
