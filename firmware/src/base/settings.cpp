#include "settings.h"
#include <Arduino.h>
#include <Preferences.h>
#include <esp_random.h>
#include <rom/crc.h>
#include <cstring>
#include "param_table.h"

// NVS layout (namespace "termomade"), one key per item so a firmware update that adds, removes or
// reorders a parameter keeps everything else (until v0.7 the whole Settings struct was one blob and
// any layout change reset the parents' setpoints, schedule and touch calibration):
//   "kv"      = 1 once the keyed layout is in use
//   "p%08x"   = one double per control parameter, key = CRC32 of its name (names are > 15 chars)
//   "sched"   = WeekSchedule blob, "touch" = TouchCal blob (each read only if the size matches)
//   "scr_to" "bri" "bri_min" "bri_auto" "apch" "netid" "mode" = single bytes
//   "ps"      = learned state (tmc::PersistentState) blob with its own version
//   "cfg"     = legacy v4 blob: read once, then migrated to the keys above
namespace {
constexpr uint32_t kMagic = 0x544D5331;   // "TMS1"
constexpr uint16_t kLegacyCfgVersion = 4; // last version of the single "cfg" blob
constexpr uint16_t kPsVersion = 4;        // bump only when tmc::PersistentState changes meaning
constexpr const char* kNs = "termomade";

template <typename T>
struct Blob {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    T data;
    uint32_t crc;
};

template <typename T>
uint32_t crcOf(const Blob<T>& b) {
    return crc32_le(0, reinterpret_cast<const uint8_t*>(&b), offsetof(Blob<T>, crc));
}

template <typename T>
bool loadBlob(const char* key, uint16_t version, T* out) {
    Preferences pr;
    if (!pr.begin(kNs, true)) return false;
    Blob<T> b;
    const size_t n = pr.getBytes(key, &b, sizeof b);
    pr.end();
    if (n != sizeof b || b.magic != kMagic || b.version != version || b.size != sizeof(T) || b.crc != crcOf(b))
        return false;
    *out = b.data;
    return true;
}

template <typename T>
bool saveBlob(const char* key, uint16_t version, const T& v) {
    Blob<T> b;
    memset(static_cast<void*>(&b), 0, sizeof b);
    b.magic = kMagic;
    b.version = version;
    b.size = sizeof(T);
    b.data = v;
    b.crc = crcOf(b);
    Preferences pr;
    if (!pr.begin(kNs, false)) return false;
    const size_t n = pr.putBytes(key, &b, sizeof b);
    pr.end();
    return n == sizeof b;
}

void paramKey(int i, char out[12]) {
    const char* n = kParams[i].name;
    snprintf(out, 12, "p%08lx", static_cast<unsigned long>(crc32_le(0, reinterpret_cast<const uint8_t*>(n), strlen(n))));
}

// Write only what changed (NVS wear, and a save every few minutes is common).
void putByte(Preferences& pr, const char* key, uint8_t v) {
    if (!pr.isKey(key) || pr.getUChar(key, 0) != v) pr.putUChar(key, v);
}
template <typename T>
void putPlain(Preferences& pr, const char* key, const T& v) {
    T old;
    if (pr.getBytesLength(key) == sizeof(T) && pr.getBytes(key, &old, sizeof old) == sizeof old &&
        memcmp(&old, &v, sizeof v) == 0)
        return;
    pr.putBytes(key, &v, sizeof v);
}
template <typename T>
bool getPlain(Preferences& pr, const char* key, T* out) {
    if (pr.getBytesLength(key) != sizeof(T)) return false;   // layout changed: keep the default
    return pr.getBytes(key, out, sizeof(T)) == sizeof(T);
}

bool loadKeyed(Settings& s) {
    Preferences pr;
    if (!pr.begin(kNs, true)) return false;
    if (pr.getUChar("kv", 0) != 1) {
        pr.end();
        return false;
    }
    char key[12];
    for (int i = 0; i < kParamCount; ++i) {
        paramKey(i, key);
        if (pr.isKey(key)) setParam(s.params, i, pr.getDouble(key, getParam(s.params, i)));
    }
    getPlain(pr, "sched", &s.schedule);
    getPlain(pr, "touch", &s.touch);
    getPlain(pr, "led", &s.led);
    s.eco_cpu = pr.getUChar("eco_cpu", s.eco_cpu);
    s.wifi_tx_qdbm = pr.getUChar("wifi_tx", s.wifi_tx_qdbm);
    s.screen_timeout_s = pr.getUChar("scr_to", s.screen_timeout_s);
    s.brightness = pr.getUChar("bri", s.brightness);
    s.brightness_min = pr.getUChar("bri_min", s.brightness_min);
    s.auto_brightness = pr.getUChar("bri_auto", s.auto_brightness);
    s.ap_channel = pr.getUChar("apch", s.ap_channel);
    s.net_id = pr.getUChar("netid", 0);
    const uint8_t md = pr.getUChar("mode", 0xFF);
    if (md <= 4) s.mode = static_cast<tmc::Mode>(md);
    pr.end();
    return true;
}
}  // namespace

