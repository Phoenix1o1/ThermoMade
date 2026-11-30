// TermoMade base — name table for the tunable parameters (serial CLI now, web API later).
#pragma once
#include <cstddef>
#include <cstdint>
#include "tm_params.h"

enum class PType : uint8_t { U8, U16, U32, F64, Bool, Enum };

struct ParamDesc {
    const char* name;   // field name: CLI `get`/`set`, web API, NVS
    PType type;
    size_t offset;
    const char* unit;   // stored unit; Enum/Bool: "0=WORD 1=WORD" (one word each, shown on screen)
    double step;        // touch-screen -/+ step
    double max_enum;    // Enum/Bool: highest value (the -/+ buttons wrap around)
    const char* label;  // Italian, plain words, <= 28 characters (AVANZATE page, web page)
};

#define TM_P(field, type, unit, step, label) {#field, PType::type, offsetof(tmc::ControlParams, field), unit, step, 1, label}
#define TM_E(field, unit, maxv, label) {#field, PType::Enum, offsetof(tmc::ControlParams, field), unit, 1, maxv, label}

// Order = order on the AVANZATE page (4 per page). Ranges are enforced by tmc::sanitize() (docs/04 §7).
// Display (ui_menu fmtParam): "s" shown as s / min / h, F64 duty fractions ("" and "1/C") as %.
static const ParamDesc kParams[] = {
    // temperatures
    TM_P(sp_comfort, F64, "C", 0.5, "Temperatura giorno"),
    TM_P(sp_night, F64, "C", 0.5, "Temperatura notte"),
    TM_P(sp_away, F64, "C", 0.5, "Temperatura VIA (antigelo)"),
    TM_P(antifreeze_in_off, Bool, "0=NO 1=SI", 1, "Antigelo anche se SPENTO"),
    // morning / arrival
    TM_P(preheat_min, U16, "min", 15, "Preriscaldo prima del giorno"),
    TM_P(arrival_force_min, U16, "min", 15, "ARRIVO: minuti a tutta"),
    TM_P(arrival_stop_c, F64, "C", 0.5, "ARRIVO: smetti a gradi sotto"),
    TM_P(room_offset_c, F64, "C", 0.1, "Correzione sensore stanza"),
    // how the room warms up again
    TM_E(recovery_schedule, "0=ECO 1=VELOCE 2=BILANCIATA", 2, "Risalita notte -> giorno"),
    TM_E(recovery_user, "0=ECO 1=VELOCE 2=BILANCIATA", 2, "Risalita dopo i tasti +/-"),
    TM_E(recovery_arrival, "0=ECO 1=VELOCE 2=BILANCIATA", 2, "Risalita dopo ARRIVO"),
    TM_P(recovery_wide_c, F64, "C", 0.5, "Bilanciata: aperta se sotto"),
    TM_P(recovery_done_c, F64, "C", 0.1, "Risalita finita a meno di"),
    // valve
    TM_P(on_min_s, U32, "s", 10, "Valvola: apertura minima"),
    TM_P(off_min_s, U32, "s", 10, "Valvola: pausa minima"),
    TM_P(max_cycles_per_hour, U8, "/h", 1, "Valvola: aperture max/ora"),
    TM_P(u_min, F64, "", 0.01, "Richiesta minima per aprire"),
    TM_P(u_cont, F64, "", 0.01, "Sopra: valvola sempre aperta"),
    // regulator
    TM_P(kp, F64, "1/C", 0.05, "Reattivita (per grado)"),
    TM_P(ti_s, F64, "s", 600, "Correzione lenta: tempo"),
    TM_P(i_band_c, F64, "C", 0.1, "Correzione lenta solo entro"),
    TM_P(i0, F64, "", 0.01, "Apertura media iniziale"),
    TM_P(td_s, F64, "s", 60, "Anticipo (0 = spento)"),
    TM_P(tf_s, F64, "s", 10, "Filtro della misura"),
    TM_P(tick_s, U32, "s", 5, "Ricalcolo ogni"),
    // sensors
    TM_P(stale_s, U32, "s", 30, "Sensore perso dopo"),
    TM_P(w_room, F64, "", 0.05, "Peso del sensore stanza"),
    TM_P(median3, Bool, "0=NO 1=SI", 1, "Filtro anti-picchi"),
    TM_P(tau_offset_s, F64, "s", 1800, "Corr. CYD: tempo di media"),
    TM_P(offset_learn_max_slope_c_h, F64, "C/h", 0.1, "Corr. CYD: solo se T stabile"),
    TM_P(offset_min_learn_s, F64, "s", 600, "Corr. CYD: dati prima dell'uso"),
    TM_P(disagree_c, F64, "C", 0.1, "Allarme sensori diversi di"),
    TM_P(disagree_s, U32, "s", 60, "...per almeno"),
    // no sensors left
    TM_E(fail_policy, "0=EMERGENZA 1=SPENTO", 1, "Senza nessun sensore"),
    TM_P(limp_default, F64, "", 0.01, "Emergenza: apertura iniziale"),
    TM_P(limp_min, F64, "", 0.01, "Emergenza: apertura minima"),
    TM_P(limp_max, F64, "", 0.01, "Emergenza: apertura massima"),
    // warnings, humidity, method
    TM_P(cont_warn_s, U32, "s", 1800, "Avviso valvola aperta da"),
    TM_P(budget_min_day, U32, "min", 10, "Budget giorno (0 = nessuno)"),
    TM_P(rh_low, F64, "%", 1, "Aria secca sotto"),
    TM_P(rh_high, F64, "%", 1, "Aria umida sopra"),
    TM_P(rh_hyst, F64, "%", 0.5, "Umidita: isteresi"),
    TM_E(algo, "0=IMPULSI 1=CLASSICO 2=ALTERNATO", 2, "Metodo di regolazione"),
    TM_P(classic_hyst_c, F64, "C", 0.05, "Classico: isteresi"),
};
#undef TM_P
#undef TM_E

