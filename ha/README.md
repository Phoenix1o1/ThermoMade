# TermoMade in Home Assistant

Works only together with the VPS ([server/README.md](../server/README.md)). Home Assistant's Mosquitto calls the
VPS; no port is opened at home. Needs Home Assistant 2025.11 or newer with the Mosquitto broker app.

## Set up

1. **Broker login.** In the Mosquitto app, make sure no login has a guessable password. The bridge connects this
   broker to the outside, so do this first. Devices that use the old login must get the new one.
2. **Bridge.** From `server/out/homeassistant/` copy
   - `termomade-ca.crt` to `/ssl/`
   - `termomade.conf` to `/share/mosquitto/` (create the folder)

   In the Mosquitto app's configuration set `customize: active: true` (folder `mosquitto`) and restart the app. Its log
   shows `Connecting bridge termomade`, and no error after it.
3. **Integration.** Copy `ha/custom_components/termomade/` to `/config/custom_components/`, restart Home Assistant,
   then Settings > Devices > Add integration > **TermoMade**. The device name is the one in `site.toml`.
4. **Optional:** [examples/dashboard.yaml](examples/dashboard.yaml), [examples/alerts.yaml](examples/alerts.yaml).

**New domain or address?** Only `termomade.conf` changes: run `tmctl.py render`, copy it again, restart the
Mosquitto app. Entities and history stay.

## What you get

| | While the house is offline |
|---|---|
| `climate.termomade`: AUTO, HEAT (presets comfort = GIORNO, sleep = NOTTE, away = VIA), OFF | Unavailable |
| Temperature, humidity, valve, minutes open today, window, problem, signal, battery | Unavailable, never an old value |
| **Planned return**, cancel return | Works: the VPS passes it on when the house connects, or drops it once the date has passed |
| Last seen, last request and its result, history copied until | Shown |
| Statistics `termomade:termomade_temperature`, `_humidity`, `_setpoint`, `_valve_open` | Filled in later, hour by hour, with the real times |

The offline weeks appear in **statistics** (statistics graph card, `termomade:...`), not in the history of the
entities: Home Assistant cannot insert old values there. Every minute is on the VPS.

A request can be refused: the result says why. Most often `local_change`: somebody touched the thermostat after
you did.

## Tests

`pip install pytest-homeassistant-custom-component`, then `pytest` in `ha/`. CI does it.
