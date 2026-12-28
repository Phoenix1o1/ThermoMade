// Unit tests for tm_sync (remote access rules, docs/17) and tm_return (planned return).
#include <unity.h>
#include <cstring>
#include <random>
#include <string>
#include "tm_return.h"
#include "tm_sync.h"

using namespace tmy;

void setUp() {}
void tearDown() {}

static constexpr uint32_t kNow = 1798000000u;

static void test_log_names() {
    for (const char* ok : {"2026-12-28.csv", "ev-2026-12-28.csv", "nt-7.csv", "ev-nt-123.csv", "events.csv", "events-old.csv", "notime.csv"})
        TEST_ASSERT_TRUE_MESSAGE(logNameOk(ok), ok);
    for (const char* bad : {"", "sim-2026-12-28.csv", "../secrets.csv", "2026-12-28.csv.bak", "nt-.csv", "nt-1x.csv", "/log/2026-12-28.csv",
                            "card.id", "2026-1-28.csv", "nt-12345678901.csv"})
        TEST_ASSERT_FALSE_MESSAGE(logNameOk(bad), bad);
    TEST_ASSERT_FALSE(logNameOk(nullptr));
}

static WantKind want(const std::string& s, Want* w) { return parseWant(s.data(), s.size(), w); }

static void test_want() {
    Want w;
    TEST_ASSERT_TRUE(want("L", &w) == WantKind::List);
    TEST_ASSERT_TRUE(want("W;00ab12cd;2026-12-28.csv;81920;4", &w) == WantKind::File);
    TEST_ASSERT_EQUAL_HEX32(0x00ab12cd, w.card);
    TEST_ASSERT_EQUAL_STRING("2026-12-28.csv", w.name);
    TEST_ASSERT_EQUAL_UINT32(81920u, w.offset);
    TEST_ASSERT_EQUAL_UINT8(4, w.count);
    TEST_ASSERT_TRUE(want("W;00ab12cd;2026-12-28.csv;0;200", &w) == WantKind::File);
    TEST_ASSERT_EQUAL_UINT8(kWantMax, w.count);
    for (const char* bad : {"", "X", "LL", "W", "W;;;;", "W;ab;2026-12-28.csv;0;1", "W;00ab12cd;../x;0;1", "W;00ab12cd;2026-12-28.csv;-1;1",
                            "W;00ab12cd;2026-12-28.csv;4294967296;1", "W;00ab12cd;2026-12-28.csv;0;0", "W;00ab12cd;2026-12-28.csv;0",
                            "W;00ab12cd;2026-12-28.csv;0;1;9"})
        TEST_ASSERT_TRUE_MESSAGE(want(bad, &w) == WantKind::Bad, bad);
}

static void test_parsers_survive_garbage() {   // broker messages are untrusted: no crash, no overrun
    std::mt19937 rng(7);
    const std::string seed = "W;00ab12cd;2026-12-28.csv;81920;4";
    const std::string seed2 = "1798000000123;1798000000;1798001800;mode;3";
    for (int k = 0; k < 200000; ++k) {
        std::string s = (k & 1) ? seed : seed2;
        for (int m = 0; m < 4; ++m) s[rng() % s.size()] = static_cast<char>(rng());
        s.resize(rng() % (s.size() + 1));
        Want w;
        Cmd c;
        parseWant(s.data(), s.size(), &w);
        parseCmd(s.data(), s.size(), &c);
        TEST_ASSERT_TRUE(strlen(w.name) <= kNameMax);
    }
}

