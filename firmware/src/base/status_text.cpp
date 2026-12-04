#include "status_text.h"
#include <cstdarg>
#include <cstdio>

namespace {
void put(TextLine* o, Tone t, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
void put(TextLine* o, Tone t, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(o->txt, sizeof o->txt, fmt, ap);
    va_end(ap);
    o->tone = t;
}
}  // namespace

void fmtMmSs(char* out, size_t n, uint32_t s) {
    if (s == UINT32_MAX) { snprintf(out, n, "--:--"); return; }
    if (s >= 3600u) {
        snprintf(out, n, "%luh%02lu", static_cast<unsigned long>(s / 3600u), static_cast<unsigned long>((s % 3600u) / 60u));
        return;
    }
    snprintf(out, n, "%lu:%02lu", static_cast<unsigned long>(s / 60u), static_cast<unsigned long>(s % 60u));
}

const char* modeNameIt(tmc::Mode m) {
    switch (m) {
        case tmc::Mode::Auto: return "AUTO";
        case tmc::Mode::Comfort: return "GIORNO";
        case tmc::Mode::Night: return "NOTTE";
        case tmc::Mode::Away: return "VIA";
        case tmc::Mode::Off: return "SPENTO";
    }
    return "?";
}

const char* toneName(Tone t) {
    switch (t) {
        case Tone::Normal: return "normal";
        case Tone::Dim: return "dim";
        case Tone::Accent: return "accent";
        case Tone::Alarm: return "alarm";
        case Tone::Advice: return "advice";
        case Tone::Sim: return "sim";
        case Tone::Action: return "action";
    }
    return "normal";
}

void statusLine(const Snapshot& s, TextLine* o) {
    const tmc::Status& st = s.st;
    char t[12];
    if (s.seq == 0) return put(o, Tone::Dim, "Avvio...");
    if (!st.heating_enabled) return put(o, Tone::Dim, "Spento: premi AUTO per riaccendere");
    if (st.waiting_sensors) return put(o, Tone::Dim, "Avvio: attendo i sensori...");
    if (st.window_open) {
        fmtMmSs(t, sizeof t, st.window_left_s);
        return put(o, Tone::Accent, "Finestra aperta? Pausa ancora %s", t);
    }
    if (st.limp) {
        if (st.u <= 0.0) return put(o, Tone::Dim, "Senza sensori: valvola chiusa");
        return put(o, st.valve_open ? Tone::Accent : Tone::Normal, "%s: aperta il %.0f%% del tempo",
                   st.limp_level >= 0.0 ? "Manuale" : (st.limp_profile ? "Giornata tipo" : "Stima"), st.u * 100.0);
    }
    if (st.arrival) {
        if (st.valve_open) {
            fmtMmSs(t, sizeof t, st.arrival_left_s);
            return put(o, Tone::Accent, "Arrivo: riscaldo al massimo, %s", t);
        }
        fmtMmSs(t, sizeof t, st.lockout_s);
        return put(o, Tone::Accent, "Arrivo: la valvola apre tra %s", t);
    }
    if (st.valve_open) {
        if (st.next_action_s == UINT32_MAX) return put(o, Tone::Accent, "Riscaldamento continuo");
        fmtMmSs(t, sizeof t, st.next_action_s);
        return put(o, Tone::Accent, "Riscaldamento: chiude tra %s", t);
    }
    if (st.next_action_s == UINT32_MAX) {
        if (s.mode == tmc::Mode::Away) return put(o, Tone::Dim, "VIA: premi ARRIVO quando torni");
        return put(o, Tone::Dim, "Nessuna richiesta di calore");
    }
    fmtMmSs(t, sizeof t, st.next_action_s);
    if (st.lockout_s > 0 && st.lockout_s >= st.next_action_s) return put(o, Tone::Normal, "Pausa valvola: riapre tra %s", t);
    return put(o, Tone::Normal, "In pausa: riscalda tra %s", t);
}

void infoLine(const Snapshot& s, TextLine* o) {
    const tmc::Status& st = s.st;
    const uint16_t a = st.alarms;
    o->txt[0] = 0;
    o->tone = Tone::Normal;
    if (s.seq == 0) return;
    if (s.sim.active)   // the big temperature is the model's: say so before anything else
        return put(o, Tone::Sim, "SIMULAZIONE  fuori %.1f C%s", static_cast<double>(s.sim.out_c),
                   s.sim.ambient == SimAmbient::Synthetic || s.sim.fallback ? " (sintetico)" : "");
    if (st.limp)
        return put(o, Tone::Alarm, "%s", st.limp_profile ? "Nessun sensore: segue la giornata tipo" : "Nessun sensore valido: livello manuale");
    if (st.window_open) return put(o, Tone::Action, "Tocca qui per riprendere il riscaldamento");
    if (st.held) return put(o, Tone::Alarm, "Sensore muto: uso l'ultimo valore");
    if (s.node.valid && s.node.sensor_error) return put(o, Tone::Alarm, "Sensore stanza guasto: provo a riavviarlo");
    if (a & tmc::kAlarmRoomLost) return put(o, Tone::Alarm, "Sensore stanza non risponde");
    if (a & tmc::kAlarmDisagree) return put(o, Tone::Alarm, "Sensori in disaccordo");
    if (a & tmc::kAlarmTimeUnknown) return put(o, Tone::Alarm, "Ora non impostata: toccare l'orologio");
    if (a & tmc::kAlarmContOn) return put(o, Tone::Alarm, "Valvola aperta da molto tempo");
    if (a & tmc::kAlarmBudget) return put(o, Tone::Alarm, "Superato il limite giornaliero");
    if (s.node.valid && s.node.low_battery)
        return put(o, Tone::Advice, "Batteria sensore scarica (%d%%): ricaricare", s.node.battery_pct < 0 ? 0 : s.node.battery_pct);
    switch (st.humidity) {
        case tmc::HumidityAdvice::Steam: return put(o, Tone::Advice, "Vapore (cucina/doccia): arieggiare 5 min");
        case tmc::HumidityAdvice::TooHumid: return put(o, Tone::Advice, "Aria umida: arieggiare 5-10 min");
        case tmc::HumidityAdvice::TooDry: return put(o, Tone::Advice, "Aria secca: umidificare");
        default: break;
    }
    if (!s.sd_ok) return put(o, Tone::Advice, "Scheda SD assente: niente registro");
}
