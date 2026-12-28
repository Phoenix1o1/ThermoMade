#include "radio_base.h"
#include <Arduino.h>
#include <atomic>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_idf_version.h>
#include <esp_now.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include "base_config.h"
#include "shared.h"
#include "timekeeper.h"
#include "tm_netkey.h"
#include "tm_protocol.h"
#include "tm_util.h"

namespace {
struct RxItem {
    uint8_t mac[6];
    int8_t rssi;
    int len;
    uint8_t data[tmp::kMaxFrame];
};

struct NodeEntry {
    bool used = false;
    uint8_t mac[6] = {};
    uint8_t role = tmp::kRoleNone;
    uint32_t last_boot = 0;      // newest boot counter seen (persisted in "boots": replay guard)
    // runtime only
    bool seq_valid = false;      // last_seq known (false after a base restart)
    uint16_t last_seq = 0;
    uint8_t pending_cmd = 0;     // tmp::CmdCode to send after the next ACK, 0 = none
    uint8_t cmd_tries = 0;       // reboot/OTA are repeated on the next reports until the node restarts (max 3)
    uint32_t last_rx_ms = 0;
    bool heard = false;
    int8_t rssi = 0;
    uint32_t pending_nonce = 0;  // base_nonce of the last HelloAck (lets a wiped node back in)
    // health, from the last accepted telemetry
    radio_base::NodeInfo info;
};

// v2 layout: the boot counter travels with its node (v1 kept them in two arrays that could get
// out of step when a node in the middle was removed).
struct StoredNodes {
    uint8_t count;
    struct { uint8_t mac[6]; uint8_t role; uint32_t last_boot; } n[cfg::kMaxNodes];
};
struct StoredNodesV1 {
    uint8_t count;
    struct { uint8_t mac[6]; uint8_t role; } n[cfg::kMaxNodes];
};

QueueHandle_t g_rxq = nullptr;
NodeEntry g_nodes[cfg::kMaxNodes];
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
uint8_t g_net_id = 0;
std::atomic<uint8_t> g_channel{1};   // the real one: it follows the router while the base is on a Wi-Fi (net.cpp)
uint8_t g_ap_mac[6] = {};
volatile uint32_t g_pair_until_ms = 0;
volatile bool g_pair_open = false;
std::atomic<bool> g_forget_req{false};          // forgetAll() from another task: done by the radio task
std::atomic<uint32_t> g_tx_fail{0};

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
void onSent(const esp_now_send_info_t* /*info*/, esp_now_send_status_t status) {
#else
void onSent(const uint8_t* /*mac*/, esp_now_send_status_t status) {
#endif
    if (status != ESP_NOW_SEND_SUCCESS) ++g_tx_fail;
}

void onRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    if (!info || !data || len <= 0 || len > tmp::kMaxFrame || !g_rxq) return;
    RxItem it;
    memcpy(it.mac, info->src_addr, 6);
    it.rssi = info->rx_ctrl ? static_cast<int8_t>(info->rx_ctrl->rssi) : 0;
    it.len = len;
    memcpy(it.data, data, static_cast<size_t>(len));
    xQueueSend(g_rxq, &it, 0);
}

bool ensurePeer(const uint8_t* mac) {
    if (esp_now_is_peer_exist(mac)) return true;
    esp_now_peer_info_t p = {};
    memcpy(p.peer_addr, mac, 6);
    p.channel = 0;
    p.ifidx = WIFI_IF_AP;   // the base talks on its soft-AP interface
    p.encrypt = false;
    return esp_now_add_peer(&p) == ESP_OK;
}

void saveNodes() {
    StoredNodes s = {};
    portENTER_CRITICAL(&g_mux);
    for (int i = 0; i < cfg::kMaxNodes; ++i) {
        if (!g_nodes[i].used) continue;
        memcpy(s.n[s.count].mac, g_nodes[i].mac, 6);
        s.n[s.count].role = g_nodes[i].role;
        s.n[s.count].last_boot = g_nodes[i].last_boot;
        ++s.count;
    }
    portEXIT_CRITICAL(&g_mux);
    Preferences pr;
    pr.begin("tmnodes", false);
    pr.putBytes("nodes2", &s, sizeof s);
    pr.end();
}

void loadNodes() {
    StoredNodes s = {};
    Preferences pr;
    pr.begin("tmnodes", true);
    size_t n = pr.getBytes("nodes2", &s, sizeof s);
    if (n != sizeof s) {   // migrate v1: "nodes" + "boots" (positions as they were, best effort)
        StoredNodesV1 v1 = {};
        uint32_t b[cfg::kMaxNodes] = {};
        const bool ok = pr.getBytes("nodes", &v1, sizeof v1) == sizeof v1 && v1.count <= cfg::kMaxNodes;
        const bool okb = pr.getBytes("boots", b, sizeof b) == sizeof b;
        if (ok) {
            s.count = v1.count;
            for (int i = 0; i < v1.count; ++i) {
                memcpy(s.n[i].mac, v1.n[i].mac, 6);
                s.n[i].role = v1.n[i].role;
                s.n[i].last_boot = okb ? b[i] : 0;
            }
            n = sizeof s;
        }
    }
    pr.end();
    if (n != sizeof s || s.count > cfg::kMaxNodes) return;
    for (int i = 0; i < s.count; ++i) {
        g_nodes[i].used = true;
        memcpy(g_nodes[i].mac, s.n[i].mac, 6);
        g_nodes[i].role = s.n[i].role;
        g_nodes[i].last_boot = s.n[i].last_boot;
    }
}

int findNode(const uint8_t* mac) {
    for (int i = 0; i < cfg::kMaxNodes; ++i)
        if (g_nodes[i].used && memcmp(g_nodes[i].mac, mac, 6) == 0) return i;
    return -1;
}

int addNode(const uint8_t* mac) {
    bool have_room = false;
    for (auto& n : g_nodes) have_room |= n.used && n.role == tmp::kRoleRoom;
    for (int i = 0; i < cfg::kMaxNodes; ++i) {
        if (g_nodes[i].used) continue;
        portENTER_CRITICAL(&g_mux);
        g_nodes[i] = NodeEntry{};
        g_nodes[i].used = true;
        memcpy(g_nodes[i].mac, mac, 6);
        g_nodes[i].role = have_room ? tmp::kRoleBathroom : tmp::kRoleRoom;   // first node = room
        portEXIT_CRITICAL(&g_mux);
        saveNodes();
        return i;
    }
    return -1;
}

// Sign and send one frame (body of `body_len` bytes in a buffer of `cap`).
void sendSealed(const uint8_t* mac, void* frame, size_t body_len, size_t cap) {
    const size_t n = tmp::seal(static_cast<uint8_t*>(frame), body_len, cap, g_ap_mac, netKey());
    if (n) esp_now_send(mac, static_cast<const uint8_t*>(frame), n);
}

uint8_t timeSrcWire() {
    switch (timekeeper::source()) {
        case TimeSrc::Ntp:                              // as good as the phone: the node sets its RTC
        case TimeSrc::Manual: return tmp::kTimePhone;
        case TimeSrc::NodeRtc: return tmp::kTimeNodeRtc;
        default: return tmp::kTimeNone;   // SD backup: approximate, never copied into a node RTC
    }
}

void sendAck(const uint8_t* mac, uint8_t role, uint32_t boot, uint16_t seq) {
    const Snapshot s = shared::read();
    struct { tmp::Ack a; uint8_t tag[tmp::kTagLen]; } f = {};
    tmp::Ack& a = f.a;
    tmp::initHeader(a.h, tmp::kAck, g_net_id, seq);   // echo: the node only takes the ACK of its last report
    a.echo_boot = boot;
    a.unix_time = timekeeper::now();
    a.time_src = a.unix_time ? timeSrcWire() : static_cast<uint8_t>(tmp::kTimeNone);
    a.role = role;
    a.report_s = cfg::kReportS;
    a.setpoint = s.seq ? tmp::toCenti(s.st.sp) : INT16_MIN;
    a.control_t = s.seq && s.st.fusion.src != tmc::TempSource::None ? tmp::toCenti(s.st.fusion.t_c) : INT16_MIN;
    a.valve = s.st.valve_open ? 1 : (s.st.lockout_s > 0 ? 2 : 0);
    a.next_s = s.st.next_action_s > 0xFFFE ? 0xFFFF : static_cast<uint16_t>(s.st.next_action_s);
    a.mode = static_cast<uint8_t>(s.mode);
    a.alarms = static_cast<uint8_t>(s.st.alarms & 0xFF);
    sendSealed(mac, &f, sizeof a, sizeof f);
}

void sendCmd(const uint8_t* mac, uint8_t cmd, uint32_t boot, uint16_t seq) {
    struct { tmp::Cmd c; uint8_t tag[tmp::kTagLen]; } f = {};
    tmp::initHeader(f.c.h, tmp::kCmd, g_net_id, seq);
    f.c.echo_boot = boot;
    f.c.echo_seq = seq;
    f.c.cmd = cmd;
    sendSealed(mac, &f, sizeof f.c, sizeof f);
}

void removeNode(int idx) {
    esp_now_del_peer(g_nodes[idx].mac);
    portENTER_CRITICAL(&g_mux);
    g_nodes[idx] = NodeEntry{};
    portEXIT_CRITICAL(&g_mux);
    saveNodes();
}

void handle(const RxItem& it) {
    union { tmp::Hello hello; tmp::Telemetry tel; } u;
    // only frames signed with our key (protocol v2): a node built with another TM_NET_KEY is ignored
    const uint8_t type = tmp::unseal(it.data, it.len, it.mac, netKey(), 0, &u, sizeof u);
    if (type == tmp::kHello) {
        int idx = findNode(it.mac);
        if (idx < 0) {
            if (!g_pair_open) return;               // strangers only during the pairing window
            idx = addNode(it.mac);
            if (idx < 0) return;
            Serial.printf("[radio] paired new node %02X:%02X:%02X:%02X:%02X:%02X role %u\n", it.mac[0], it.mac[1],
                          it.mac[2], it.mac[3], it.mac[4], it.mac[5], g_nodes[idx].role);
        }
        ensurePeer(it.mac);
        struct { tmp::HelloAck a; uint8_t tag[tmp::kTagLen]; } f = {};
        tmp::initHeader(f.a.h, tmp::kHelloAck, g_net_id, 0);
        memcpy(f.a.base_mac, g_ap_mac, 6);
        f.a.channel = g_channel;
        f.a.role = g_nodes[idx].role;
        f.a.nonce = u.hello.nonce;   // the node only takes the answer to its own HELLO
        f.a.base_nonce = esp_random() | 1u;
        g_nodes[idx].pending_nonce = f.a.base_nonce;
        sendSealed(it.mac, &f, sizeof f.a, sizeof f);
        return;
    }
    if (type != tmp::kTelemetry || u.tel.h.net_id != g_net_id) return;
    const int idx = findNode(it.mac);
    if (idx < 0) return;                            // not one of ours
    NodeEntry& n = g_nodes[idx];
    const uint32_t now = millis();
    const uint32_t boot = u.tel.boot;
    const uint16_t seq = u.tel.h.seq;
    // Freshness (replay guard, tmp::checkFreshness): newer (boot, seq) than the last one, or the
    // same frame again (a retransmission: ACK again, don't count twice). After a base restart the
    // seq is unknown, so any seq of the stored boot (or a newer boot) is accepted once. A node
    // whose boot counter went back (memory wiped) is accepted only with the nonce of our HelloAck.
    int16_t nlo = 0, nhi = 0;
    const bool has_nonce = tmp::findReading(u.tel, tmp::kBaseNonce, 0, &nlo) && tmp::findReading(u.tel, tmp::kBaseNonce, 1, &nhi);
    const uint32_t nonce = static_cast<uint32_t>(static_cast<uint16_t>(nlo)) | (static_cast<uint32_t>(static_cast<uint16_t>(nhi)) << 16);
    tmp::Freshness fr;
    fr.valid = n.seq_valid;
    fr.last_boot = n.last_boot;
    fr.last_seq = n.last_seq;
    fr.pending_nonce = n.pending_nonce;
    const tmp::Accept acc = tmp::checkFreshness(fr, boot, seq, has_nonce, nonce);
    if (acc == tmp::Accept::Old) {
        Serial.printf("[radio] old frame ignored (boot %lu seq %u, last %lu/%u)\n", static_cast<unsigned long>(boot),
                      seq, static_cast<unsigned long>(n.last_boot), n.last_seq);
        return;
    }
    if (acc == tmp::Accept::Reset)
        Serial.printf("[radio] node boot counter went back (%lu -> %lu): accepted with our HelloAck nonce\n",
                      static_cast<unsigned long>(n.last_boot), static_cast<unsigned long>(boot));
    const bool dup = acc == tmp::Accept::Duplicate;
    const bool new_boot = boot != n.last_boot;
    portENTER_CRITICAL(&g_mux);
    n.seq_valid = true;
    n.last_boot = boot;
    n.last_seq = seq;
    n.last_rx_ms = now;
    n.heard = true;
    n.rssi = it.rssi;
    if (acc != tmp::Accept::Duplicate) n.pending_nonce = 0;
    {   // node health for the UI, the web page and the log
        radio_base::NodeInfo& ni = n.info;
        int16_t v = 0;
        ni.valid = true;
        ni.node_type = u.tel.node_type;
        ni.fw_major = u.tel.fw_major;
        ni.fw_minor = u.tel.fw_minor;
        ni.uptime_min = u.tel.uptime_min;
        ni.boot = boot;
        ni.sensor_error = (u.tel.status & tmp::kStSensorError) != 0;
        ni.has_rtc = (u.tel.status & tmp::kStRtcPresent) != 0;
        ni.low_battery = (u.tel.status & tmp::kStLowBattery) != 0;
        ni.battery_mv = u.tel.battery_mv;
        ni.battery_pct = tmp::findReading(u.tel, tmp::kBatteryPct, 0, &v) ? static_cast<int8_t>(v) : -1;
        ni.err_streak = tmp::findReading(u.tel, tmp::kSensorErrors, 0, &v) ? static_cast<uint16_t>(v) : (ni.sensor_error ? 1 : 0);
        ni.err_total = tmp::findReading(u.tel, tmp::kSensorErrors, 1, &v) ? static_cast<uint16_t>(v) : 0;
        ni.rssi = it.rssi;
    }
    if (new_boot && (n.pending_cmd == tmp::kCmdReboot || n.pending_cmd == tmp::kCmdOta)) n.pending_cmd = 0;   // done
    const uint8_t cmd = n.pending_cmd;
    // Commands are not acknowledged and one can be lost: reboot / OTA stay pending for up to 3
    // reports, until the node restarts (new boot counter). Identify and forget go once.
    const bool repeat = (cmd == tmp::kCmdReboot || cmd == tmp::kCmdOta) && ++n.cmd_tries < 3;
    if (!repeat) {
        n.pending_cmd = 0;
        n.cmd_tries = 0;
    }
    portEXIT_CRITICAL(&g_mux);
    if (new_boot) saveNodes();                      // once per node restart (boot counter)
    ensurePeer(it.mac);
    sendAck(it.mac, n.role, boot, seq);
    if (cmd) {
        sendCmd(it.mac, cmd, boot, seq);
        Serial.printf("[radio] command %u sent to the node\n", cmd);
        if (cmd == tmp::kCmdForget) {               // the node forgets the base: the base forgets it too
            removeNode(idx);
            return;
        }
    }
    if (dup) return;

    if ((u.tel.status & tmp::kStRtcValid) && tmu::plausibleUnix(u.tel.rtc_time))
        timekeeper::offer(TimeSrc::NodeRtc, u.tel.rtc_time);

    int16_t t = 0, rh = 0;
    if (!(u.tel.status & tmp::kStSensorError) && tmp::findReading(u.tel, tmp::kAirT, 0, &t)) {
        RoomSample s;
        s.rx_ms = now;
        s.t_c = tmp::fromCenti(t);
        s.rh = tmp::findReading(u.tel, tmp::kRelHum, 0, &rh) ? tmp::fromCenti(rh) : -1.0;
        s.role = n.role;
        shared::postRoomSample(s);
    }
}

void radioTask(void*) {
    RxItem it;
    for (;;) {
        if (xQueueReceive(g_rxq, &it, pdMS_TO_TICKS(500)) == pdTRUE) handle(it);
        if (g_forget_req.exchange(false)) {          // asked by the UI / CLI task
            for (int i = 0; i < cfg::kMaxNodes; ++i)
                if (g_nodes[i].used) removeNode(i);
            Serial.println("[radio] all nodes forgotten");
        }
        if (g_pair_open && static_cast<int32_t>(millis() - g_pair_until_ms) >= 0) {
            g_pair_open = false;
            Serial.println("[radio] pairing window closed");
        }
    }
}
}  // namespace

