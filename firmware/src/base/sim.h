// TermoMade base — bench simulation: a model apartment (tmc::Plant) instead of the real room.
//
// While active, the controller is fed the model's room sensor every 30 s instead of the room
// node, and the model is driven by the REAL relay: the whole firmware (PI, modulator, valve FSM
// with ON_MIN / OFF_MIN, schedule, logging, screens) runs exactly as installed, against a room
// that answers to the valve. The outdoor temperature of the model is either
//   REAL      : the room node's real reading + an offset (default -20 K: an office cooling from
//               22 to 18 C overnight becomes a winter night from +2 to -2 C), or
//   SYNTHETIC : -2 C +- 5 C, coldest at 03:00 (as tools/sim/thermal_sim.py).
// Nothing here touches the relay. RAM only: a reboot ends the simulation. The control task
// restores the learned duty / offset when it stops (sim samples must not teach the real room).
// Only the control task calls these functions.
#pragma once
#include <cstdint>
#include "shared.h"

namespace sim {
bool active();
// t0_c: start air temperature; NaN = the real room temperature if known, else 20 C.
void start(SimAmbient ambient, double t0_c, uint32_t now_ms);
void stop();
void setAmbient(SimAmbient ambient);
void setOffset(double k);
// A real room-node reading (used as the outdoor driver in REAL mode).
void onRealRoom(uint32_t now_ms, double t_c, double rh);
// True every 30 s while active: the model's room sensor (rounded to 0.01) and the real humidity.
bool roomDue(uint32_t now_ms, double* t_c, double* rh);
// After each control step: advance the model by the time since the last call.
void advance(uint32_t now_ms, bool relay_on, const tmc::WallTime& wall);
SimView view(uint32_t now_ms);
}  // namespace sim