static void test_piece() {
    uint8_t data[kPieceData], out[kPieceMax];
    for (size_t i = 0; i < sizeof data; ++i) data[i] = static_cast<uint8_t>(i * 7);
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926, crc32(reinterpret_cast<const uint8_t*>("123456789"), 9));
    const size_t n = buildPiece(out, sizeof out, 0x11223344, "nt-7.csv", 0x01020304, data, sizeof data);
    TEST_ASSERT_EQUAL_UINT32(kPieceHeader + 8 + kPieceData, n);
    TEST_ASSERT_EQUAL_UINT8('T', out[0]);
    TEST_ASSERT_EQUAL_UINT8(8, out[3]);
    TEST_ASSERT_EQUAL_HEX8(0x44, out[4]);
    TEST_ASSERT_EQUAL_HEX8(0x04, out[8]);
    TEST_ASSERT_EQUAL_MEMORY(data, out + kPieceHeader + 8, sizeof data);
    // the data may already lie in the output buffer (the base reads the card straight into it)
    memcpy(out + kPieceHeader + 8, data, sizeof data);
    TEST_ASSERT_EQUAL_UINT32(n, buildPiece(out, sizeof out, 1, "nt-7.csv", 0, out + kPieceHeader + 8, sizeof data));
    TEST_ASSERT_EQUAL_MEMORY(data, out + kPieceHeader + 8, sizeof data);
    TEST_ASSERT_EQUAL_UINT32(0, buildPiece(out, 100, 1, "nt-7.csv", 0, data, sizeof data));
}

static Cmd cmd(CmdType t, double v, uint64_t seq = 100, uint32_t issued = kNow - 10, uint32_t life = 1800) {
    Cmd c;
    c.seq = seq;
    c.issued = issued;
    c.expires = issued + life;
    c.type = t;
    c.value = v;
    return c;
}
#define VERDICT(want, got) TEST_ASSERT_EQUAL_STRING(verdictName(want), verdictName(got))

static void test_cmd_parse() {
    Cmd c;
    const std::string s = "1798000000123;1798000000;1798001800;sp;20.5";
    TEST_ASSERT_TRUE(parseCmd(s.data(), s.size(), &c));
    TEST_ASSERT_TRUE(c.seq == 1798000000123ull);
    TEST_ASSERT_TRUE(c.type == CmdType::Setpoint);
    TEST_ASSERT_EQUAL_DOUBLE(20.5, c.value);
    for (const char* bad : {"", "1;2;3;sp", "0;2;3;sp;1", "1;2;3;param;1", "1;2;3;sp;nan", "1;2;3;sp;inf", "1;2;3;sp;1x", "1;2;3;sp;1;2", "x;2;3;sp;1"})
        TEST_ASSERT_FALSE_MESSAGE(parseCmd(bad, strlen(bad), &c), bad);
}

