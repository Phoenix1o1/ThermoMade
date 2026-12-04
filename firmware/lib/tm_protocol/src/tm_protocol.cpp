#include "tm_protocol.h"
#include <cmath>
#include <cstring>

namespace tmp {

void initHeader(Header& h, MsgType type, uint8_t net_id, uint16_t seq) {
    h.magic = kMagic;
    h.version = kVersion;
    h.type = type;
    h.net_id = net_id;
    h.flags = 0;
    h.seq = seq;
}

bool addReading(Telemetry& t, Kind kind, uint8_t index, int16_t value) {
    if (t.count >= kMaxReadings) return false;
    t.r[t.count].kind = kind;
    t.r[t.count].index = index;
    t.r[t.count].value = value;
    ++t.count;
    return true;
}

bool findReading(const Telemetry& t, Kind kind, uint8_t index, int16_t* value) {
    const uint8_t n = t.count > kMaxReadings ? kMaxReadings : t.count;
    for (uint8_t i = 0; i < n; ++i) {
        if (t.r[i].kind == kind && t.r[i].index == index) {
            if (value) *value = t.r[i].value;
            return true;
        }
    }
    return false;
}

int16_t toCenti(double v) {
    if (!(v == v)) return INT16_MIN;
    const double s = std::round(v * 100.0);
    if (s >= 32767.0) return 32767;
    if (s <= -32767.0) return -32767;
    return static_cast<int16_t>(s);
}

namespace {
size_t minLength(uint8_t type) {
    switch (type) {
        case kHello: return sizeof(Hello);
        case kHelloAck: return offsetof(HelloAck, base_nonce);   // v2.0 bases send no base_nonce
        case kTelemetry: return kTelemetryFixed;
        case kAck: return sizeof(Ack);
        case kCmd: return sizeof(Cmd);
        default: return 0;
    }
}
size_t structSize(uint8_t type) {
    switch (type) {
        case kHello: return sizeof(Hello);
        case kHelloAck: return sizeof(HelloAck);
        case kTelemetry: return sizeof(Telemetry);
        case kAck: return sizeof(Ack);
        case kCmd: return sizeof(Cmd);
        default: return 0;
    }
}
}  // namespace

uint8_t validate(const uint8_t* data, int len, uint8_t expect_net_id, void* copy, size_t copy_size) {
    if (!data || len < static_cast<int>(sizeof(Header)) || len > kMaxFrame) return 0;
    Header h;
    std::memcpy(&h, data, sizeof h);
    if (h.magic != kMagic || h.version != kVersion) return 0;
    const size_t need = minLength(h.type);
    if (need == 0 || static_cast<size_t>(len) < need) return 0;
    if (expect_net_id != 0 && h.net_id != expect_net_id) return 0;
    if (h.type == kTelemetry) {
        const uint8_t count = data[offsetof(Telemetry, count)];
        if (count > kMaxReadings) return 0;
        if (static_cast<size_t>(len) < telemetryLength(count)) return 0;
    }
    if (copy) {
        const size_t full = structSize(h.type);
        if (copy_size < full) return 0;
        std::memset(copy, 0, full);
        std::memcpy(copy, data, static_cast<size_t>(len) < full ? static_cast<size_t>(len) : full);
    }
    return h.type;
}

// ---------------------------------------------------------------- SipHash-2-4 (Aumasson & Bernstein)
namespace {
inline uint64_t rotl(uint64_t x, int b) { return (x << b) | (x >> (64 - b)); }
inline uint64_t le64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}
inline void sipRound(uint64_t& v0, uint64_t& v1, uint64_t& v2, uint64_t& v3) {
    v0 += v1; v1 = rotl(v1, 13); v1 ^= v0; v0 = rotl(v0, 32);
    v2 += v3; v3 = rotl(v3, 16); v3 ^= v2;
    v0 += v3; v3 = rotl(v3, 21); v3 ^= v0;
    v2 += v1; v1 = rotl(v1, 17); v1 ^= v2; v2 = rotl(v2, 32);
}

uint64_t tagOf(const uint8_t* body, size_t len, const uint8_t mac[6], const Key& k) {
    uint8_t buf[6 + kMaxFrame];
    std::memcpy(buf, mac, 6);
    std::memcpy(buf + 6, body, len);
    return sipHash24(k, buf, len + 6);
}
}  // namespace

