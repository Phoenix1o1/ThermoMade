#include "radio.h"
#include "node_config.h"
#include "tm_netkey.h"

// Platform layer: ESP32 (IDF esp_now.h, NVS) or ESP8266 (SDK espnow.h, EEPROM). The pairing,
// retry and channel-scan logic below the layer is the same for both.
#if defined(ESP32)
#include <Preferences.h>
#include <WiFi.h>
#include <esp_idf_version.h>
#include <esp_now.h>
#include <esp_wifi.h>
#elif defined(ESP8266)
#include <EEPROM.h>
#include <ESP8266WiFi.h>
#include <espnow.h>
#include <cstddef>
#include "tm_util.h"
extern "C" {
#include <user_interface.h>
}
#else
#error "room node: ESP32 or ESP8266 only"
#endif

namespace {
const uint8_t kBroadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

#if defined(ESP32)
// ---------------------------------------------------------------- ESP32
QueueHandle_t g_rxq = nullptr;
SemaphoreHandle_t g_txdone = nullptr;
volatile bool g_tx_ok = false;
uint8_t g_tx_mac[6] = {};     // destination of the send in flight
bool g_tx_late = false;       // the last send timed out: its callback may still come

// Callbacks run in the Wi-Fi task: copy and return immediately.
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
void onSent(const esp_now_send_info_t* info, esp_now_send_status_t status) {
    const uint8_t* mac = info ? info->des_addr : nullptr;
#else
void onSent(const uint8_t* mac, esp_now_send_status_t status) {
#endif
    if (mac && memcmp(mac, g_tx_mac, 6) != 0) return;   // not the frame we are waiting for
    g_tx_ok = (status == ESP_NOW_SEND_SUCCESS);
    if (g_txdone) xSemaphoreGive(g_txdone);
}

void onRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    if (!info || !data || len <= 0 || len > tmp::kMaxFrame || !g_rxq) return;
    RxFrame f;
    memcpy(f.mac, info->src_addr, 6);
    f.len = len;
    memcpy(f.data, data, static_cast<size_t>(len));
    xQueueSend(g_rxq, &f, 0);   // drop if full: the next report retries anyway
}

bool halInit() {
    g_rxq = xQueueCreate(4, sizeof(RxFrame));
    g_txdone = xSemaphoreCreateBinary();
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    esp_wifi_set_ps(WIFI_PS_NONE);
    if (esp_now_init() != ESP_OK) return false;
    esp_now_register_send_cb(onSent);
    esp_now_register_recv_cb(onRecv);
    return true;
}

bool halSetChannel(uint8_t ch) {
    esp_wifi_set_promiscuous(true);
    const esp_err_t e = esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    esp_wifi_set_promiscuous(false);
    return e == ESP_OK;
}

bool halEnsurePeer(const uint8_t* mac) {
    if (esp_now_is_peer_exist(mac)) return true;
    esp_now_peer_info_t p = {};
    memcpy(p.peer_addr, mac, 6);
    p.channel = 0;              // 0 = whatever channel the radio is on
    p.ifidx = WIFI_IF_STA;
    p.encrypt = false;
    return esp_now_add_peer(&p) == ESP_OK;
}

void halDelPeer(const uint8_t* mac) { esp_now_del_peer(mac); }

bool halSendRaw(const uint8_t* mac, const uint8_t* data, size_t len) {
    if (g_tx_late) {   // let the late callback of the previous send arrive, and drop it
        xSemaphoreTake(g_txdone, pdMS_TO_TICKS(100));
        g_tx_late = false;
    }
    xSemaphoreTake(g_txdone, 0);   // clear a stale completion
    memcpy(g_tx_mac, mac, 6);
    g_tx_ok = false;
    if (esp_now_send(mac, data, len) != ESP_OK) return false;
    if (xSemaphoreTake(g_txdone, pdMS_TO_TICKS(cfg::kSendTimeoutMs)) != pdTRUE) {
        g_tx_late = true;
        return false;
    }
    return g_tx_ok;
}

bool halReceive(RxFrame& f, uint32_t wait_ms) {
    return g_rxq && xQueueReceive(g_rxq, &f, pdMS_TO_TICKS(wait_ms)) == pdTRUE;
}

uint32_t halRandom() { return esp_random(); }

void halLoad(Pairing& p) {
    Preferences pr;
    pr.begin("tmnode", true);
    p.paired = pr.getBool("paired", false);
    pr.getBytes("mac", p.base_mac, 6);
    p.net_id = pr.getUChar("net", 0);
    p.channel = pr.getUChar("ch", 1);
    p.role = pr.getUChar("role", tmp::kRoleNone);
    p.report_s = pr.getUChar("rep", static_cast<uint8_t>(cfg::kReportDefaultS));
    pr.end();
}

void halSave(const Pairing& p) {
    Preferences pr;
    pr.begin("tmnode", false);
    pr.putBool("paired", p.paired);
    pr.putBytes("mac", p.base_mac, 6);
    pr.putUChar("net", p.net_id);
    pr.putUChar("ch", p.channel);
    pr.putUChar("role", p.role);
    pr.putUChar("rep", p.report_s);
    pr.end();
}

void halClear() {
    Preferences pr;
    pr.begin("tmnode", false);
    pr.clear();
    pr.end();
}

// Boot counter: own namespace, so "forget" never resets it (the base would see old frames).
uint32_t halBootCount() {
    Preferences pr;
    pr.begin("tmboot", false);
    const uint32_t n = pr.getULong("n", 0) + 1;
    pr.putULong("n", n);
    pr.end();
    return n;
}

void halOwnMac(uint8_t mac[6]) { esp_wifi_get_mac(WIFI_IF_STA, mac); }

uint32_t halLoadBatScale() {
    Preferences pr;
    pr.begin("tmbat", true);
    const uint32_t k = pr.getULong("k", 0);
    pr.end();
    return k;
}

void halSaveBatScale(uint32_t k) {
    Preferences pr;
    pr.begin("tmbat", false);
    pr.putULong("k", k);
    pr.end();
}

#else
// ---------------------------------------------------------------- ESP8266
// Callbacks run in the SDK (system) context between loop() yields: copy into a small ring and
// return. loop() only reads the ring, the callback only writes it (single producer/consumer).
constexpr int kRing = 4;
RxFrame g_ring[kRing];
volatile uint8_t g_ring_w = 0, g_ring_r = 0;
volatile bool g_tx_done = false, g_tx_ok = false;
uint8_t g_tx_mac[6] = {};     // destination of the send in flight
bool g_tx_late = false;       // the last send timed out: its callback may still come

void onSent(uint8_t* mac, uint8_t status) {
    if (mac && memcmp(mac, g_tx_mac, 6) != 0) return;   // not the frame we are waiting for
    g_tx_ok = (status == 0);
    g_tx_done = true;
}

void onRecv(uint8_t* mac, uint8_t* data, uint8_t len) {
    if (!mac || !data || len == 0 || len > tmp::kMaxFrame) return;
    const uint8_t next = static_cast<uint8_t>((g_ring_w + 1) % kRing);
    if (next == g_ring_r) return;   // full: drop, the next report retries anyway
    RxFrame& f = g_ring[g_ring_w];
    memcpy(f.mac, mac, 6);
    f.len = len;
    memcpy(f.data, data, len);
    g_ring_w = next;
}

bool halInit() {
    WiFi.persistent(false);       // do not write Wi-Fi settings to flash on every start
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
    if (esp_now_init() != 0) return false;
    esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
    esp_now_register_send_cb(onSent);
    esp_now_register_recv_cb(onRecv);
    return true;
}

bool halSetChannel(uint8_t ch) { return wifi_set_channel(ch); }

bool halEnsurePeer(const uint8_t* mac) {
    uint8_t m[6];
    memcpy(m, mac, 6);
    if (esp_now_is_peer_exist(m) > 0) return true;
    return esp_now_add_peer(m, ESP_NOW_ROLE_COMBO, 0, nullptr, 0) == 0;   // sends use the current channel
}

void halDelPeer(const uint8_t* mac) {
    uint8_t m[6];
    memcpy(m, mac, 6);
    esp_now_del_peer(m);
}

bool halSendRaw(const uint8_t* mac, const uint8_t* data, size_t len) {
    uint8_t m[6];
    memcpy(m, mac, 6);
    if (g_tx_late) {   // let the late callback of the previous send arrive, and drop it
        const uint32_t t1 = millis();
        while (!g_tx_done && millis() - t1 < 100) delay(1);
        g_tx_late = false;
    }
    memcpy(g_tx_mac, mac, 6);
    g_tx_done = false;
    g_tx_ok = false;
    if (esp_now_send(m, const_cast<uint8_t*>(data), static_cast<int>(len)) != 0) return false;
    const uint32_t t0 = millis();
    while (!g_tx_done && millis() - t0 < cfg::kSendTimeoutMs) delay(1);   // delay() lets the callback run
    if (!g_tx_done) g_tx_late = true;
    return g_tx_done && g_tx_ok;
}

bool halReceive(RxFrame& f, uint32_t wait_ms) {
    const uint32_t t0 = millis();
    for (;;) {
        if (g_ring_r != g_ring_w) {
            f = g_ring[g_ring_r];
            g_ring_r = static_cast<uint8_t>((g_ring_r + 1) % kRing);
            return true;
        }
        if (millis() - t0 >= wait_ms) return false;
        delay(1);
    }
}

uint32_t halRandom() { return RANDOM_REG32; }

// EEPROM emulation (one flash sector): magic + Pairing + CRC.
struct Stored {
    uint32_t magic;
    Pairing p;
    uint8_t crc;
};
constexpr uint32_t kMagic = 0x544D4E31;   // "TMN1"
// EEPROM.commit() rewrites the whole buffer: always open it with the same size, which also
// holds the boot counter right after the pairing record.
constexpr size_t kBootAddr = (sizeof(Stored) + 3) & ~static_cast<size_t>(3);
constexpr size_t kBatAddr = kBootAddr + sizeof(uint32_t);   // battery ADC scale (battery.h), fw 0.4
constexpr size_t kEepromSize = kBatAddr + sizeof(uint32_t);

uint8_t crcOf(const Stored& s) {
    return tmu::crc8Sensirion(reinterpret_cast<const uint8_t*>(&s), offsetof(Stored, crc));
}

void halLoad(Pairing& p) {
    Stored s;
    EEPROM.begin(kEepromSize);
    EEPROM.get(0, s);
    EEPROM.end();
    if (s.magic == kMagic && s.crc == crcOf(s)) p = s.p;
    else p = Pairing{};
}

void halSave(const Pairing& p) {
    Stored s;
    memset(static_cast<void*>(&s), 0, sizeof s);   // zero the padding too (it is in the CRC)
    s.magic = kMagic;
    s.p = p;
    s.crc = crcOf(s);
    EEPROM.begin(kEepromSize);
    EEPROM.put(0, s);
    EEPROM.commit();
    EEPROM.end();
}

void halClear() {   // the pairing only: the boot counter stays
    EEPROM.begin(kEepromSize);
    for (size_t i = 0; i < sizeof(Stored); ++i) EEPROM.write(static_cast<int>(i), 0xFF);
    EEPROM.commit();
    EEPROM.end();
}

uint32_t halBootCount() {
    EEPROM.begin(kEepromSize);
    uint32_t n = 0;
    EEPROM.get(kBootAddr, n);
    n = (n == 0xFFFFFFFFu ? 0u : n) + 1u;
    EEPROM.put(kBootAddr, n);
    EEPROM.commit();
    EEPROM.end();
    return n;
}

void halOwnMac(uint8_t mac[6]) { WiFi.macAddress(mac); }

uint32_t halLoadBatScale() {
    EEPROM.begin(kEepromSize);
    uint32_t k = 0;
    EEPROM.get(kBatAddr, k);
    EEPROM.end();
    return k == 0xFFFFFFFFu ? 0u : k;
}

void halSaveBatScale(uint32_t k) {
    EEPROM.begin(kEepromSize);
    EEPROM.put(kBatAddr, k);
    EEPROM.commit();
    EEPROM.end();
}
#endif
}  // namespace

