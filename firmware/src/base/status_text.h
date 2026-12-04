// TermoMade base — the two plain-Italian status lines, shared by the touch screen (ui.cpp) and the
// web page (/api/status "status_txt" / "info_txt"), so both always say the same thing.
//   status line : what the heating is doing now ("Riscaldamento: chiude tra 2:10")
//   info line   : the most important alarm, else advice (humidity, steam, battery), else empty
// Max ~44 characters: the touch screen draws them in one line of 320 px.
#pragma once
#include <cstddef>
#include <cstdint>
#include "shared.h"

enum class Tone : uint8_t {
    Normal,   // white text
    Dim,      // grey: nothing happening
    Accent,   // orange: heat flowing / user action running
    Alarm,    // red background: something needs attention
    Advice,   // normal background, advice text (humidity, battery)
    Sim,      // bench simulation banner
    Action,   // tappable: "tocca qui per ..." (open-window pause)
};

struct TextLine {
    char txt[64];
    Tone tone;
};

void fmtMmSs(char* out, size_t n, uint32_t s);   // "m:ss", "--:--" for UINT32_MAX
const char* modeNameIt(tmc::Mode m);              // AUTO GIORNO NOTTE VIA SPENTO
void statusLine(const Snapshot& s, TextLine* out);
void infoLine(const Snapshot& s, TextLine* out);
const char* toneName(Tone t);                     // "normal", "dim", ... (JSON)
