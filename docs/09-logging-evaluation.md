# 09 — Logging & proving the savings

## What is logged

### Per minute (daily CSV on microSD `/log/YYYY-MM-DD.csv`, implemented in v0.1)

```
unix,local,uptime_s,t_ctrl,src,t_room,rh,t_base,t_base_corr,offset,sp,mode,period,boost,u,p,i,valve,reason,billed_today_s,pulses_today,alarms,limp,humidity,dew_c,rssi,node_age_s,arrival,light_pct
1794256920,2026-11-09 21:42:00,3600,20.31,1,20.28,41.2,21.42,20.34,1.080,20.00,0,0,0,0.1800,-0.1900,0.3700,1,1,3780,9,0,0,1,6.9,-61,12,0,37
```

- `src`: 0 none, 1 fused, 2 room only, 3 CYD only. `mode`: 0 AUTO, 1 COMFORT, 2 NIGHT, 3 AWAY,
  4 OFF. `period`: 0 Comfort, 1 Night. `reason`: `tmc::ValveReason` (1 pulse, 2 continuous,
  4 boost, 5 limp, 6 target reached, 7 no demand, 12 arrival, ...). `humidity`: 1 ok, 2 too dry,
  3 too humid. `arrival`: 1 while ARRIVO's forced hour runs. `light_pct`: room light 0–100 %
  from the CYD's LDR (empty until its scale is learned).
- **Since base fw 0.10** ten more columns follow `light_pct`: `held` (1 = control on a held
  reading, docs/04 §1), `window` (open-window pause), `limp_profile` (LIMP follows the day
  profile), `chip_c` (ESP32 die temperature: heat in the box), `cpu_mhz` (80 while the screen is
  off with eco on), `node_bat_mv`, `node_bat_pct` (empty without a measured battery),
  `node_sensor_err`, `node_err` (failed reads in a row), `node_err_total`. `humidity` can also be
  4 = steam. In the simulation files they come before the `sim_*` columns. The first line written
  to a file after every boot repeats the header, so a day file that spans a firmware update is
  still read correctly (`tm_logs.py` reads columns by header name).
- Empty fields for sensors that are missing or invalid.
- **Since base fw 0.11** two more columns follow: `boot` (number of the start) and `time_src` (0 none, 1 node RTC,
  2 manual/phone, 3 SD card: approximate, 4 internet).
- Without a valid clock the lines go to `/log/nt-<boot>.csv`. When the clock gets set, a line
  `#anchor,<boot>,<unix>,<uptime_s>` follows there, so they can be dated afterwards. (`notime.csv` until fw 0.10.)
