# Handoff — remote access built (2026-12-28, base fw 0.11)

Branch **`remote-access-plan`**, pushed. Everything below runs in tests on a PC; **nothing has run on a CYD, on the real
VPS or in the real Home Assistant.** Design, state and reasons: [docs/17](docs/17-remote-access.md).

| Part | Where | Tested how |
|---|---|---|
| Base fw 0.11: network (off by default), log copy, remote requests | `firmware/src/base/net.cpp`, `lib/tm_sync` | Rules: native tests with memory checks. `net.cpp` itself: compiles, no more |
| Planned return (D39), pages RITORNO and RETE, web page sections | `lib/tm_control/src/tm_return.*`, `ui_menu.cpp`, `web_page.h` | Native tests, rendered screens, browser test |
| SD: daily event files, `nt-<boot>.csv`, `card.id`, new columns | `logger.cpp` | Compiles; formats read by `tm_logs.py` and the relay |
| VPS | `server/` | 28 tests, real brokers over TLS; installer run once on Ubuntu 24.04 (systemd stubbed) |
| Home Assistant | `ha/` | 6 tests in a test Home Assistant 2026.10 |

## Next, in this order

1. **Decide on the overnight work** (laptop, `sleepytoken\nights`): firmware fixes F1–F5 and docs 15, 16 are uncommitted.
   F2–F5 change `tm_controller.cpp`, which this branch also touches (a few lines): merge them on top of it.
2. **CYD on the bench:** docs/17 §11, steps 1–8. Step 6 (free memory with TLS) decides whether the design holds.
3. **VPS after the reset** (and the domain, now or later): [server/README.md](server/README.md).
4. **Home Assistant:** [ha/README.md](ha/README.md). First replace the broker login with a strong one.
5. Answer Q1 and Q2 (docs/17 §10): can the repeater stay on, can its channel be fixed to 1?

## Good to know

- Flash is at 82.7 % of the slot. The network adds about 4.6 kB of static RAM even when off.
- After flashing 0.11, going back to 0.10 is safe for settings; 0.10 writes to `events.csv` again.
- Local build without the PlatformIO registry is possible, but CI is simpler: push and read the result.
- Not started: signed remote firmware update (S7); the return is not in the Python simulator.

---

# Handoff — session 2026-12-04/05 (base fw 0.10, node fw 0.4)

Branch **`bench1-followups`** (not pushed from this session: no Git credentials in the agent's
shell). To publish it, from the repo folder:

```
git push -u origin bench1-followups
```

then open a pull request to `main` on GitHub (`Phoenix1o1/ThermoMade`). Do NOT commit
`firmware/include/secrets.h` (git-ignored) or the three regenerated plots in `docs/img/`
(`modulator.png`, `sim_cold_start.png`, `sim_steady.png`: they changed before this session and
were left out on purpose).

## What was asked

Code corrections after bench run 1; self-recovery for lost temperatures with a learned "sample
day"; a review + polish pass (usability, style) by two agents; generous SD logging; remote
updating; power saving against heat in the box; status LED (red error, blue idle, adjustable
heartbeat while heating); validity time for sensor readings; better humidity/ventilation advice,
open-window and cooking detection; Heltec battery report.

## What was done (commits on the branch)

