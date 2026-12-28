// TermoMade base — remote access (docs/17): joins the house's Wi-Fi when there is one, talks MQTT over
// TLS to the private VPS, sends the state and the SD log files, takes a few remote requests.
//  * OFF until switched on (RETE page, web page, console `net on`). While off nothing runs here:
//    no task, no memory, the radio stays as before.
//  * An extra: it reads the Snapshot and posts Requests like the touch screen. It never touches the
//    relay, and the control never waits for it (hard rule 7).
//  * Rules without hardware (parsers, request checks, timing) are in lib/tm_sync, unit-tested.
#pragma once
#include <cstddef>
#include <cstdint>
#include "tm_sync.h"

namespace net {

enum class State : uint8_t { Off, Held, NoConfig, Searching, Joining, AddressClash, NoBroker, Connecting, Online };

struct View {
    State state = State::Off;
    char ssid[33] = "";
    int8_t rssi = 0;
    uint8_t channel = 0;
    uint32_t online_s = 0;          // since the connection to the VPS
    uint32_t retry_s = 0;           // next attempt to reach the VPS
    uint32_t sent_kb = 0;           // log data sent since boot
    uint32_t min_heap = 0, big_block = 0;
    char last_error[48] = "";
};

void begin(uint32_t boot, bool crashed);   // setup(), after the radio and the logger
View view();
const char* stateName(State s);            // console / API
void stateIt(const View& v, char* out, size_t n);   // one Italian line (screen, web page)

// Settings: applied by the network task within a second. False with a reason if something is wrong.
struct Shown {                             // what may be shown: never the passwords
    bool enabled = false, ready = false;   // ready: address, login and certificate are there
    char device[17] = "", host[65] = "", ssid[tmy::kNets][33] = {};
    uint16_t port = 0;
};
Shown shown();
bool setEnabled(bool on);
bool setWifi(int slot, const char* ssid, const char* pass, char* err, size_t n);   // empty ssid = remove
bool setBrokerText(const char* text, char* err, size_t n);                         // text from server/tmctl.py
bool setHost(const char* host, uint16_t port, char* err, size_t n);                // the VPS moved / got its domain

}  // namespace net