static void test_cmd_checks() {
    GateState g;
    VERDICT(Verdict::Applied, checkCmd(cmd(CmdType::Mode, 3), g, kNow, true, 0));
    VERDICT(Verdict::BadValue, checkCmd(cmd(CmdType::Mode, 5), g, kNow, true, 0));
    VERDICT(Verdict::BadValue, checkCmd(cmd(CmdType::Mode, 1.5), g, kNow, true, 0));
    VERDICT(Verdict::BadValue, checkCmd(cmd(CmdType::Setpoint, 25.5), g, kNow, true, 0));
    VERDICT(Verdict::BadValue, checkCmd(cmd(CmdType::Setpoint, 4.5), g, kNow, true, 0));
    VERDICT(Verdict::BadValue, checkCmd(cmd(CmdType::Boost, 61), g, kNow, true, 0));
    VERDICT(Verdict::NoClock, checkCmd(cmd(CmdType::Mode, 3), g, 0, true, 0));
    VERDICT(Verdict::NoClock, checkCmd(cmd(CmdType::Mode, 3), g, kNow, false, 0));
    // a tap made three weeks ago, delivered at the next visit
    VERDICT(Verdict::Expired, checkCmd(cmd(CmdType::Arrive, 0, 100, kNow - 21 * 86400), g, kNow, true, 0));
    // the VPS cannot stretch the life of a request
    VERDICT(Verdict::BadValue, checkCmd(cmd(CmdType::Arrive, 0, 100, kNow - 7200, 30 * 86400), g, kNow, true, 0));
    VERDICT(Verdict::Future, checkCmd(cmd(CmdType::Mode, 0, 100, kNow + 3600), g, kNow, true, 0));
    // the person in the house wins, also over a request made in the same second
    VERDICT(Verdict::LocalWins, checkCmd(cmd(CmdType::Mode, 3), g, kNow, true, kNow - 5));
    VERDICT(Verdict::LocalWins, checkCmd(cmd(CmdType::Mode, 3), g, kNow, true, kNow - 10));
    VERDICT(Verdict::Applied, checkCmd(cmd(CmdType::Mode, 3), g, kNow, true, kNow - 11));
    // planned return: long life allowed, only up to the return itself, not in the past, not too far
    VERDICT(Verdict::Applied, checkCmd(cmd(CmdType::Return, kNow + 5 * 86400, 100, kNow - 86400, 3 * 86400), g, kNow, true, 0));
    VERDICT(Verdict::BadValue, checkCmd(cmd(CmdType::Return, kNow + 86400, 100, kNow - 10, 2 * 86400), g, kNow, true, 0));
    VERDICT(Verdict::BadValue, checkCmd(cmd(CmdType::Return, kNow + 200.0 * 86400), g, kNow, true, 0));
    VERDICT(Verdict::BadValue, checkCmd(cmd(CmdType::Return, kNow - 5), g, kNow, true, 0));
}

static void test_cmd_once() {
    GateState g;
    const Cmd a = cmd(CmdType::Arrive, 0, 100);
    Verdict v = checkCmd(a, g, kNow, true, 0);
    VERDICT(Verdict::Applied, v);
    commitCmd(a, v, kNow, &g);
    TEST_ASSERT_TRUE(g.last_seq == 100);
    VERDICT(Verdict::Applied, checkCmd(a, g, kNow, true, 0));                    // the answer again...
    VERDICT(Verdict::Old, checkCmd(cmd(CmdType::Mode, 0, 99), g, kNow, true, 0));   // ...but older ones never
    VERDICT(Verdict::TooSoon, checkCmd(cmd(CmdType::Arrive, 0, 101, kNow + 3600), g, kNow + 3610, true, 0));
    VERDICT(Verdict::Applied, checkCmd(cmd(CmdType::Arrive, 0, 101, kNow + kArriveGapS), g, kNow + kArriveGapS + 1, true, 0));
    // busy and no-clock are not final
    GateState g2;
    commitCmd(a, Verdict::Busy, kNow, &g2);
    commitCmd(a, Verdict::NoClock, kNow, &g2);
    TEST_ASSERT_TRUE(g2.last_seq == 0);
    // a rejected request is final, its answer is repeated
    commitCmd(a, Verdict::Expired, kNow, &g2);
    VERDICT(Verdict::Expired, checkCmd(a, g2, kNow, true, 0));
    TEST_ASSERT_EQUAL_UINT32(0, g2.last_arrive);
}

static const char* kText =
    "# TermoMade\r\nhost = casa.example.org\r\nport=8883\r\n\r\nuser = base\r\npass = a=b c\r\ndevice=termomade\r\n"
    "-----BEGIN CERTIFICATE-----\nMIIBAAAA\n-----END CERTIFICATE-----\n";