- `/log/card.id`: random number of the card, for the copy on the VPS ([17](17-remote-access.md)).
- During a bench simulation ([14](14-bench-test.md)) the lines go to `/log/sim-YYYY-MM-DD.csv`
  instead. These have the same columns plus `sim_ambient` (0 real, 1 synthetic, 2 real→synthetic
  fallback), `sim_air`, `sim_mass`, `sim_return`, `sim_out`, `sim_power_w`, `sim_valve`,
  `sim_open_s`, `sim_heat_kwh` and `real_room` (the real node's reading). `tm_logs.py` and the
  SD housekeeping skip them, so a test never mixes with the real history.
- Each line is appended and the file closed again: a power cut loses at most one line.
- **Time backup:** `/time.txt` (`TMTIME,<unix UTC>`) is rewritten every minute while the clock is
  valid (via `/time.tmp` + rename). After a power cut, if the clock is not set by anything else,
  the base starts from that time: behind by the length of the cut, shown as "da SD, circa" /
  "SD card, approximate". The node's DS3231 or the phone replace it as soon as they answer, and it
  is never copied into a node's RTC.
- When the card is more than 90 % full the oldest daily files are deleted (checked once a day).
  A year of logs is ~60 MB.
- Files only grow and never change name (needed for the copy). The rotation of `events.csv` and `notime.csv` ended with
  fw 0.10; `tm_logs.py` reads old and new names.
- Planned: a RAM ring buffer of 24 h for the web charts, a header line with the parameters.

### Events (`/log/ev-YYYY-MM-DD.csv`; one `events.csv` until fw 0.10)

`unix,local,uptime_s,event,a,b,x,y` with events `valve_open`/`valve_close` (a = reason,
x = u, y = temperature), `mode` (a = new, b = previous), `setpoint` (x = value), `source`,
`arrival` (a = 1 forced hour starts, 0 ends; x = temperature),
`limp_on`/`limp_off`, `alarm_on`/`alarm_off` (a = bit), `day` (x = billed minutes, y = pulses of
the day that ended), `window` (a = 1 pause starts, 0 ends; x = drop °C), `boot`, and free `text`
lines (boot reason, time set, schedule changed, learning reset, restart, room node sensor error /
ok again / restarted, firmware update from SD, new firmware confirmed).

Note: the daily counters survive a reboot on the same day. Since base fw 0.10 they are saved
within a minute of every valve close (and every 30 min), so a power cut loses at most the
minute in progress; during a bench simulation the counters are saved live too (only the learned
values stay frozen). Bench run 1 lost 2 h of counters because the whole learned state, counters
included, was frozen during the simulation. The SD files are the source of truth for totals.

### Daily summary (`/log/summary.csv`, one row per day) — planned

`date, billed_min, pulses, cycles, mean_t, rms_err, max_over, min_under, t_out_mean, hdd, billed_per_hdd, controller (PULSE|CLASSIC), night_sp, notes`

## KPIs

| KPI | Definition | Why |
|---|---|---|
| **Billed minutes/day** | Σ valve-open time | What you pay (pure-time meters) |
| **Billed minutes per HDD** | billed_min / HDD, HDD = max(0, 20 − T_out,day-mean) | Weather-normalised comparison (Italian degree-days use a 20 °C base) |
| Comfort RMS | √mean((T − SP)²) over occupied time | Stability |
| In-band % | time with abs(T − SP) ≤ 0.3 °C | Stability, easy to read |
| Overshoot | max(T − SP) after each cold start / setpoint rise | The original complaint |
| Valve cycles/day | count of OPEN transitions | Wear |
| Heat per pulse (pipe node) | ≈ C_circuit × (T_supply − T_return,start) | Pulse efficiency, model calibration |

Without an outdoor node, outdoor temperatures for HDD come later, at home: download the
season's daily means for the town from a weather archive (e.g. Open-Meteo historical API or the
regional ARPA station) and join them to the daily summary. The house itself stays offline.

## Baseline vs TermoMade

The old thermostat is removed when the box goes on the 503, so comparisons work like this:

1. **Last season (free baseline):** the condominium statement lists your valve hours for the
   season. Divide by the season's HDD (archive data) → **hours per HDD, old thermostat**.
   Note whether a night setback was in use: deep setbacks cost hours too
   ([04 §5](04-control-algorithm.md#5-recovery-cold-start-morning-boost)).
2. **CLASSIC days (same hardware, same season):** TermoMade has a built-in `CLASSIC` controller
   (±0.2 °C on/off, exactly the simulator's `hyst`). Run it on **alternate days** (or 2-day
   blocks, because of the thermal mass) for 2–4 weeks, with the same setpoints and schedule. Alternating
   spreads the weather between both controllers.
3. **Compare** billed min/HDD (and comfort KPIs) PULSE vs CLASSIC, and the season total vs last
   season.
4. Read the condominium hour counter (if it has a display) weekly and photograph it, so the logs
   can be cross-checked against what is billed.

Expected from simulation: about −30 % billed minutes with RMS error from ~0.5 °C down to
~0.15 °C. Reality will differ. This tells you by how much.

## Using the logs to improve the model

`tools/sim` gets a `fit.py` (Phase 4) that reads the CSVs and fits the plant parameters (circuit
heat capacity, radiator power, building time constants) by matching the logged room temperature to
the logged valve state. Then re-tune KP/TI in simulation before changing the house.

## Analysis tool

`tools/analysis/tm_logs.py` (summary, plot, fit, compare) reads these files on a PC; see
`tools/analysis/README.md`. Tested on simulated logs only so far.
