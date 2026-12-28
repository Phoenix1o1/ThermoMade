// TermoMade remote access: every rule that does not need hardware (docs/17), unit-tested on the PC.
//  * log copy: names, "want" requests from the VPS, binary pieces with offset and CRC
//  * remote requests: format and the checks that decide whether one may act
//  * network settings pasted as text
//  * when to look for the Wi-Fi, back-off, and the crash guard
// Wire formats are plain text with ';' (no JSON parser on the base).
#pragma once
#include <cstddef>
#include <cstdint>

namespace tmy {

uint32_t crc32(const uint8_t* p, size_t n);   // zlib / Python zlib.crc32

// ---------------------------------------------------------------- log copy
constexpr size_t kPieceData = 1024;
constexpr size_t kNameMax = 31;
constexpr size_t kPieceHeader = 16;                                    // + name + data
constexpr size_t kPieceMax = kPieceHeader + kNameMax + kPieceData;
constexpr uint8_t kWantMax = 8;                                        // pieces per request

// Files of /log that may be sent: 2026-12-28.csv, ev-2026-12-28.csv, nt-12.csv, ev-nt-12.csv and the
// old events.csv, events-old.csv, notime.csv. Never sim-*, never a path.
bool logNameOk(const char* name);

struct Want {
    uint32_t card = 0;
    char name[kNameMax + 1] = "";
    uint32_t offset = 0;
    uint8_t count = 1;
};
// "L" (send the file list) or "W;<card hex8>;<name>;<offset>;<count>"
enum class WantKind : uint8_t { Bad, List, File };
WantKind parseWant(const char* s, size_t n, Want* out);

// 'T' 'L' version name_len | card u32 | offset u32 | crc32(data) u32 | name | data (little endian).
// Returns the length, 0 if something does not fit.
size_t buildPiece(uint8_t* out, size_t cap, uint32_t card, const char* name, uint32_t offset, const uint8_t* data, size_t n);

// ---------------------------------------------------------------- remote requests
enum class CmdType : uint8_t { Mode, Setpoint, Arrive, Boost, Stop, Window, Return, ReturnCancel };
struct Cmd {
    uint64_t seq = 0;          // grows with every request (unix ms at the VPS)
    uint32_t issued = 0;       // unix
    uint32_t expires = 0;      // unix
    CmdType type = CmdType::Stop;
    double value = 0.0;
};
// "<seq>;<issued>;<expires>;<type>;<value>"
bool parseCmd(const char* s, size_t n, Cmd* out);

enum class Verdict : uint8_t { Applied, BadFormat, BadValue, NoClock, Expired, Future, Old, LocalWins, TooSoon, Busy };
const char* verdictName(Verdict v);

struct GateState {
    uint64_t last_seq = 0;             // persisted before the request acts: at most once, also across a reboot
    uint8_t last_verdict = 0;          // answered again when the same request is repeated (its answer was lost)
    uint32_t last_arrive = 0;          // unix of the last remote ARRIVO / boost
    uint32_t last_boost = 0;
};
constexpr uint32_t kMaxLifeS = 3600;             // no immediate request may live longer, whatever the VPS says
constexpr uint32_t kFutureSlackS = 300;
constexpr uint32_t kArriveGapS = 6u * 3600u;
constexpr uint32_t kBoostGapS = 2u * 3600u;
constexpr uint32_t kReturnMaxS = 120u * 86400u;

// Decides on a request. `now` = 0 or clock_ok = false: the clock cannot be trusted. last_local = unix of the
// last change made by hand at the thermostat (0 = none since boot). Nothing is modified.
Verdict checkCmd(const Cmd& c, const GateState& g, uint32_t now, bool clock_ok, uint32_t last_local);
// After checkCmd: what to store (only a request newer than the last one changes the state).
void commitCmd(const Cmd& c, Verdict v, uint32_t now, GateState* g);

// ---------------------------------------------------------------- settings
constexpr int kNets = 3;
constexpr size_t kCaMax = 2048;
struct NetCfg {
    uint8_t enabled = 0;               // OFF until somebody switches it on
    uint8_t tx_qdbm = 68;              // Wi-Fi power while connected (quarter dBm): 17 dBm
    char device[17] = "termomade";
    char host[65] = "";                // domain or address of the VPS
    uint16_t port = 8883;
    char user[33] = "";
    char pass[65] = "";
    struct { char ssid[33] = ""; char pass[65] = ""; } net[kNets];
    char ca[kCaMax] = "";              // PEM certificate of the VPS's own authority
    bool brokerReady() const { return host[0] && user[0] && pass[0] && ca[0]; }
};
bool hostOk(const char* h);            // letters, digits, '-', '.'
bool deviceOk(const char* d);          // lower case letters, digits, '_'
// Text made by server/tmctl.py: lines "key = value" (host, port, user, pass, device) and the PEM block.
// All or nothing: *cfg changes only if the whole text is valid. err gets a short reason.
bool parseConfigText(const char* text, NetCfg* cfg, char* err, size_t err_n);

// ---------------------------------------------------------------- when to look for the Wi-Fi
// One radio serves the phones' access point, the room node and the search: look rarely, and right
// after a node report (the next is 30 s away).
enum class Scan : uint8_t { No, OneChannel, All };
class ScanPlan {
public:
    void begin(uint32_t now_ms);
    // node_age_ms: since the last node frame (UINT32_MAX = never). quiet = no phone on the AP, no pairing.
    Scan next(uint32_t now_ms, uint32_t node_age_ms, bool quiet);
private:
    uint32_t one_ms_ = 0, all_ms_ = 0;
};

class Backoff {   // 1, 2, 5, 15, 15... min
public:
    void fail(uint32_t now_ms);
    void ok() { n_ = 0; waiting_ = false; }
    bool ready(uint32_t now_ms);
    uint32_t leftS(uint32_t now_ms) const;
private:
    uint8_t n_ = 0;
    bool waiting_ = false;
    uint32_t since_ms_ = 0;
};

// Lives in RTC memory (survives resets, not power cuts). The network shares the chip with the
// control: 3 crashes in a row with the network on switch it off for 24 h.
struct CrashGuard {
    static constexpr uint32_t kMagic = 0x4E475244;
    static constexpr uint8_t kMaxCrashes = 3;
    static constexpr uint32_t kGoodS = 30u * 60u;
    static constexpr uint32_t kHoldS = 24u * 3600u;
    uint32_t magic, crashes, running, check;
    bool atBoot(bool crashed);                 // true: keep the network off
    void started() { running = 1; seal(); }
    void stopped() { running = 0; seal(); }
    void good() { if (crashes) { crashes = 0; seal(); } }   // ran 30 min, or held 24 h, or switched on by hand
    bool held() const { return crashes >= kMaxCrashes; }
private:
    void seal() { magic = kMagic; check = ~(magic ^ crashes ^ (running << 8)); }
};

}  // namespace tmy
