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
   The logger needs `pip install pyserial` on the PC that runs it. On the 2026-12-03/04 night
   it was not run (see the run log below), and the night was only on the SD card.
4. Leave it. **Before stopping the simulation, collect the data**: a reboot or a power cut ends the
   model, and the RAM graph goes with it. Stop the logger with Ctrl+C, then `sim stop` (or FERMA
   on the screen).
5. Copy `/log/sim-*.csv` and `/log/events.csv` for the detailed view. With base fw ≥ 0.9 there is
   no need to take the card out:

   ```
   python tools/bench/pull_sd.py COM3 --out bench/2026-12-04          # all of /log
   python tools/bench/pull_sd.py COM3 --out bench/2026-12-04 --only sim- events
   ```

   It uses the console's `ls` / `cat` (read-only, CRC-checked, ~1 MB in 3 min) and skips files
   already copied with the same size.

> **Opening the USB port can reboot the CYD.** On 2026-12-04 the first open of COM3 (CH340)
> from Windows reset the board even with DTR/RTS asked low (.NET `SerialPort`); later opens did
> not. A reboot ends the simulation. Keep one console session open for the whole test (the
> logger, or `pull_sd.py`), and pull the data before anything else touches the port.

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

## Run log

### Run 1 — 2026-12-03 16:43 → 2026-12-04 11:04 (18.4 h)

**Setup.** Base fw 0.8 on the CYD (relay LED only, no actuator, no DS18B20), Heltec WiFi Kit 8
room node (`heltec8_sht31`), both on USB to the PC. `sim start real`, offset −20 K, AUTO, normal
schedule, BALANCED. The PC logger did **not** run, so the night was read back from the SD card
afterwards with `tools/bench/pull_sd.py` (fw 0.9). Raw files: `tools/bench/runs/2026-12-03-night/`.

**How it ended.** At 11:04:38 a `power-on` reset of **both** boards (the Heltec's report counter
also restarted then), most likely a USB power event on the PC. It was not a firmware fault. The
model lives in RAM, so the simulation ended there. Then the base ran normally on the real room,
which had cooled to 18.4 °C, and correctly heated it back to 20 °C (relay LED only).

| Check | Result |
|---|---|
| OFF_MIN | **Pass.** 53 open/close cycles, shortest close→open gap exactly 300 s |
| ON_MIN | **Pass.** Shortest open 180 s, all automatic closes ≥ 180 s |
| Pulses / hour | **Pass.** Max 6 (06:00–08:00 recovery/morning), limit 8 |
| Comfort hold (evening) | **Pass, but flattered.** 18:00–22:30 model air 19.69–20.48 (mean error +0.06 °C), 7 pulses, 21 min open in 4.5 h. The model started at room temperature (mass 19.9 °C), so the evening lived on stored heat (mean u ≈ 0.02). Not a steady state |
| 22:30 setback | **Pass.** Coast: no pulse until 00:11, while the model fell 20.1 → 18.5 °C |
| Night | **Pass.** 01:00–05:30 at −6…−7 °C outdoor: air 18.20–18.99, 7 pulses, 21 min open in 4.5 h, no continuous ON |
| Morning recovery | **Pass.** Preheat from 05:30 (`preheat_min` 60): one 12.5 min open while > 1.5 °C below, then pulses at u ≈ 0.32 (< uc). No overshoot (max +0.16 °C). Air was 19.7 °C at 06:30 and reached 19.85 °C only at ~07:30: the last 0.3 °C comes slowly (I-term, TI 120 min) |
| Morning comfort | 07:30–11:04: air 19.79–20.16, 16 pulses, 48 min open in 3.6 h (u ≈ 0.2–0.3). The mass had fallen to 17.9 °C overnight: this is the setback being paid back, and the representative part of the run |
| Billed time | **Pass.** Base billed 1620 s (12-03 after the start) + 7058 s (12-04) = **8678 s = model open 8678 s**, exactly. 56.8 kWh delivered by the model = **0.39 kWh per billed minute** |
| Robustness | **Pass** until the power event: no reboot in 18.4 h (`uptime` monotonic), no gap in the per-minute log, `dropped: req 0 log 0` |
| REAL ambient | **Problem.** From 19:05 the base got no temperature from the node, although frames kept arriving every 30 s (`node_age` ≤ 59 s). After 5 min the model switched to the synthetic outdoor (`sim_ambient` 2) for the rest of the night. Frames that arrive without a reading = the node flagged **sensor error**. The power cycle at 11:04 cured it (0 errors since). Not proven: the node's error counter restarted with it |
| Restore | Not tested (`sim stop` never ran) |

**Findings and follow-ups** (also in [10](10-roadmap.md)):

1. **Billed counter lost at the reboot** (117.6 min / 36 pulses missing on Home and in the 12-04
   `day` event at 11:04; the SD per-minute log still has everything). *Corrected diagnosis
   (2026-12-05):* the counters ARE persisted (NVS, every 30 min, with the day number), but during
   a simulation the base saved the learned state frozen at `sim start`, counters included, so the
   reboot restored the counters of 19:05. **Fixed in base fw 0.10:** during a simulation only the
   learned values stay frozen, the counters are saved live, and every valve close schedules a
   save within a minute.
2. **Node sensor stuck, silently.** The node only recovered the I²C bus, it never re-initialised
   the SHT after repeated errors, and during a simulation the base logged nothing. **Fixed in node
   fw 0.4 / base fw 0.10:** escalating self-recovery on the node (SHT break + soft reset + I²C
   general-call reset at 3 failed reports, I²C restart at 6, again at 12/15, node restart at 20 =
   10 min), error counters in every report, base log lines "room node: SENSOR ERROR" / "sensor ok
   again" / "room node restarted", SISTEMA and the web page show the counters. Meanwhile the base
   keeps using the last reading for `hold_s` (20 min), so a restart that cures it costs nothing.
3. **Warm start.** A run that should show comfort at steady state needs ≥ 6 h of model time first
   (start in the morning, or add a pre-conditioning option to `sim start`).
4. **USB.** Keep the boards on a powered hub, and disable USB selective suspend / sleep on the PC
   for the night. The first open of COM3 from Windows reset the CYD once (see the note above).
5. **Heltec link.** 1237 of 1302 reports ACKed (95 %) since 11:04, including the base reflashes.
   OK for now, check again on the next run.

**Tooling added after this run (base fw 0.9):** console `ls` / `cat` and `tools/bench/pull_sd.py`.
The first version of `cat` rebooted the base through the loop watchdog (10 s) on an 80 kB file.
It now feeds the watchdog per chunk. Verified: the full 300 kB `/log` pulled with no reboot.