namespace settings {

Settings load() {
    Settings s;
    bool ok = loadKeyed(s);
    if (!ok) {
        ok = loadBlob("cfg", kLegacyCfgVersion, &s);   // first boot after the update from <= v0.7
        if (ok) {
            Serial.println("[settings] migrating the old settings blob to per-item keys");
            save(s);
            Preferences pr;
            if (pr.begin(kNs, false)) {
                pr.remove("cfg");
                pr.end();
            }
        } else {
            s = Settings{};
            // net_id and mode always had their own keys: keep the paired nodes and an AWAY house
            Preferences pr;
            if (pr.begin(kNs, true)) {
                const uint8_t nid = pr.getUChar("netid", 0), md = pr.getUChar("mode", 0xFF);
                pr.end();
                if (nid != 0) s.net_id = nid;
                if (md <= 4) s.mode = static_cast<tmc::Mode>(md);
            }
            Serial.println("[settings] no valid settings in NVS -> defaults");
        }
    }
    tmc::sanitize(s.params);
    s.schedule.sanitize();
    if (static_cast<uint8_t>(s.mode) > 4) s.mode = tmc::Mode::Auto;
    if (s.screen_timeout_s < 10) s.screen_timeout_s = 30;
    if (s.brightness < 10) s.brightness = 180;
    if (s.brightness_min < 1 || s.brightness_min > s.brightness) s.brightness_min = 12;
    s.auto_brightness = s.auto_brightness ? 1 : 0;
    if (s.ap_channel < 1 || s.ap_channel > 13) s.ap_channel = 1;
    if (s.wifi_tx_qdbm < 8 || s.wifi_tx_qdbm > 78) s.wifi_tx_qdbm = 44;
    if (s.led.bright == 0) s.led.bright = 60;
    if (s.led.period_ms < 400 || s.led.period_ms > 10000) s.led.period_ms = 1200;
    if (s.led.pulse_ms < 100 || s.led.pulse_ms > s.led.period_ms) s.led.pulse_ms = s.led.period_ms / 3;
    if (s.net_id == 0) {
        s.net_id = static_cast<uint8_t>(1 + esp_random() % 254);
        save(s);
        Serial.printf("[settings] new network id %u\n", s.net_id);
    }
    return s;
}

bool save(const Settings& s) {
    Preferences pr;
    if (!pr.begin(kNs, false)) return false;
    char key[12];
    for (int i = 0; i < kParamCount; ++i) {
        paramKey(i, key);
        const double v = getParam(s.params, i);
        if (!pr.isKey(key) || pr.getDouble(key, v + 1.0) != v) pr.putDouble(key, v);
    }
    putPlain(pr, "sched", s.schedule);
    putPlain(pr, "touch", s.touch);
    putPlain(pr, "led", s.led);
    putByte(pr, "eco_cpu", s.eco_cpu);
    putByte(pr, "wifi_tx", s.wifi_tx_qdbm);
    putByte(pr, "scr_to", s.screen_timeout_s);
    putByte(pr, "bri", s.brightness);
    putByte(pr, "bri_min", s.brightness_min);
    putByte(pr, "bri_auto", s.auto_brightness);
    putByte(pr, "apch", s.ap_channel);
    putByte(pr, "netid", s.net_id);
    putByte(pr, "mode", static_cast<uint8_t>(s.mode));
    putByte(pr, "kv", 1);   // last: a power cut mid-save leaves the previous layout readable
    pr.end();
    return true;
}

bool loadPersistent(tmc::PersistentState* ps) { return loadBlob("ps", kPsVersion, ps); }

bool savePersistent(const tmc::PersistentState& ps) { return saveBlob("ps", kPsVersion, ps); }

bool loadProfile(tmc::DayProfile::Data* d) { return loadBlob("prof", tmc::DayProfile::kVersion, d); }

bool saveProfile(const tmc::DayProfile::Data& d) { return saveBlob("prof", tmc::DayProfile::kVersion, d); }

uint32_t nextBoot() {
    Preferences pr;
    if (!pr.begin(kNs, false)) return 0;
    const uint32_t n = pr.getUInt("boot", 0) + 1u;
    pr.putUInt("boot", n);
    pr.end();
    return n;
}

bool loadReturn(tmc::ReturnPlan* p) { return loadBlob("ret", 1, p); }
bool saveReturn(const tmc::ReturnPlan& p) { return saveBlob("ret", 1, p); }

namespace {
constexpr const char* kNetNs = "tmnet";
void getStr(Preferences& pr, const char* key, char* out, size_t cap) {
    if (pr.isKey(key) && pr.getString(key, out, cap) == 0) out[0] = 0;
}
void putStr(Preferences& pr, const char* key, const char* v) {
    if (!*v) { if (pr.isKey(key)) pr.remove(key); return; }
    if (!pr.isKey(key) || pr.getString(key) != v) pr.putString(key, v);
}
}  // namespace

tmy::NetCfg loadNet() {
    tmy::NetCfg c;
    Preferences pr;
    if (!pr.begin(kNetNs, true)) return c;   // never configured
    c.enabled = pr.getUChar("en", 0) ? 1 : 0;
    c.tx_qdbm = pr.getUChar("tx", c.tx_qdbm);
    c.port = pr.getUShort("port", c.port);
    getStr(pr, "dev", c.device, sizeof c.device);
    getStr(pr, "host", c.host, sizeof c.host);
    getStr(pr, "user", c.user, sizeof c.user);
    getStr(pr, "pass", c.pass, sizeof c.pass);
    getStr(pr, "ca", c.ca, sizeof c.ca);
    for (int i = 0; i < tmy::kNets; ++i) {
        const char ks[] = {'s', static_cast<char>('0' + i), 0}, kp[] = {'p', static_cast<char>('0' + i), 0};
        getStr(pr, ks, c.net[i].ssid, sizeof c.net[i].ssid);
        getStr(pr, kp, c.net[i].pass, sizeof c.net[i].pass);
    }
    pr.end();
    if (!tmy::deviceOk(c.device)) strcpy(c.device, "termomade");
    if (c.tx_qdbm < 8 || c.tx_qdbm > 78) c.tx_qdbm = 68;
    if (c.port == 0) c.port = 8883;
    return c;
}

bool saveNet(const tmy::NetCfg& c) {
    Preferences pr;
    if (!pr.begin(kNetNs, false)) return false;
    putByte(pr, "en", c.enabled);
    putByte(pr, "tx", c.tx_qdbm);
    if (pr.getUShort("port", 0) != c.port) pr.putUShort("port", c.port);
    putStr(pr, "dev", c.device);
    putStr(pr, "host", c.host);
    putStr(pr, "user", c.user);
    putStr(pr, "pass", c.pass);
    putStr(pr, "ca", c.ca);
    for (int i = 0; i < tmy::kNets; ++i) {
        const char ks[] = {'s', static_cast<char>('0' + i), 0}, kp[] = {'p', static_cast<char>('0' + i), 0};
        putStr(pr, ks, c.net[i].ssid);
        putStr(pr, kp, c.net[i].pass);
    }
    const bool ok = !c.ca[0] || pr.isKey("ca");   // the largest item: missing = the storage is full
    pr.end();
    return ok;
}

bool loadGate(tmy::GateState* g) { return loadBlob("gate", 1, g); }
bool saveGate(const tmy::GateState& g) { return saveBlob("gate", 1, g); }

void factoryReset() {
    Preferences pr;
    pr.begin(kNs, false);
    const uint32_t boot = pr.getUInt("boot", 0);   // log lines are identified by it: never start again at 1
    pr.clear();
    pr.putUInt("boot", boot);
    pr.end();
    pr.begin(kNetNs, false);
    pr.clear();
    pr.end();
    pr.begin("tmnodes", false);
    pr.clear();
    pr.end();
}

}  // namespace settings
