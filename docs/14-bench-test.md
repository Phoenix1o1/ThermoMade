# 14 — Bench test with a simulated room

The base can run against a **model apartment** instead of the real room. The rest of the
firmware runs exactly as it would in the house, with no test hooks:

- the PI controller, the modulator and the valve FSM (ON_MIN / OFF_MIN);
- the schedule, LIMP and alarms;
- the screens, the web page and the SD logging.

The relay switches for real, and the model hears it. This lets a night on the desk test what a
night in the mountain house would do: pulses, night setback, morning recovery and billed time.

## How it works

`tmc::Plant` (`firmware/lib/tm_control/src/tm_plant.*`) is a C++ port of the `tools/sim/thermal_sim.py`
plant, checked against it in `test/test_plant`. It models:

- the radiator circuit as 8 plug-flow segments;
- the room air and the building mass;
- the outdoor temperature;
- the 30 s valve stroke (no flow before it ends);
- 120 s of sensor lag.

`firmware/src/base/sim.cpp` drives it from the **real relay state**. Every 30 s, as the room node
would, it feeds the model's sensor reading to the controller.

While the simulation runs:

| Input | What happens |
|---|---|
| Room node | Its temperature is **not** used for control. It only drives the model's outdoor temperature in REAL mode. Its humidity is still passed on. |
| CYD DS18B20 | Not fed (it would disagree with the model). |
| Outdoor, **REAL** | Real room temperature + offset (default **−20 K**). A desk cooling from 22 to 18 °C overnight becomes a winter night from +2 to −2 °C outside. |
| Outdoor, **SYNTHETIC** | −2 °C ± 5 K, coldest at 03:00 (the simulator's day). Used automatically in REAL mode if the node is silent for more than 5 min (shown as "REAL->synthetic"). |
| Learned values | Duty per band and CYD offset are saved at start and **restored at stop**. A model room must not teach the real one. NVS keeps the pre-simulation values the whole time. |
| Logs | Normal lines go to `/log/sim-YYYY-MM-DD.csv` (normal columns + model columns), not to the daily log. `tools/analysis/tm_logs.py` ignores them. Events and start/stop text lines go to the normal event log. |

The model lives in RAM only: a reboot or a power cut ends the simulation. The base then comes back
in its normal state, still in OFF_MIN lockout.

> **The relay is real.** If the valve actuator is wired, a simulation heats the flat for real
> and costs billed time. On the bench, leave only the relay's LED (or a lamp) on the contact.

## Starting and stopping

**On the screen:** long-press the clock, then open page 8/9 **SIMULAZIONE**.

- −/+ sets the REAL offset.
- **AVVIA REALE** or **AVVIA SINT.** starts the simulation.
- While it runs:
  - the two buttons switch the ambient;
  - **FERMA SIMULAZIONE** (tap twice) stops it.
- Home shows a purple "SIMULAZIONE fuori x C" line. The web page shows the same banner.

**On the USB console:**

```
sim offset -20
sim start real            (or: sim start synth [start C])
sim real | sim synth      (switch ambient while running)
sim stop
status                    (the last line is "SIM ...")
```

`sim start` begins from the real room temperature, or from 20 °C if there is none. An explicit
start temperature can follow `synth`, e.g. `sim start synth 16` for a cold-start test.

## Overnight run (procedure)

1. Flash the base (`pio run -e base_cyd -t upload`). Power the room node, check that it is paired
   (`status` → `node paired`), and set the clock if needed.
2. Mode **AUTO**, normal schedule (Comfort 06:30–22:30 at 20.0 °C, Night 18.5 °C), profile
   BALANCED.
3. Start the PC logger. It sends the offset and the start command itself:

   ```
   python tools/bench/overnight_log.py COM23 --offset -20 --start real
   ```

   It writes `bench-<date>.log` (every console line) and `bench-<date>.csv` (one row per minute).
4. Leave it. Stop it in the morning with Ctrl+C, then `sim stop` (or FERMA on the screen).
5. Copy `/log/sim-*.csv` and the event log from the SD card for the detailed view.

## What to check in the morning

| Check | Expected |
|---|---|
| OFF_MIN | No close→open gap shorter than 300 s, ever (events or the `valve` column). |
| ON_MIN | No automatic open→close shorter than 180 s. |
| Pulses / hour | At most 8 (MAX_CYCLES_PER_HOUR). |
| Comfort hold (evening) | Model air within about ±0.3 °C of 20.0, valve in short pulses (u ≲ 0.375). |
| 22:30 setback | Setpoint 18.5. Coast: no pulses while the model falls, I-band hold, then sparse pulses. |
| Night | Pulse frequency follows the outdoor temperature (more pulses when it is colder). No continuous ON. |
| 06:30 recovery | BALANCED: may stay open while > 1.5 °C below the setpoint, pulses when closer. No big overshoot (> 0.5 °C). |
| Billed time | `today … min open` vs the model's `open … min`. They should match (the model's open time lags by the 30 s stroke). |
| Robustness | No reboots (`uptime` keeps growing, `reset` unchanged), heap stable, no dropped requests/logs, no alarms except expected ones. |
| Restore | After `sim stop`: learned duty and offset (`status` → `pi … I`, `offset`) are back to the pre-test values. |

For a fault-path test, switch off the room node for 10 min during the run:

- the model's outdoor temperature falls back to synthetic;
- control continues on the model sensor;
- no LIMP, because the model is the room sensor.

LIMP itself is tested without the simulation, by unplugging both sensors.