| Commit | Content |
|---|---|
| `4349ca1` | Control lib: `hold_s` validity time (held reading, integral frozen), `DayProfile` (48 half hours) used by LIMP, `WindowDetector` (open-window pause, tap to resume), steam detection, clock-back keeps counters. 68 native tests |
| `089e93d` | Base fw 0.10: protocol health readings + `kCmdOta` + HelloAck nonce (re-pairing a node whose boot counter went back), node health on the base, billed counters saved within a minute of every close (the bench-1 loss was the simulation's frozen state, not RAM-only counters), profile saved hourly, new log columns, logger heartbeat |
| `f54915a` | Status LED (`led.cpp`), CPU 80 MHz with the screen off, shared Italian status texts (`status_text.cpp`); node fw 0.4: sensor self-recovery (resets → I²C restart → node restart after 10 min), battery on A0 (`bat cal`), nonce echo, OTA client |
| `5c58a3d` | Remote updates (web upload to SD, base update from SD with rollback guard, node OTA, `/www` page override, console `put`, `tools/bench/push_sd.py`, `tools/ota/tm_ota.py`), new API fields/commands, touch-UI polish (agent 1: LED E RISPARMIO + MANUTENZIONE pages, tap-to-resume, review fixes, previews), web page rework (agent 2: banners, toasts, settings sections, files, mock + browser test) |
| (last) | Docs: 04, 06, 07, 09, 10, 14, firmware/README, CLAUDE.md, this file |

Details: `CLAUDE.md` status, `docs/10-roadmap.md` (decisions D32–D36), `docs/04` §1/§6/§6.3/§6.4/§7,
`docs/06` (protocol v2.1), `docs/09` (log columns), `docs/07` (screens, web API),
`firmware/README.md` §6 (updates, battery).

## Verified on the bench (CYD on COM3, Heltec on COM4)

- Base fw 0.10 and node fw 0.4 flashed and running; node health on `status`
  (fw, boot, sensor errors, battery "none (USB)"), CPU drops to 80 MHz with the screen off,
  chip ≈ 53 °C, LED state machine reports `idle`/`warning`.
- Console: `time`, `led`, `power tx 8`, `update` (missing file → clear error), `put` via
  `push_sd.py` (CRC-checked, ~2.8 KB/s).
- **Node OTA end to end**: `push_sd.py COM3 <heltec image>` → `node ota` → node joins
  `TermoMade-AD5D`, downloads `/fw/heltec8_sht31.bin`, restarts (boot counter 9 → 10 → 11).
  One of three attempts got lost (commands are unacknowledged) → the base now repeats
  reboot/OTA on up to 3 reports until the node restarts.
- **Base self-update from the SD card**: `push_sd.py` copied the 1.39 MB image to `/fw/base_cyd.bin`
  (8 min over USB), `update` flashed it, the base restarted (`reset software`), showed
  `FIRMWARE ON TRIAL` and logged `[fw] new firmware confirmed (no rollback)` after 2 min.
- Native tests: 5 suites pass. Web page: browser test against the mock passes (agent 2).
  UI previews regenerated and reviewed (agent 1).

## NOT verified (do these next)

1. **Web API on the real base** (the laptop must join the base's Wi-Fi, which drops its internet):
   `python tools/ota/tm_ota.py status`, open http://192.168.4.1, check the new sections, upload a
   file, download a log. The page was only tested against `tools/web_mock/mock_server.py`.
2. **LED colours/brightness by eye** (the RGB LED is on the back of the CYD): `led test 255 0 0 3`,
   then watch idle (blue breath), `boost 5` (orange heartbeat), unplug the node (amber, then red
   when LIMP starts after 20 min). Adjust on LED E RISPARMIO.
3. **Open-window pause on real air**: open a window near the node; expect "Finestra aperta?"
   within ~10 min, tap the info line to resume. Tune `window_drop_c` if it triggers on its own.
4. **Node battery**: attach a cell, `bat` on the node console, `bat cal <mV>` with a multimeter.
   The bench Heltec reads raw 2 on A0 without a battery; if the board revision has no divider to
   A0, add one (see firmware/README §6).
5. **Bench run 2** (overnight, like run 1, `tools/bench/overnight_log.py`), now also checking:
   counters across a reboot during the simulation, `sim stop` restore, held readings when the node
   is unplugged for < 20 min (no LIMP, "(stima)"), node sensor recovery lines in events.csv.
6. DS18B20 still not wired on the bench (`base-lost` alarm is expected there).

## Toolchain notes for this laptop

- PlatformIO from **PowerShell**: `python -m platformio run -e base_cyd` (in `firmware/`). Under
  Git Bash/MSYS it refuses esptool (ESP8266 builds fail there).
- Native tests need g++: WinLibs at
  `%LOCALAPPDATA%\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe\mingw64\bin`
  (prepend to PATH), then `python -m platformio test -e native`.
- UI previews: same g++ on PATH, `LGFX_DIR=<.pio>/libdeps/base_cyd/LovyanGFX/src bash tools/ui_preview/build.sh`.
- Web page test: `python tools/web_mock/test_page.py` (Playwright driving the installed Edge).
- Python tools with `/fw/...` arguments under Git Bash: `MSYS_NO_PATHCONV=1`.
- Serial: the first port open from Windows can reset the CYD (CH340).

## GitHub

`gh` 2.106.1 was installed with winget (`C:\Program Files\GitHub CLI\gh.exe`). Log in once:
`gh auth login --hostname github.com --git-protocol https --web`, then `gh auth setup-git`; after
that `git push -u origin bench1-followups` and `gh pr create --base main` work.