constexpr int kParamCount = sizeof(kParams) / sizeof(kParams[0]);

inline int findParam(const char* name) {
    for (int i = 0; i < kParamCount; ++i) {
        const char* a = kParams[i].name;
        const char* b = name;
        while (*a && *a == *b) { ++a; ++b; }
        if (*a == 0 && *b == 0) return i;
    }
    return -1;
}

inline double getParam(const tmc::ControlParams& p, int i) {
    const uint8_t* base = reinterpret_cast<const uint8_t*>(&p) + kParams[i].offset;
    switch (kParams[i].type) {
        case PType::U8: case PType::Enum: return *reinterpret_cast<const uint8_t*>(base);
        case PType::U16: return *reinterpret_cast<const uint16_t*>(base);
        case PType::U32: return *reinterpret_cast<const uint32_t*>(base);
        case PType::F64: return *reinterpret_cast<const double*>(base);
        case PType::Bool: return *reinterpret_cast<const bool*>(base) ? 1.0 : 0.0;
    }
    return 0.0;
}

inline void setParam(tmc::ControlParams& p, int i, double v) {
    uint8_t* base = reinterpret_cast<uint8_t*>(&p) + kParams[i].offset;
    if (!(v == v)) return;
    // saturate first: casting an out-of-range double to an unsigned type is undefined (it wrapped:
    // 65600 -> 64 for a uint16 would then pass sanitize())
    auto sat = [v](double hi) { return v < 0.0 ? 0.0 : (v > hi ? hi : v); };
    switch (kParams[i].type) {
        case PType::U8: case PType::Enum: *reinterpret_cast<uint8_t*>(base) = static_cast<uint8_t>(sat(255.0)); break;
        case PType::U16: *reinterpret_cast<uint16_t*>(base) = static_cast<uint16_t>(sat(65535.0)); break;
        case PType::U32: *reinterpret_cast<uint32_t*>(base) = static_cast<uint32_t>(sat(4294967295.0)); break;
        case PType::F64: if (v > -1e9 && v < 1e9) *reinterpret_cast<double*>(base) = v; break;
        case PType::Bool: *reinterpret_cast<bool*>(base) = v != 0.0; break;
    }
    // sanitize() is applied by Controller::setParams afterwards
}

// Heating profile = the three recovery_* parameters set together (ui_menu, web, main).
// 0 ECO (pulses only), 1 BALANCED, 2 PERFORMANCE; -1 = mixed (set one by one on AVANZATE).
constexpr uint8_t kProfileRecovery[3] = {0, 2, 1};   // tmc::Recovery value per profile

inline int profileOf(const tmc::ControlParams& p) {
    if (p.recovery_schedule != p.recovery_user || p.recovery_user != p.recovery_arrival) return -1;
    for (int k = 0; k < 3; ++k)
        if (static_cast<uint8_t>(p.recovery_schedule) == kProfileRecovery[k]) return k;
    return -1;
}

inline void applyProfile(tmc::ControlParams& p, int k) {
    if (k < 0 || k > 2) return;
    const auto r = static_cast<decltype(p.recovery_schedule)>(kProfileRecovery[k]);
    p.recovery_schedule = r;
    p.recovery_user = r;
    p.recovery_arrival = r;
}