static void test_config_text() {
    NetCfg c;
    char e[40];
    TEST_ASSERT_TRUE_MESSAGE(parseConfigText(kText, &c, e, sizeof e), e);
    TEST_ASSERT_EQUAL_STRING("casa.example.org", c.host);
    TEST_ASSERT_EQUAL_UINT16(8883, c.port);
    TEST_ASSERT_EQUAL_STRING("a=b c", c.pass);
    TEST_ASSERT_EQUAL_STRING("-----BEGIN CERTIFICATE-----\nMIIBAAAA\n-----END CERTIFICATE-----\n", c.ca);
    TEST_ASSERT_TRUE(c.brokerReady());
    TEST_ASSERT_EQUAL_UINT8(0, c.enabled);   // pasting settings never switches the network on
    const NetCfg before = c;
    for (const char* bad : {"", "host=x\nuser=a\npass=b\n", "host=a b\nuser=a\npass=b\n-----BEGIN CERTIFICATE-----\nx\n-----END CERTIFICATE-----",
                            "host=x\nuser=a\n-----BEGIN CERTIFICATE-----\nx\n-----END CERTIFICATE-----",
                            "host=x\nport=0\nuser=a\npass=b\n-----BEGIN CERTIFICATE-----\nx\n-----END CERTIFICATE-----",
                            "host=x\nwhat=0\nuser=a\npass=b\n-----BEGIN CERTIFICATE-----\nx\n-----END CERTIFICATE-----",
                            "host=x\nuser=a\npass=b\ndevice=A/B\n-----BEGIN CERTIFICATE-----\nx\n-----END CERTIFICATE-----"}) {
        TEST_ASSERT_FALSE_MESSAGE(parseConfigText(bad, &c, e, sizeof e), bad);
        TEST_ASSERT_EQUAL_MEMORY(&before, &c, sizeof c);
    }
    const std::string big = std::string("host=x\nuser=a\npass=b\n-----BEGIN CERTIFICATE-----\n") + std::string(3000, 'A') + "\n-----END CERTIFICATE-----";
    TEST_ASSERT_FALSE(parseConfigText(big.c_str(), &c, e, sizeof e));
    TEST_ASSERT_FALSE(hostOk("a/b"));
    TEST_ASSERT_TRUE(hostOk("203.0.113.7"));
}

static void test_scan_plan() {
    ScanPlan s;
    uint32_t now = 0xFFFFF000u;   // also across the millis() wrap
    s.begin(now);
    int one = 0, all = 0, bad = 0;
    uint32_t last_node = now;
    for (uint32_t t = 0; t < 3600; ++t, now += 1000) {
        if (t % 30 == 0) last_node = now;
        const Scan r = s.next(now, now - last_node, true);
        if (r == Scan::OneChannel) ++one;
        if (r == Scan::All) ++all;
        if (r != Scan::No && now - last_node > 8000) ++bad;   // never late in the node's period
    }
    TEST_ASSERT_EQUAL_INT(0, bad);
    TEST_ASSERT_INT_WITHIN(1, 5, all);     // 20 s, then every 15 min
    TEST_ASSERT_INT_WITHIN(5, 55, one);    // once a minute
    // a phone on the AP delays the full look to once an hour, not for ever
    s.begin(now);
    all = 0;
    for (uint32_t t = 0; t < 3 * 3600; ++t, now += 1000)
        if (s.next(now, UINT32_MAX, false) == Scan::All) ++all;
    TEST_ASSERT_INT_WITHIN(1, 3, all);
}

static void test_backoff() {
    Backoff b;
    uint32_t now = 0xFFFFFF00u;
    TEST_ASSERT_TRUE(b.ready(now));
    const uint32_t mins[] = {1, 2, 5, 15, 15};
    for (uint32_t m : mins) {
        b.fail(now);
        TEST_ASSERT_EQUAL_UINT32(m * 60, b.leftS(now));
        TEST_ASSERT_FALSE(b.ready(now + m * 60000u - 1));
        now += m * 60000u;
        TEST_ASSERT_TRUE(b.ready(now));
    }
    b.ok();
    b.fail(now);
    TEST_ASSERT_EQUAL_UINT32(60, b.leftS(now));
}