// ==================================================================== common logic
bool Radio::begin() {
    halLoad(pair_);
    if (pair_.channel < 1 || pair_.channel > 13) pair_.channel = 1;
    if (pair_.report_s < 10) pair_.report_s = static_cast<uint8_t>(cfg::kReportDefaultS);
    if (pair_.net_id == 0) pair_.paired = false;

    boot_ = halBootCount();
    if (!halInit()) {
        Serial.println("[radio] esp_now_init FAILED");
        return false;
    }
    halOwnMac(my_mac_);
#ifdef TM_NET_KEY_IS_DEFAULT
    Serial.println("[radio] WARNING: default radio key - set TM_NET_KEY in include/secrets.h (base AND sensors)");
#endif
    setChannel(pair_.paired ? pair_.channel : 1);
    ensurePeer(kBroadcast);
    if (pair_.paired) ensurePeer(pair_.base_mac);
    Serial.printf("[radio] MAC %s, %s", WiFi.macAddress().c_str(), pair_.paired ? "paired" : "NOT paired\n");
    if (pair_.paired)
        Serial.printf(" to %02X:%02X:%02X:%02X:%02X:%02X net %u ch %u role %u\n", pair_.base_mac[0], pair_.base_mac[1],
                      pair_.base_mac[2], pair_.base_mac[3], pair_.base_mac[4], pair_.base_mac[5], pair_.net_id,
                      pair_.channel, pair_.role);
    return true;
}

