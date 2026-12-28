// C interface to firmware/lib/tm_sync, so the Python tests talk to the thermostat's real code.
#include <cstring>
#include "tm_sync.h"
using namespace tmy;
extern "C" {
size_t t_piece(uint8_t* out, size_t cap, uint32_t card, const char* name, uint32_t off, const uint8_t* d, size_t n) {
    return buildPiece(out, cap, card, name, off, d, n);
}
// 0 bad, 1 list, 2 file
int t_want(const char* s, size_t n, uint32_t* card, char* name, uint32_t* off, uint8_t* count) {
    Want w;
    const WantKind k = parseWant(s, n, &w);
    *card = w.card; strcpy(name, w.name); *off = w.offset; *count = w.count;
    return static_cast<int>(k);
}
int t_name_ok(const char* n) { return logNameOk(n); }
void* t_gate() { return new GateState(); }
// verdict name; *type = what to do when "applied" and new (else -1)
const char* t_cmd(void* gate, const char* s, size_t n, uint32_t now, int clock_ok, uint32_t local, uint64_t* seq, int* type, double* value) {
    GateState* g = static_cast<GateState*>(gate);
    Cmd c;
    *type = -1;
    *seq = 0;
    if (!parseCmd(s, n, &c)) return "bad_format";
    *seq = c.seq;
    const bool repeated = c.seq == g->last_seq;
    const Verdict v = checkCmd(c, *g, now, clock_ok != 0, local);
    if (!repeated) commitCmd(c, v, now, g);
    if (!repeated && v == Verdict::Applied) { *type = static_cast<int>(c.type); *value = c.value; }
    return verdictName(v);
}
int t_config(const char* text, char* host, char* user, char* pass, char* ca, char* err, size_t err_n) {
    static NetCfg c;
    c = NetCfg();
    if (!parseConfigText(text, &c, err, err_n)) return 0;
    strcpy(host, c.host); strcpy(user, c.user); strcpy(pass, c.pass); strcpy(ca, c.ca);
    return c.port;
}
}