uint64_t sipHash24(const Key& k, const uint8_t* data, size_t len) {
    const uint64_t k0 = le64(k.b), k1 = le64(k.b + 8);
    uint64_t v0 = k0 ^ 0x736f6d6570736575ULL, v1 = k1 ^ 0x646f72616e646f6dULL;
    uint64_t v2 = k0 ^ 0x6c7967656e657261ULL, v3 = k1 ^ 0x7465646279746573ULL;
    size_t i = 0;
    for (; i + 8 <= len; i += 8) {
        const uint64_t m = le64(data + i);
        v3 ^= m;
        sipRound(v0, v1, v2, v3);
        sipRound(v0, v1, v2, v3);
        v0 ^= m;
    }
    uint64_t b = static_cast<uint64_t>(len) << 56;
    for (size_t j = 0; i + j < len; ++j) b |= static_cast<uint64_t>(data[i + j]) << (8 * j);
    v3 ^= b;
    sipRound(v0, v1, v2, v3);
    sipRound(v0, v1, v2, v3);
    v0 ^= b;
    v2 ^= 0xff;
    for (int r = 0; r < 4; ++r) sipRound(v0, v1, v2, v3);
    return v0 ^ v1 ^ v2 ^ v3;
}

Key keyFromPassphrase(const char* s) {
    static const Key kKdf = {{'T', 'e', 'r', 'm', 'o', 'M', 'a', 'd', 'e', '-', 'k', 'd', 'f', '-', 'v', '2'}};
    uint8_t buf[1 + 128];
    size_t n = s ? std::strlen(s) : 0;
    if (n > 128) n = 128;
    if (n) std::memcpy(buf + 1, s, n);
    Key k{};
    for (int half = 0; half < 2; ++half) {
        buf[0] = static_cast<uint8_t>('A' + half);
        const uint64_t h = sipHash24(kKdf, buf, n + 1);
        for (int j = 0; j < 8; ++j) k.b[half * 8 + j] = static_cast<uint8_t>(h >> (8 * j));
    }
    return k;
}

size_t seal(uint8_t* frame, size_t body_len, size_t cap, const uint8_t sender_mac[6], const Key& k) {
    if (!frame || body_len + kTagLen > cap || body_len + kTagLen > static_cast<size_t>(kMaxFrame)) return 0;
    const uint64_t t = tagOf(frame, body_len, sender_mac, k);
    for (size_t j = 0; j < kTagLen; ++j) frame[body_len + j] = static_cast<uint8_t>(t >> (8 * j));
    return body_len + kTagLen;
}

uint8_t unseal(const uint8_t* data, int len, const uint8_t sender_mac[6], const Key& k, uint8_t expect_net_id,
               void* copy, size_t copy_size) {
    if (!data || !sender_mac || len < static_cast<int>(sizeof(Header) + kTagLen) || len > kMaxFrame) return 0;
    const size_t body = static_cast<size_t>(len) - kTagLen;
    const uint64_t t = tagOf(data, body, sender_mac, k);
    uint8_t diff = 0;   // compare every byte (no early exit)
    for (size_t j = 0; j < kTagLen; ++j)
        diff = static_cast<uint8_t>(diff | (data[body + j] ^ static_cast<uint8_t>(t >> (8 * j))));
    if (diff) return 0;
    return validate(data, static_cast<int>(body), expect_net_id, copy, copy_size);
}

Accept checkFreshness(const Freshness& f, uint32_t boot, uint16_t seq, bool has_nonce, uint32_t nonce) {
    if (!f.valid) return boot >= f.last_boot ? Accept::Fresh : (has_nonce && f.pending_nonce != 0 && nonce == f.pending_nonce ? Accept::Reset : Accept::Old);
    if (boot == f.last_boot && seq == f.last_seq) return Accept::Duplicate;
    if (isNewer(boot, seq, f.last_boot, f.last_seq)) return Accept::Fresh;
    // older (boot counter went back): only with the nonce of the HelloAck we just sent
    if (has_nonce && f.pending_nonce != 0 && nonce == f.pending_nonce) return Accept::Reset;
    return Accept::Old;
}

}  // namespace tmp
