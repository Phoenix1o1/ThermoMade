// Unit tests for the ESP-NOW protocol frames.
#include <unity.h>
#include <cstring>
#include "tm_protocol.h"

using namespace tmp;

void setUp() {}
void tearDown() {}

static void test_sizes() {
    TEST_ASSERT_EQUAL(8, sizeof(Header));
    TEST_ASSERT_EQUAL(25, kTelemetryFixed);
    TEST_ASSERT_EQUAL(25 + 16 * 4, sizeof(Telemetry));
    TEST_ASSERT_TRUE(sizeof(Ack) + kTagLen <= 250);
    TEST_ASSERT_TRUE(sizeof(Telemetry) + kTagLen <= 250);
    TEST_ASSERT_EQUAL(33, telemetryLength(2));
}

static void test_telemetry_roundtrip() {
    Telemetry t{};
    initHeader(t.h, kTelemetry, 42, 7);
    t.node_type = kNodeRoom;
    t.rtc_time = 1794215700u;
    TEST_ASSERT_TRUE(addReading(t, kAirT, 0, toCenti(20.345)));
    TEST_ASSERT_TRUE(addReading(t, kRelHum, 0, toCenti(41.2)));
    const size_t len = telemetryLength(t.count);
    uint8_t wire[250];
    std::memcpy(wire, &t, len);
    Telemetry r{};
    TEST_ASSERT_EQUAL(kTelemetry, validate(wire, int(len), 42, &r, sizeof r));
    int16_t v = 0;
    TEST_ASSERT_TRUE(findReading(r, kAirT, 0, &v));
    TEST_ASSERT_EQUAL_INT16(2035, v);   // rounded
    TEST_ASSERT_TRUE(findReading(r, kRelHum, 0, &v));
    TEST_ASSERT_EQUAL_INT16(4120, v);
    TEST_ASSERT_FALSE(findReading(r, kOutdoorT, 0, &v));
    TEST_ASSERT_EQUAL_UINT32(1794215700u, r.rtc_time);
    TEST_ASSERT_EQUAL_UINT16(7, r.h.seq);
}

static void test_validate_rejects() {
    Telemetry t{};
    initHeader(t.h, kTelemetry, 42, 1);
    addReading(t, kAirT, 0, 2000);
    uint8_t wire[250];
    const size_t len = telemetryLength(t.count);
    std::memcpy(wire, &t, len);
    TEST_ASSERT_EQUAL(0, validate(wire, int(len), 43));          // wrong network
    TEST_ASSERT_EQUAL(0, validate(wire, int(len) - 1, 42));      // truncated readings
    TEST_ASSERT_EQUAL(0, validate(wire, 4, 42));                 // shorter than a header
    wire[0] ^= 0xFF;
    TEST_ASSERT_EQUAL(0, validate(wire, int(len), 42));          // bad magic
    wire[0] ^= 0xFF;
    wire[2] = kVersion + 1;
    TEST_ASSERT_EQUAL(0, validate(wire, int(len), 42));          // other major version
    wire[2] = 1;
    TEST_ASSERT_EQUAL(0, validate(wire, int(len), 42));          // v1 (unauthenticated) frames
    wire[2] = kVersion;
    wire[offsetof(Telemetry, count)] = 17;
    TEST_ASSERT_EQUAL(0, validate(wire, 250, 42));               // count too large
    wire[3] = 99;
    TEST_ASSERT_EQUAL(0, validate(wire, int(len), 42));          // unknown type
    TEST_ASSERT_EQUAL(0, validate(nullptr, 10, 42));
}