namespace radio_base {

bool begin(uint8_t net_id, uint8_t channel, const char* ssid, const char* pass) {
    g_net_id = net_id;
    g_channel = channel;
    g_rxq = xQueueCreate(8, sizeof(RxItem));
    loadNodes();
    WiFi.mode(WIFI_AP);
    if (!WiFi.softAP(ssid, pass, channel, 0, 4)) Serial.println("[radio] softAP FAILED");
    esp_wifi_get_mac(WIFI_IF_AP, g_ap_mac);
    if (esp_now_init() != ESP_OK) {
        Serial.println("[radio] esp_now_init FAILED");
        return false;
    }
    esp_now_register_send_cb(onSent);
    esp_now_register_recv_cb(onRecv);
    const uint8_t bc[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    ensurePeer(bc);
    for (auto& n : g_nodes)
        if (n.used) ensurePeer(n.mac);
    Serial.printf("[radio] AP '%s' ch %u, MAC %02X:%02X:%02X:%02X:%02X:%02X, net %u\n", ssid, channel, g_ap_mac[0],
                  g_ap_mac[1], g_ap_mac[2], g_ap_mac[3], g_ap_mac[4], g_ap_mac[5], net_id);
    return true;
}

void startTask() { xTaskCreatePinnedToCore(radioTask, "radio", 8192, nullptr, 4, nullptr, 0); }

void setTxPower(uint8_t quarter_dbm) {
    if (quarter_dbm < 8) quarter_dbm = 8;
    if (quarter_dbm > 78) quarter_dbm = 78;
    // less RF power = less heat in the box; one flat needs little (node RSSI was -30..-50 dBm at 19.5 dBm)
    if (esp_wifi_set_max_tx_power(static_cast<int8_t>(quarter_dbm)) == ESP_OK)
        Serial.printf("[radio] tx power %.1f dBm\n", quarter_dbm / 4.0);
}

void setChannel(uint8_t ch) {
    if (ch < 1 || ch > 13 || ch == g_channel) return;
    Serial.printf("[radio] channel %u -> %u (the node follows within ~2 min)\n", g_channel.load(), ch);
    g_channel = ch;
}
uint8_t channel() { return g_channel; }

uint32_t anyNodeAgeMs() {
    uint32_t best = UINT32_MAX;
    const uint32_t now = millis();
    for (auto& n : g_nodes)
        if (n.used && n.heard && now - n.last_rx_ms < best) best = now - n.last_rx_ms;
    return best;
}

void openPairing() {
    g_pair_until_ms = millis() + cfg::kPairWindowMs;
    g_pair_open = true;
    Serial.println("[radio] pairing window open for 60 s");
}

bool pairingOpen() { return g_pair_open; }

void forgetAll() { g_forget_req = true; }   // the radio task owns the node list

bool sendCommand(uint8_t cmd) {
    if (cmd < tmp::kCmdIdentify || cmd > tmp::kCmdOta) return false;
    bool any = false;
    portENTER_CRITICAL(&g_mux);
    for (auto& n : g_nodes)
        if (n.used && n.role == tmp::kRoleRoom) {
            n.pending_cmd = cmd;
            n.cmd_tries = 0;
            any = true;
        }
    portEXIT_CRITICAL(&g_mux);
    return any;
}

bool commandPending() {
    for (auto& n : g_nodes)
        if (n.used && n.pending_cmd) return true;
    return false;
}

static const NodeEntry* roomNode() {
    for (auto& n : g_nodes)
        if (n.used && n.role == tmp::kRoleRoom) return &n;
    return nullptr;
}

bool roomPaired() { return roomNode() != nullptr; }

int8_t roomRssi() {
    const NodeEntry* n = roomNode();
    return n ? n->rssi : 0;
}

bool roomInfo(NodeInfo* out) {
    const NodeEntry* n = roomNode();
    if (!n || !n->info.valid) return false;
    portENTER_CRITICAL(&g_mux);
    *out = n->info;
    portEXIT_CRITICAL(&g_mux);
    return true;
}

uint32_t roomAgeS() {
    const NodeEntry* n = roomNode();
    if (!n || !n->heard) return UINT32_MAX;
    return (millis() - n->last_rx_ms) / 1000u;
}

}  // namespace radio_base