bool Radio::setChannel(uint8_t ch) { return halSetChannel(ch); }
bool Radio::ensurePeer(const uint8_t* mac) { return halEnsurePeer(mac); }
bool Radio::sendRaw(const uint8_t* mac, const uint8_t* data, size_t len) { return halSendRaw(mac, data, len); }
bool Radio::receive(RxFrame& f, uint32_t wait_ms) { return halReceive(f, wait_ms); }

bool Radio::sendToBase(const uint8_t* data, size_t len) {
    if (!pair_.paired) return false;
    uint8_t buf[tmp::kMaxFrame];
    if (len > sizeof buf) return false;
    memcpy(buf, data, len);
    const size_t n = tmp::seal(buf, len, sizeof buf, my_mac_, netKey());
    if (!n) return false;
    for (int i = 0; i < cfg::kSendRetries; ++i) {
        if (sendRaw(pair_.base_mac, buf, n)) return true;
        delay(15 + (halRandom() % 30));
    }
    return false;
}

bool Radio::helloSweep(uint8_t node_type) {
    struct { tmp::Hello h; uint8_t tag[tmp::kTagLen]; } f0 = {};
    tmp::Hello& h = f0.h;
    tmp::initHeader(h.h, tmp::kHello, 0, nextSeq());
    h.node_type = node_type;
    h.fw_major = TM_FW_MAJOR;
    h.fw_minor = TM_FW_MINOR;
    h.nonce = halRandom();
    const size_t hlen = tmp::seal(reinterpret_cast<uint8_t*>(&f0), sizeof h, sizeof f0, my_mac_, netKey());
    for (uint8_t ch = 1; ch <= 13; ++ch) {
        setChannel(ch);
        sendRaw(kBroadcast, reinterpret_cast<const uint8_t*>(&f0), hlen);
        RxFrame f;
        const uint32_t t0 = millis();
        while (millis() - t0 < 100) {
            if (!receive(f, 20)) continue;
            tmp::HelloAck a = {};   // base_nonce stays 0 from a base older than fw 0.10
            if (tmp::unseal(f.data, f.len, f.mac, netKey(), 0, &a, sizeof a) != tmp::kHelloAck) continue;
            if (a.nonce != h.nonce) continue;   // an answer to another (or a recorded) HELLO
            if (memcmp(a.base_mac, f.mac, 6) != 0 || a.h.net_id == 0 || a.channel < 1 || a.channel > 13) continue;
            if (pair_.paired && memcmp(pair_.base_mac, a.base_mac, 6) != 0) halDelPeer(pair_.base_mac);
            if (pair_.paired && a.channel != pair_.channel)
                Serial.printf("[radio] base is on channel %u now (was %u)\n", a.channel, pair_.channel);
            pair_.paired = true;
            memcpy(pair_.base_mac, a.base_mac, 6);
            pair_.net_id = a.h.net_id;
            pair_.channel = a.channel;
            pair_.role = a.role;
            base_nonce_ = a.base_nonce;   // echoed in the telemetry until the base ACKs it
            save();
            setChannel(pair_.channel);
            ensurePeer(pair_.base_mac);
            Serial.printf("[radio] PAIRED with %02X:%02X:%02X:%02X:%02X:%02X net %u ch %u role %u\n", f.mac[0], f.mac[1],
                          f.mac[2], f.mac[3], f.mac[4], f.mac[5], pair_.net_id, pair_.channel, pair_.role);
            return true;
        }
        yield();   // feed the ESP8266 software watchdog (13 channels x 100 ms)
#if defined(ESP32)
        feedLoopWDT();
#endif
    }
    setChannel(pair_.paired ? pair_.channel : 1);   // not found: keep the stored pairing
    return false;
}

void Radio::setReportS(uint8_t s) {
    if (s < 10 || s == pair_.report_s) return;
    pair_.report_s = s;
    save();
}

void Radio::setRole(uint8_t r) {
    if (r == pair_.role) return;
    pair_.role = r;
    save();
}

void Radio::forget() {
    if (pair_.paired) halDelPeer(pair_.base_mac);
    pair_ = Pairing{};
    halClear();
    Serial.println("[radio] pairing forgotten");
}

void Radio::save() { halSave(pair_); }

void Radio::restoreChannel() { setChannel(pair_.paired ? pair_.channel : 1); }

uint32_t storeLoadBatScale() { return halLoadBatScale(); }
void storeSaveBatScale(uint32_t k) { halSaveBatScale(k); }