static void test_unknown_kind_skipped_and_longer_frame_ok() {
    Telemetry t{};
    initHeader(t.h, kTelemetry, 5, 1);
    addReading(t, Kind(200), 0, 123);   // a kind from a future firmware
    addReading(t, kAirT, 0, 1999);
    uint8_t wire[250] = {};
    std::memcpy(wire, &t, telemetryLength(t.count));
    Telemetry r{};
    // a newer minor version may append bytes: still accepted
    TEST_ASSERT_EQUAL(kTelemetry, validate(wire, int(telemetryLength(t.count) + 6), 5, &r, sizeof r));
    int16_t v;
    TEST_ASSERT_TRUE(findReading(r, kAirT, 0, &v));
    TEST_ASSERT_EQUAL_INT16(1999, v);
}

static void test_hello_any_net_and_ack() {
    Hello h{};
    initHeader(h.h, kHello, 0, 1);
    h.node_type = kNodeRoom;
    TEST_ASSERT_EQUAL(kHello, validate(reinterpret_cast<uint8_t*>(&h), sizeof h, 0));
    TEST_ASSERT_EQUAL(0, validate(reinterpret_cast<uint8_t*>(&h), sizeof h, 9));   // net 0 != 9
    Ack a{};
    initHeader(a.h, kAck, 9, 3);
    a.control_t = toCenti(19.87);
    Ack r{};
    TEST_ASSERT_EQUAL(kAck, validate(reinterpret_cast<uint8_t*>(&a), sizeof a, 9, &r, sizeof r));
    TEST_ASSERT_EQUAL_INT16(1987, r.control_t);
    TEST_ASSERT_EQUAL(0, validate(reinterpret_cast<uint8_t*>(&a), sizeof a, 9, &r, 3));   // copy too small
}

static void test_centi_saturation() {
    TEST_ASSERT_EQUAL_INT16(32767, toCenti(1000.0));
    TEST_ASSERT_EQUAL_INT16(-32767, toCenti(-1000.0));
    TEST_ASSERT_EQUAL_INT16(INT16_MIN, toCenti(0.0 / 0.0));
    TEST_ASSERT_EQUAL_INT16(-1255, toCenti(-12.546));
}

// SipHash-2-4 reference vector (paper, appendix A): key 00..0f, message 00..0e.
static void test_siphash_vector() {
    Key k;
    for (int i = 0; i < 16; ++i) k.b[i] = static_cast<uint8_t>(i);
    uint8_t m[15];
    for (int i = 0; i < 15; ++i) m[i] = static_cast<uint8_t>(i);
    TEST_ASSERT_TRUE(sipHash24(k, m, 15) == 0xa129ca6149be45e5ULL);
    TEST_ASSERT_TRUE(sipHash24(k, m, 0) == 0x726fdb47dd0e0e31ULL);   // empty message
    // passphrase -> key: deterministic, and different passphrases give different keys
    const Key a = keyFromPassphrase("una frase segreta"), b = keyFromPassphrase("una frase segreta");
    const Key c = keyFromPassphrase("una frase segretA");
    TEST_ASSERT_EQUAL_MEMORY(a.b, b.b, 16);
    TEST_ASSERT_TRUE(std::memcmp(a.b, c.b, 16) != 0);
}

static void test_seal_unseal() {
    const Key k = keyFromPassphrase("test key");
    const uint8_t node[6] = {1, 2, 3, 4, 5, 6}, other[6] = {1, 2, 3, 4, 5, 7};
    Telemetry t{};
    initHeader(t.h, kTelemetry, 42, 7);
    t.boot = 3;
    addReading(t, kAirT, 0, 2000);
    uint8_t wire[250];
    const size_t body = telemetryLength(t.count);
    std::memcpy(wire, &t, body);
    const size_t len = seal(wire, body, sizeof wire, node, k);
    TEST_ASSERT_EQUAL(body + kTagLen, len);
    Telemetry r{};
    TEST_ASSERT_EQUAL(kTelemetry, unseal(wire, int(len), node, k, 42, &r, sizeof r));
    TEST_ASSERT_EQUAL_UINT32(3, r.boot);
    TEST_ASSERT_EQUAL(0, unseal(wire, int(len), other, k, 42));                          // other sender
    TEST_ASSERT_EQUAL(0, unseal(wire, int(len), node, keyFromPassphrase("wrong"), 42));  // other key
    TEST_ASSERT_EQUAL(0, unseal(wire, int(body), node, k, 42));                          // no tag
    for (size_t i = 0; i < len; ++i) {                                                   // any bit flipped
        wire[i] ^= 0x10;
        TEST_ASSERT_EQUAL(0, unseal(wire, int(len), node, k, 42));
        wire[i] ^= 0x10;
    }
    TEST_ASSERT_EQUAL(kTelemetry, unseal(wire, int(len), node, k, 42));
    TEST_ASSERT_EQUAL(0u, seal(wire, 245, sizeof wire, node, k));                        // no room for the tag
}

