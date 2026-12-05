// TermoMade ESP-NOW protocol v2 (docs/06). Shared by every node. Pure C++17.
// Frames are packed little-endian structs, always <= 250 bytes (ESP-NOW v1 payload limit).
// Identity of a node = its MAC address (from the ESP-NOW receive info), not a field.
// v2: every frame on the air is  body | tag[8],  tag = SipHash-2-4(key, sender MAC | body) with a
// key shared by the base and its nodes (TM_NET_KEY in secrets.h). Freshness: telemetry carries
// the node's boot counter + seq (the base only accepts newer ones); ACK and CMD echo them, and the
// HelloAck echoes the HELLO's random nonce, so recorded frames cannot be replayed.
#pragma once
#include <cstddef>
#include <cstdint>

namespace tmp {

constexpr uint16_t kMagic = 0x4D54;        // bytes 'T','M' on the wire (little-endian)
constexpr uint8_t kVersion = 2;
constexpr size_t kTagLen = 8;
constexpr int kMaxReadings = 16;
constexpr int kMaxFrame = 250;

enum MsgType : uint8_t { kHello = 1, kHelloAck = 2, kTelemetry = 3, kAck = 4, kCmd = 5 };

// Reading kinds. Unknown kinds must be skipped by receivers (forward compatibility).
enum Kind : uint8_t {
    kAirT = 1,        // degC x100
    kRelHum = 2,      // %RH x100
    kPipeSupplyT = 3, // degC x100
    kPipeReturnT = 4, // degC x100
    kOutdoorT = 5,    // degC x100
    kOutdoorRH = 6,   // %RH x100
    kSensorErrors = 7, // consecutive failed reads of the climate sensor (index 0), lifetime count (index 1, saturating)
    kBaseNonce = 8,   // echo of HelloAck.base_nonce: index 0 = low 16 bits, 1 = high 16 bits (see Hello below)
    kBatteryPct = 9,  // battery charge estimate, % (battery_mv carries the voltage)
};

enum NodeType : uint8_t { kNodeRoom = 1, kNodeOutdoor = 2, kNodePipe = 3 };

enum Role : uint8_t { kRoleNone = 0, kRoleRoom = 1, kRoleBathroom = 2, kRoleOutdoor = 3, kRolePipe = 4 };

// Telemetry status bits
enum : uint8_t {
    kStSensorError = 1u << 0,   // last sensor read failed (readings omitted)
    kStRtcPresent = 1u << 1,    // node has a DS3231
    kStRtcValid = 1u << 2,      // rtc_time is trustworthy (oscillator never stopped)
    kStLowBattery = 1u << 3,
};

// Header flags
enum : uint8_t { kFlagRetry = 1u << 0 };

// Ack time sources (best last)
enum TimeSrc : uint8_t { kTimeNone = 0, kTimeNodeRtc = 1, kTimePhone = 2 };

// kCmdOta: join the base's Wi-Fi AP and fetch http://192.168.4.1/fw/<node file>.bin (base fw >= 0.10)
enum CmdCode : uint8_t { kCmdIdentify = 1, kCmdReboot = 2, kCmdForget = 3, kCmdOta = 4 };

#pragma pack(push, 1)
struct Header {
    uint16_t magic;
    uint8_t version;
    uint8_t type;
    uint8_t net_id;     // 0 only in HELLO before pairing
    uint8_t flags;
    uint16_t seq;
};

struct Reading {
    uint8_t kind;
    uint8_t index;
    int16_t value;
};

struct Hello {                 // node -> broadcast (pairing / re-discovery)
    Header h;
    uint8_t node_type;
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t reserved;
    uint32_t nonce;            // random, echoed by the HelloAck
};

struct HelloAck {              // base -> node
    Header h;                  // h.net_id = the network id to use from now on
    uint8_t base_mac[6];
    uint8_t channel;
    uint8_t role;
    uint32_t nonce;            // = the HELLO's
    // v2.1 (older nodes ignore it, older bases send 0): a random number the node echoes in its
    // telemetry (kBaseNonce) until ACKed. It lets the base accept a node whose boot counter went
    // BACK (memory wiped, board swapped) without opening a replay hole: only a node that just got
    // this HelloAck can know it.
    uint32_t base_nonce;
};

struct Telemetry {             // node -> base, unicast
    Header h;
    uint8_t node_type;
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t status;
    uint16_t battery_mv;       // 0 = mains/USB powered
    uint16_t uptime_min;
    uint32_t rtc_time;         // unix time from the node RTC, 0 = none
    uint32_t boot;             // node boot counter (persisted, +1 at every start); with h.seq = freshness
    uint8_t count;
    Reading r[kMaxReadings];   // only `count` entries are sent
};

struct Ack {                   // base -> node, answer to every telemetry
    Header h;                  // h.seq = the telemetry's seq
    uint32_t echo_boot;        // = the telemetry's boot
    uint32_t unix_time;        // 0 = base has no valid time
    uint8_t time_src;          // TimeSrc
    uint8_t role;
    uint8_t report_s;          // requested report interval
    int16_t setpoint;          // degC x100
    int16_t control_t;         // degC x100, INT16_MIN = unknown
    uint8_t valve;             // 0 closed, 1 open, 2 lockout
    uint16_t next_s;           // seconds to next valve action, 0xFFFF = none
    uint8_t mode;
    uint8_t alarms;            // low byte of the controller alarm bits
};

struct Cmd {                   // base -> node, sent right after an ACK
    Header h;
    uint32_t echo_boot;        // boot + seq of the telemetry just answered (freshness)
    uint16_t echo_seq;
    uint8_t cmd;
    uint8_t arg;
};
#pragma pack(pop)

static_assert(sizeof(Header) == 8, "Header size");
static_assert(sizeof(Reading) == 4, "Reading size");
static_assert(sizeof(Telemetry) + kTagLen <= kMaxFrame, "Telemetry too big for ESP-NOW v1");
static_assert(sizeof(Ack) <= kMaxFrame, "Ack too big");

constexpr size_t kTelemetryFixed = offsetof(Telemetry, r);

// Fill a header.
void initHeader(Header& h, MsgType type, uint8_t net_id, uint16_t seq);

// Length on the wire of a telemetry frame with `count` readings.
inline size_t telemetryLength(uint8_t count) {
    return kTelemetryFixed + static_cast<size_t>(count) * sizeof(Reading);
}

// Add a reading; returns false if full.
bool addReading(Telemetry& t, Kind kind, uint8_t index, int16_t value);

// Find a reading of a given kind/index. Returns false if absent.
bool findReading(const Telemetry& t, Kind kind, uint8_t index, int16_t* value);

// Scale helpers (round to nearest, saturate).
int16_t toCenti(double v);
inline double fromCenti(int16_t v) { return static_cast<double>(v) / 100.0; }

// Validate a received frame. expect_net_id = 0 accepts any (used only for HELLO in pairing mode).
// On success returns the message type, otherwise 0. `copy` (optional) receives the frame,
// zero-padded to its struct size so short-but-valid frames are safe to read.
uint8_t validate(const uint8_t* data, int len, uint8_t expect_net_id, void* copy = nullptr, size_t copy_size = 0);

// ---- authentication (v2) ----
struct Key {
    uint8_t b[16];
};
uint64_t sipHash24(const Key& k, const uint8_t* data, size_t len);
// 16-byte key from a passphrase of any length (TM_NET_KEY).
Key keyFromPassphrase(const char* s);
// Append the tag after `body_len` bytes of `frame`. Returns the length to send, 0 if `cap` is too small.
size_t seal(uint8_t* frame, size_t body_len, size_t cap, const uint8_t sender_mac[6], const Key& k);
// Check the tag against the sender's MAC, then validate() the body. Returns the type or 0.
uint8_t unseal(const uint8_t* data, int len, const uint8_t sender_mac[6], const Key& k, uint8_t expect_net_id,
               void* copy = nullptr, size_t copy_size = 0);
// (boot, seq) strictly newer than (last_boot, last_seq)? seq compared modulo 2^16.
inline bool isNewer(uint32_t boot, uint16_t seq, uint32_t last_boot, uint16_t last_seq) {
    if (boot != last_boot) return boot > last_boot;
    return static_cast<int16_t>(static_cast<uint16_t>(seq - last_seq)) > 0;
}

// Replay guard of the base for one node. pending_nonce = base_nonce of the last HelloAck sent to
// it (0 = none). Duplicate = the same frame again (retransmission: ACK again, don't count twice).
// Reset = an older (boot, seq) that echoes pending_nonce: the node lost its boot counter.
struct Freshness {
    bool valid = false;        // last_boot/last_seq known (false after a base restart)
    uint32_t last_boot = 0;
    uint16_t last_seq = 0;
    uint32_t pending_nonce = 0;
};
enum class Accept : uint8_t { Fresh, Duplicate, Reset, Old };
Accept checkFreshness(const Freshness& f, uint32_t boot, uint16_t seq, bool has_nonce, uint32_t nonce);

}  // namespace tmp
