#include "tm_sync.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace tmy {

namespace {
bool digit(char c) { return c >= '0' && c <= '9'; }
bool digits(const char* s, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (!digit(s[i])) return false;
    return n > 0;
}
bool dateName(const char* s) {   // "2026-12-28.csv"
    return strlen(s) == 14 && digits(s, 4) && s[4] == '-' && digits(s + 5, 2) && s[7] == '-' && digits(s + 8, 2) &&
           strcmp(s + 10, ".csv") == 0;
}
bool bootName(const char* s) {   // "12.csv"
    const char* dot = strchr(s, '.');
    return dot && dot - s <= 10 && digits(s, static_cast<size_t>(dot - s)) && strcmp(dot, ".csv") == 0;
}
void put32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
// Copies the next ';' field (without spaces around it); false if there is none or it is too long.
bool field(const char*& p, const char* end, char* out, size_t cap) {
    if (p > end) return false;
    const char* q = p;
    while (q < end && *q != ';') ++q;
    const size_t n = static_cast<size_t>(q - p);
    if (n >= cap) return false;
    memcpy(out, p, n);
    out[n] = 0;
    p = q + 1;
    return true;
}
bool u64(const char* s, uint64_t* out) {
    const size_t n = strlen(s);
    if (n == 0 || n > 19 || !digits(s, n)) return false;
    uint64_t v = 0;
    for (size_t i = 0; i < n; ++i) v = v * 10u + static_cast<uint64_t>(s[i] - '0');
    *out = v;
    return true;
}
bool u32(const char* s, uint32_t* out) {
    uint64_t v = 0;
    if (!u64(s, &v) || v > 0xFFFFFFFFull) return false;
    *out = static_cast<uint32_t>(v);
    return true;
}
const char* const kTypes[] = {"mode", "sp", "arrive", "boost", "stop", "window", "return", "return_cancel"};
}  // namespace

uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t k = 0; k < n; ++k) {
        c ^= p[k];
        for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

bool logNameOk(const char* s) {
    if (!s || strlen(s) > kNameMax) return false;
    if (dateName(s) || !strcmp(s, "events.csv") || !strcmp(s, "events-old.csv") || !strcmp(s, "notime.csv")) return true;
    if (!strncmp(s, "nt-", 3)) return bootName(s + 3);
    if (!strncmp(s, "ev-nt-", 6)) return bootName(s + 6);
    if (!strncmp(s, "ev-", 3)) return dateName(s + 3);
    return false;
}

WantKind parseWant(const char* s, size_t n, Want* out) {
    if (!s || n == 0) return WantKind::Bad;
    if (n == 1 && s[0] == 'L') return WantKind::List;
    const char* p = s;
    const char* end = s + n;
    char f[40];
    Want w;
    if (!field(p, end, f, sizeof f) || strcmp(f, "W")) return WantKind::Bad;
    if (!field(p, end, f, sizeof f) || strlen(f) != 8 || strspn(f, "0123456789abcdef") != 8) return WantKind::Bad;
    w.card = static_cast<uint32_t>(strtoul(f, nullptr, 16));
    if (!field(p, end, w.name, sizeof w.name) || !logNameOk(w.name)) return WantKind::Bad;
    if (!field(p, end, f, sizeof f) || !u32(f, &w.offset)) return WantKind::Bad;
    uint32_t c = 0;
    if (!field(p, end, f, sizeof f) || !u32(f, &c) || c < 1) return WantKind::Bad;
    if (p <= end) return WantKind::Bad;   // something after the last field
    w.count = static_cast<uint8_t>(c > kWantMax ? kWantMax : c);
    *out = w;
    return WantKind::File;
}

size_t buildPiece(uint8_t* out, size_t cap, uint32_t card, const char* name, uint32_t offset, const uint8_t* data, size_t n) {
    const size_t nl = strlen(name);
    if (nl == 0 || nl > kNameMax || n > kPieceData || kPieceHeader + nl + n > cap) return 0;
    out[0] = 'T';
    out[1] = 'L';
    out[2] = 1;
    out[3] = static_cast<uint8_t>(nl);
    put32(out + 4, card);
    put32(out + 8, offset);
    memcpy(out + kPieceHeader, name, nl);
    memmove(out + kPieceHeader + nl, data, n);
    put32(out + 12, crc32(out + kPieceHeader + nl, n));
    return kPieceHeader + nl + n;
}

bool parseCmd(const char* s, size_t n, Cmd* out) {
    if (!s) return false;
    const char* p = s;
    const char* end = s + n;
    char f[32];
    Cmd c;
    if (!field(p, end, f, sizeof f) || !u64(f, &c.seq) || c.seq == 0) return false;
    if (!field(p, end, f, sizeof f) || !u32(f, &c.issued)) return false;
    if (!field(p, end, f, sizeof f) || !u32(f, &c.expires)) return false;
    if (!field(p, end, f, sizeof f)) return false;
    int t = -1;
    for (int i = 0; i < 8; ++i)
        if (!strcmp(f, kTypes[i])) t = i;
    if (t < 0) return false;
    c.type = static_cast<CmdType>(t);
    if (!field(p, end, f, sizeof f) || p <= end) return false;
    char* e = nullptr;
    c.value = f[0] ? strtod(f, &e) : 0.0;
    if ((f[0] && (e == f || *e)) || !std::isfinite(c.value)) return false;
    *out = c;
    return true;
}

const char* verdictName(Verdict v) {
    switch (v) {
        case Verdict::Applied: return "applied";
        case Verdict::BadFormat: return "bad_format";
        case Verdict::BadValue: return "bad_value";
        case Verdict::NoClock: return "no_clock";
        case Verdict::Expired: return "expired";
        case Verdict::Future: return "future";
        case Verdict::Old: return "old";
        case Verdict::LocalWins: return "local_change";
        case Verdict::TooSoon: return "too_soon";
        case Verdict::Busy: return "busy";
    }
    return "?";
}

Verdict checkCmd(const Cmd& c, const GateState& g, uint32_t now, bool clock_ok, uint32_t last_local) {
    if (c.seq == g.last_seq) return static_cast<Verdict>(g.last_verdict);   // repeated: same answer, no action
    if (c.seq < g.last_seq) return Verdict::Old;
    if (!clock_ok || now == 0) return Verdict::NoClock;
    if (c.issued > now + kFutureSlackS) return Verdict::Future;
    if (c.expires <= now) return Verdict::Expired;
    const bool ret = c.type == CmdType::Return;
    if (c.expires < c.issued || (!ret && c.expires - c.issued > kMaxLifeS)) return Verdict::BadValue;
    const double v = c.value;
    switch (c.type) {
        case CmdType::Mode:
            if (v != 0 && v != 1 && v != 2 && v != 3 && v != 4) return Verdict::BadValue;
            break;
        case CmdType::Setpoint:
            if (v < 5.0 || v > 25.0) return Verdict::BadValue;
            break;
        case CmdType::Boost:
            if (v < 1.0 || v > 60.0 || v != std::floor(v)) return Verdict::BadValue;
            break;
        case CmdType::Return:
            if (v != std::floor(v) || v <= static_cast<double>(now) || v > static_cast<double>(now) + kReturnMaxS ||
                static_cast<double>(c.expires) > v)
                return Verdict::BadValue;
            break;
        default: break;
    }
    if (last_local != 0 && last_local >= c.issued) return Verdict::LocalWins;   // the person in the house wins
    if (c.type == CmdType::Arrive && g.last_arrive != 0 && now - g.last_arrive < kArriveGapS) return Verdict::TooSoon;
    if (c.type == CmdType::Boost && g.last_boost != 0 && now - g.last_boost < kBoostGapS) return Verdict::TooSoon;
    return Verdict::Applied;
}

void commitCmd(const Cmd& c, Verdict v, uint32_t now, GateState* g) {
    if (c.seq <= g->last_seq || v == Verdict::Busy || v == Verdict::NoClock) return;   // these two may be tried again
    g->last_seq = c.seq;
    g->last_verdict = static_cast<uint8_t>(v);
    if (v != Verdict::Applied) return;
    if (c.type == CmdType::Arrive) g->last_arrive = now;
    if (c.type == CmdType::Boost) g->last_boost = now;
}

bool hostOk(const char* h) {
    if (!h || !*h || strlen(h) > 64 || *h == '-' || *h == '.') return false;
    for (const char* p = h; *p; ++p)
        if (!(digit(*p) || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '-' || *p == '.')) return false;
    return true;
}
bool deviceOk(const char* d) {
    if (!d || !*d || strlen(d) > 16) return false;
    for (const char* p = d; *p; ++p)
        if (!(digit(*p) || (*p >= 'a' && *p <= 'z') || *p == '_')) return false;
    return true;
}

bool parseConfigText(const char* text, NetCfg* cfg, char* err, size_t err_n) {
    static constexpr const char* kBegin = "-----BEGIN CERTIFICATE-----";
    static constexpr const char* kEnd = "-----END CERTIFICATE-----";
    auto fail = [&](const char* m) { snprintf(err, err_n, "%s", m); return false; };
    char host[65] = "", user[33] = "", pass[65] = "", dev[17] = "termomade";
    uint32_t port = 8883;
    const char* ca0 = strstr(text, kBegin);
    const char* ca1 = ca0 ? strstr(ca0, kEnd) : nullptr;
    if (!ca1) return fail("certificate missing");
    const size_t ca_n = static_cast<size_t>(ca1 - ca0) + strlen(kEnd);
    if (ca_n + 2 > kCaMax) return fail("certificate too long");
    for (const char* p = text; *p && p < ca0;) {
        const char* nl = strchr(p, '\n');
        if (!nl || nl > ca0) nl = ca0;
        const char* a = p;
        const char* e = nl;
        p = nl < ca0 ? nl + 1 : ca0;
        while (a < e && (*a == ' ' || *a == '\t')) ++a;
        while (e > a && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) --e;
        if (a == e || *a == '#') continue;
        const char* q = static_cast<const char*>(memchr(a, '=', static_cast<size_t>(e - a)));
        if (!q) return fail("line without =");
        const char* ke = q;
        while (ke > a && ke[-1] == ' ') --ke;
        const char* v = q + 1;
        while (v < e && *v == ' ') ++v;
        const size_t kn = static_cast<size_t>(ke - a), vn = static_cast<size_t>(e - v);
        auto is = [&](const char* k) { return strlen(k) == kn && !memcmp(a, k, kn); };
        auto take = [&](char* out, size_t cap) {
            if (vn == 0 || vn >= cap) return false;
            memcpy(out, v, vn);
            out[vn] = 0;
            return true;
        };
        char b[8] = "";
        if (is("host")) { if (!take(host, sizeof host)) return fail("bad host"); }
        else if (is("user")) { if (!take(user, sizeof user)) return fail("bad user"); }
        else if (is("pass")) { if (!take(pass, sizeof pass)) return fail("bad pass"); }
        else if (is("device")) { if (!take(dev, sizeof dev)) return fail("bad device"); }
        else if (is("port")) { if (!take(b, sizeof b) || !u32(b, &port) || port < 1 || port > 65535) return fail("bad port"); }
        else return fail("unknown key");
    }
    if (!hostOk(host)) return fail("bad host");
    if (!user[0] || !pass[0]) return fail("user or pass missing");
    if (!deviceOk(dev)) return fail("bad device");
    strcpy(cfg->host, host);
    strcpy(cfg->user, user);
    strcpy(cfg->pass, pass);
    strcpy(cfg->device, dev);
    cfg->port = static_cast<uint16_t>(port);
    memcpy(cfg->ca, ca0, ca_n);
    cfg->ca[ca_n] = '\n';
    cfg->ca[ca_n + 1] = 0;
    snprintf(err, err_n, "ok");
    return true;
}

namespace {
constexpr uint32_t kOneMs = 60000, kAllMs = 15u * 60000u, kAllForcedMs = 60u * 60000u, kFirstAllMs = 20000;
}
void ScanPlan::begin(uint32_t now_ms) {
    one_ms_ = now_ms;
    all_ms_ = now_ms - kAllMs + kFirstAllMs;   // a full look 20 s after the start
}
Scan ScanPlan::next(uint32_t now_ms, uint32_t node_age_ms, bool quiet) {
    // right after a report, or when no node is talking anyway
    const bool window = (node_age_ms >= 500 && node_age_ms < 8000) || node_age_ms > 60000;
    if (!window) return Scan::No;
    const uint32_t all = now_ms - all_ms_;
    if ((all >= kAllMs && quiet) || all >= kAllForcedMs) {
        all_ms_ = one_ms_ = now_ms;
        return Scan::All;
    }
    if (now_ms - one_ms_ >= kOneMs) {
        one_ms_ = now_ms;
        return Scan::OneChannel;
    }
    return Scan::No;
}

namespace {
constexpr uint8_t kBackMin[] = {1, 2, 5, 15};
}
void Backoff::fail(uint32_t now_ms) {
    if (n_ < 4) ++n_;
    waiting_ = true;
    since_ms_ = now_ms;
}
bool Backoff::ready(uint32_t now_ms) {
    if (waiting_ && now_ms - since_ms_ >= kBackMin[n_ - 1] * 60000u) waiting_ = false;
    return !waiting_;
}
uint32_t Backoff::leftS(uint32_t now_ms) const {
    if (!waiting_) return 0;
    const uint32_t need = kBackMin[n_ - 1] * 60000u, gone = now_ms - since_ms_;
    return gone >= need ? 0 : (need - gone + 999u) / 1000u;
}

bool CrashGuard::atBoot(bool crashed) {
    if (magic != kMagic || check != ~(magic ^ crashes ^ (running << 8)) || running > 1 || crashes > 1000) crashes = running = 0;
    if (crashed && running && crashes < kMaxCrashes) ++crashes;
    running = 0;
    seal();
    return held();
}

}  // namespace tmy
