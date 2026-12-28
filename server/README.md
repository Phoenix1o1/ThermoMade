# TermoMade on the VPS

A Mosquitto broker with its own certificate authority, and `tm-relay`, which copies the thermostat's SD logs and
passes requests on. Design and reasons: [docs/17](../docs/17-remote-access.md).

Needs Debian 12+ or Ubuntu 24.04+ with about 100 MB of memory free, and **one** open TCP port (8883). It can share the VPS
with other things, as long as nothing else uses Mosquitto.

## Set up

On your computer (needs Python 3.11+, `openssl` and `mosquitto_passwd`), or directly on the VPS:

```bash
cd server
cp site.example.toml site.toml      # set address (or domain)
python3 tmctl.py render             # keys, passwords and every configuration file -> out/
```

On the VPS, with the `server` folder copied there:

```bash
sudo python3 tmctl.py install
python3 tmctl.py check
```

Also open the port in the provider's firewall. Then:

- **Thermostat:** phone on its Wi-Fi, http://192.168.4.1 > Impostazioni > Rete: Wi-Fi name and password, paste
  `out/thermostat.txt`, *Accendi rete*.
- **Home Assistant:** [ha/README.md](../ha/README.md).

**Copy `secrets/` to a safe place.** With it a new VPS can take over without touching the thermostat or Home
Assistant, except for the address. Without it both must be set up again. `site.toml`, `secrets/` and `out/` are
git-ignored; this repository is public.

## When you get the domain, or a new VPS

1. Point the domain (A record) to the VPS.
2. Set `domain` in `site.toml`, then `render` and `install` again. The old address keeps working, so nothing
   breaks in between.
3. Thermostat: Rete > *Solo indirizzo* (or console `net host <domain>`). Home Assistant: copy
   `out/homeassistant/termomade.conf` again.

On an empty new VPS the thermostat sends its logs again by itself, the last 60 days first.

## Look after it

| | |
|---|---|
| Log | `journalctl -u tm-relay -f` |
| Copies of the SD files | `/var/lib/tm-relay/log/<card>/`: `tools/analysis/tm_logs.py summary` reads them |
| Database | `/var/lib/tm-relay/termomade.sqlite`; made from the files, can be deleted |
| Backup | nightly in `/var/backups/tm-relay`, 7 kept. Fetch them to a machine at home |

## Tests

`pip install pytest paho-mqtt`, then `pytest` here (needs `g++`, `mosquitto`, `openssl`). The simulated thermostat uses the
firmware's own message code. Covered: 50 cuts on a line that loses, repeats and reorders messages; swapped
card; wrong clock; old and repeated requests; access rules; the change from address to domain.