static void test_crash_guard() {
    CrashGuard g;
    memset(&g, 0xA5, sizeof g);                 // garbage after a power cut
    TEST_ASSERT_FALSE(g.atBoot(true));
    for (int k = 0; k < 2; ++k) { g.started(); TEST_ASSERT_FALSE(g.atBoot(true)); }
    g.started();
    TEST_ASSERT_FALSE(g.atBoot(false));         // a normal restart does not count
    TEST_ASSERT_FALSE(g.atBoot(true));          // a crash with the network off neither
    g.started();
    TEST_ASSERT_TRUE(g.atBoot(true));           // third crash: held
    TEST_ASSERT_TRUE(g.atBoot(false));          // stays held over restarts
    g.good();
    TEST_ASSERT_FALSE(g.atBoot(false));
}

// ------------------------------------------------------------- planned return
using tmc::Mode;
using tmc::ReturnAct;
using tmc::ReturnPlanner;

static void test_return_normal() {
    ReturnPlanner r;
    const uint32_t at = kNow + 5 * 86400;
    TEST_ASSERT_FALSE(r.set(kNow - 1, kNow));
    TEST_ASSERT_FALSE(r.set(at, 0));
    TEST_ASSERT_FALSE(r.set(kNow + 121u * 86400u, kNow));
    TEST_ASSERT_TRUE(r.set(at, kNow));
    TEST_ASSERT_TRUE(r.step(at - 18 * 3600 - 1, true, Mode::Away) == ReturnAct::None);
    TEST_ASSERT_TRUE(r.step(at, false, Mode::Away) == ReturnAct::None);            // clock lost: stay on VIA
    TEST_ASSERT_TRUE(r.step(at - 18 * 3600, true, Mode::Away) == ReturnAct::Start);
    TEST_ASSERT_TRUE(r.step(at - 17 * 3600, true, Mode::Auto) == ReturnAct::None);  // only once
    ReturnPlanner again;                                                            // reboot in between
    again.restore(r.plan());
    TEST_ASSERT_EQUAL_UINT8(1, again.plan().started);
    TEST_ASSERT_TRUE(r.step(at + 24 * 3600 - 1, true, Mode::Auto) == ReturnAct::None);
    TEST_ASSERT_TRUE(r.step(at + 24 * 3600, true, Mode::Auto) == ReturnAct::GiveUp);
    TEST_ASSERT_EQUAL_UINT32(0, r.plan().at);
}

static void test_return_people() {
    ReturnPlanner r;
    const uint32_t at = kNow + 86400;
    r.set(at, kNow, 6);
    r.touched();                                   // changing something before leaving keeps the plan
    TEST_ASSERT_EQUAL_UINT32(at, r.plan().at);
    TEST_ASSERT_TRUE(r.step(at - 6 * 3600, true, Mode::Away) == ReturnAct::Start);
    r.touched();                                   // somebody arrived: no give-up tomorrow
    TEST_ASSERT_TRUE(r.step(at + 30 * 3600, true, Mode::Auto) == ReturnAct::None);
    r.set(at, kNow);
    TEST_ASSERT_TRUE(r.step(at - 3600, true, Mode::Off) == ReturnAct::Dropped);     // OFF is respected
    r.set(at, kNow);
    TEST_ASSERT_TRUE(r.step(at + 25 * 3600, true, Mode::Away) == ReturnAct::Dropped);   // power was off all along
    r.set(kNow + 3600, kNow);
    TEST_ASSERT_TRUE(r.step(kNow, true, Mode::Away) == ReturnAct::Start);           // sooner than the lead: at once
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_log_names);
    RUN_TEST(test_want);
    RUN_TEST(test_parsers_survive_garbage);
    RUN_TEST(test_piece);
    RUN_TEST(test_cmd_parse);
    RUN_TEST(test_cmd_checks);
    RUN_TEST(test_cmd_once);
    RUN_TEST(test_config_text);
    RUN_TEST(test_scan_plan);
    RUN_TEST(test_backoff);
    RUN_TEST(test_crash_guard);
    RUN_TEST(test_return_normal);
    RUN_TEST(test_return_people);
    return UNITY_END();
}