static void test_freshness() {
    TEST_ASSERT_TRUE(isNewer(1, 5, 1, 4));
    TEST_ASSERT_FALSE(isNewer(1, 4, 1, 4));        // same frame again (duplicate)
    TEST_ASSERT_FALSE(isNewer(1, 3, 1, 4));        // older: replay
    TEST_ASSERT_TRUE(isNewer(2, 1, 1, 60000));     // node rebooted
    TEST_ASSERT_FALSE(isNewer(1, 60001, 2, 1));    // frame from before the reboot
    TEST_ASSERT_TRUE(isNewer(1, 2, 1, 65530));     // seq wrapped
}

static void test_freshness_nonce_reset() {
    Freshness f;
    f.valid = true;
    f.last_boot = 50;
    f.last_seq = 100;
    TEST_ASSERT_EQUAL(int(Accept::Fresh), int(checkFreshness(f, 50, 101, false, 0)));
    TEST_ASSERT_EQUAL(int(Accept::Duplicate), int(checkFreshness(f, 50, 100, false, 0)));
    TEST_ASSERT_EQUAL(int(Accept::Old), int(checkFreshness(f, 1, 5, false, 0)));         // counter wiped, no nonce
    TEST_ASSERT_EQUAL(int(Accept::Old), int(checkFreshness(f, 1, 5, true, 1234)));       // no HelloAck sent yet
    f.pending_nonce = 0xA5A5F00Du;
    TEST_ASSERT_EQUAL(int(Accept::Old), int(checkFreshness(f, 1, 5, true, 1234)));       // wrong nonce (replay)
    TEST_ASSERT_EQUAL(int(Accept::Reset), int(checkFreshness(f, 1, 5, true, 0xA5A5F00Du)));
    Freshness fresh;                                                                        // after a base restart
    fresh.last_boot = 50;
    TEST_ASSERT_EQUAL(int(Accept::Fresh), int(checkFreshness(fresh, 50, 1, false, 0)));
    TEST_ASSERT_EQUAL(int(Accept::Old), int(checkFreshness(fresh, 49, 1, false, 0)));
    // a short (v2.0) HelloAck still validates, with base_nonce = 0
    HelloAck a = {};
    initHeader(a.h, kHelloAck, 7, 1);
    a.base_nonce = 99;
    HelloAck c = {};
    TEST_ASSERT_EQUAL(int(kHelloAck), int(validate(reinterpret_cast<uint8_t*>(&a), int(offsetof(HelloAck, base_nonce)), 7, &c, sizeof c)));
    TEST_ASSERT_EQUAL_UINT32(0, c.base_nonce);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_sizes);
    RUN_TEST(test_telemetry_roundtrip);
    RUN_TEST(test_validate_rejects);
    RUN_TEST(test_unknown_kind_skipped_and_longer_frame_ok);
    RUN_TEST(test_hello_any_net_and_ack);
    RUN_TEST(test_centi_saturation);
    RUN_TEST(test_siphash_vector);
    RUN_TEST(test_seal_unseal);
    RUN_TEST(test_freshness);
    RUN_TEST(test_freshness_nonce_reset);
    return UNITY_END();
}
