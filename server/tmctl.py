#!/usr/bin/env python3
"""Sets up the VPS for TermoMade (docs/17). Everything comes from site.toml.

  python3 tmctl.py render      make keys (first time only) and all configuration files in out/
  sudo python3 tmctl.py install    on the VPS: install and start the broker, the relay and the backup
  python3 tmctl.py check       from anywhere: can the VPS be reached, is the certificate right?

Changing the domain or address: edit site.toml, render, install. Keys, passwords and data stay, so the
thermostat and Home Assistant only need the new address (out/thermostat.txt, out/homeassistant/).

secrets/ holds the certificate authority and the passwords: keep a copy off the VPS, never in Git."""
import argparse
import base64
import hashlib
import ipaddress
import json
import os
import re
import secrets as rnd
import shutil
import socket
import ssl
import subprocess
import sys
import textwrap
import tomllib

HERE = os.path.dirname(os.path.abspath(__file__))
ETC, MOSQ = "/etc/tm-relay", "/etc/mosquitto/termomade"
LIB, DATA, BACKUP = "/opt/tm-relay", "/var/lib/tm-relay", "/var/backups/tm-relay"
HOST = re.compile(r"(?=.{1,64}$)[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?(\.[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?)*")


def die(msg):
    sys.exit("tmctl: " + msg)


def run(*cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode:
        die("%s failed:\n%s" % (" ".join(cmd), r.stderr.strip()))
    return r.stdout


def site(path):
    if not os.path.exists(path):
        die("%s not found: copy site.example.toml to site.toml and fill it in" % path)
    with open(path, "rb") as f:
        c = tomllib.load(f)
    unknown = set(c) - {"domain", "address", "port", "device", "timezone", "first_days"}
    if unknown:
        die("unknown setting in %s: %s" % (path, ", ".join(sorted(unknown))))
    c = {"domain": "", "address": "", "port": 8883, "device": "termomade", "timezone": "Europe/Rome", "first_days": 60, **c}
    for k in ("domain", "address"):
        c[k] = c[k].strip()
        if c[k] and not HOST.fullmatch(c[k]):
            die("%s = %r is not a name or an IPv4 address (no https://, no port)" % (k, c[k]))
    c["host"] = c["domain"] or c["address"]
    if not c["host"]:
        die("set domain or address in %s first" % path)
    if not isinstance(c["port"], int) or not 1 <= c["port"] <= 65535 or c["port"] == 1883:
        die("port must be 1..65535 and not 1883 (used inside the VPS)")
    if not re.fullmatch(r"[a-z0-9_]{1,16}", c["device"]):
        die("device: 1-16 lower case letters, digits, _")
    return c


def write(path, text, mode=0o644):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, mode)
    with os.fdopen(fd, "w") as f:
        f.write(text)
    os.chmod(path, mode)


def mosquitto_hash(password):
    """What mosquitto_passwd writes (PBKDF2-SHA512), so render also runs where Mosquitto is not installed."""
    salt = os.urandom(12)
    h = hashlib.pbkdf2_hmac("sha512", password.encode(), salt, 101, 64)
    return "$7$101$%s$%s" % (base64.b64encode(salt).decode(), base64.b64encode(h).decode())


def make_secrets(d):
    os.makedirs(d, mode=0o700, exist_ok=True)
    os.chmod(d, 0o700)
    ca, key = os.path.join(d, "ca.crt"), os.path.join(d, "ca.key")
    if not os.path.exists(key):
        old = os.umask(0o077)
        run("openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", key)
        os.umask(old)
        run("openssl", "req", "-x509", "-new", "-key", key, "-sha256", "-days", "10950", "-subj", "/CN=TermoMade CA", "-out", ca,
            "-addext", "basicConstraints=critical,CA:TRUE,pathlen:0", "-addext", "keyUsage=critical,keyCertSign")
    p = os.path.join(d, "passwords.json")
    if not os.path.exists(p):
        write(p, json.dumps({u: rnd.token_urlsafe(24) for u in ("base", "relay", "home")}, indent=1), 0o600)
    with open(p) as f:
        return json.load(f)


def make_cert(d, c, out):
    """Server certificate for the domain and the address; made again only when they change or it gets old."""
    names = []
    for h in (c["domain"], c["address"]):
        if not h:
            continue
        try:
            ipaddress.ip_address(h)
            names += ["IP:" + h, "DNS:" + h]      # the ESP32's TLS library compares an address as text
        except ValueError:
            names.append("DNS:" + h)
    crt, key, tag = (os.path.join(d, "server." + x) for x in ("crt", "key", "names"))
    same = os.path.exists(crt) and os.path.exists(tag) and open(tag).read() == ",".join(names)
    if not same or subprocess.run(["openssl", "x509", "-checkend", str(365 * 86400), "-noout", "-in", crt], capture_output=True).returncode:
        if not os.path.exists(key):
            old = os.umask(0o077)
            run("openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", key)
            os.umask(old)
        ext = os.path.join(d, "server.ext")
        write(ext, "basicConstraints=CA:FALSE\nkeyUsage=digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName=%s\n" % ",".join(names))
        csr = run("openssl", "req", "-new", "-key", key, "-subj", "/CN=" + c["host"])
        run("openssl", "x509", "-req", "-CA", os.path.join(d, "ca.crt"), "-CAkey", os.path.join(d, "ca.key"), "-CAcreateserial", "-sha256",
            "-days", "3650", "-extfile", ext, "-out", crt, input=csr)
        write(tag, ",".join(names))
        os.remove(ext)
    shutil.copy(crt, os.path.join(out, "mosquitto", "server.crt"))
    shutil.copy(key, os.path.join(out, "mosquitto", "server.key"))
    os.chmod(os.path.join(out, "mosquitto", "server.key"), 0o600)


def render(a):
    c = site(a.site)
    pw = make_secrets(a.secrets)
    out, dev = a.out, c["device"]
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "mosquitto"))
    make_cert(a.secrets, c, out)
    with open(os.path.join(a.secrets, "ca.crt")) as f:
        ca = f.read()

    def o(name, text, mode=0o644):
        write(os.path.join(out, name), textwrap.dedent(text).lstrip("\n"), mode)
    o("mosquitto/termomade.conf", f"""
        # made by tmctl.py from site.toml
        per_listener_settings false
        allow_anonymous false
        password_file {MOSQ}/passwd
        acl_file {MOSQ}/acl
        message_size_limit 8192
        max_queued_messages 200

        # the thermostat and Home Assistant, from the internet
        listener {c['port']}
        certfile {MOSQ}/server.crt
        keyfile {MOSQ}/server.key
        tls_version tlsv1.2
        max_connections 30

        # the relay, inside the VPS
        listener 1883 127.0.0.1
        """)
    o("mosquitto/acl", f"""
        # thermostat: only its own reports; reads only what is meant for it
        user base
        topic write tm/{dev}/online
        topic write tm/{dev}/state
        topic write tm/{dev}/log/list
        topic write tm/{dev}/log/data
        topic write tm/{dev}/ack
        topic read tm/{dev}/log/want
        topic read tm/{dev}/cmd

        user relay
        topic readwrite tm/{dev}/#
        topic readwrite ha/{dev}/#

        # Home Assistant: requests and confirmations, nothing of the thermostat directly
        user home
        topic read ha/{dev}/state/#
        topic read ha/{dev}/history/batch
        topic write ha/{dev}/history/ack
        topic write ha/{dev}/set/#
        """)
    p = os.path.join(out, "mosquitto", "passwd")
    write(p, "".join("%s:%s\n" % (u, mosquitto_hash(v)) for u, v in pw.items()), 0o600)
    o("relay.toml", f"""
        host = "127.0.0.1"
        port = 1883
        user = "relay"
        password = "{pw['relay']}"
        device = "{dev}"
        data = "{DATA}"
        timezone = "{c['timezone']}"
        first_days = {c['first_days']}
        """, 0o600)
    o("tm-relay.service", f"""
        [Unit]
        Description=TermoMade relay
        After=network.target mosquitto.service
        Wants=mosquitto.service

        [Service]
        User=tm-relay
        WorkingDirectory={LIB}
        ExecStart=/usr/bin/python3 -m tm_relay {ETC}/relay.toml
        Restart=always
        RestartSec=10
        StateDirectory=tm-relay
        NoNewPrivileges=yes
        ProtectSystem=strict
        ProtectHome=yes
        PrivateTmp=yes
        PrivateDevices=yes
        MemoryMax=300M

        [Install]
        WantedBy=multi-user.target
        """)
    o("tm-relay-backup.service", f"""
        [Unit]
        Description=TermoMade backup of the log copies

        [Service]
        Type=oneshot
        UMask=0077
        ExecStart=/bin/sh -c 'tar -C {DATA} -czf {BACKUP}/new.tgz log && mv {BACKUP}/new.tgz {BACKUP}/termomade-$(date +%%u).tgz'
        """)
    o("tm-relay-backup.timer", """
        [Unit]
        Description=TermoMade backup, nightly (7 kept)

        [Timer]
        OnCalendar=*-*-* 03:40
        Persistent=true

        [Install]
        WantedBy=timers.target
        """)
    head = f"host = {c['host']}\nport = {c['port']}\n"
    write(os.path.join(out, "thermostat.txt"), "# Paste all of this on the thermostat's page: Impostazioni > Rete > Server\n"
          + head + f"device = {dev}\nuser = base\npass = {pw['base']}\n" + ca, 0o600)
    o("homeassistant/termomade-ca.crt", ca)
    o("homeassistant/termomade.conf", f"""
        # Bridge from Home Assistant's Mosquitto to the VPS. Put it in /share/mosquitto/ and the certificate in
        # /ssl/, set "customize: active: true" in the Mosquitto app, restart it (ha/README.md).
        # Home dials out; only these topics cross, all of them below termomade/{dev}/.
        connection termomade
        address {c['host']}:{c['port']}
        bridge_cafile /ssl/termomade-ca.crt
        bridge_tls_version tlsv1.2
        remote_clientid home-{dev}
        remote_username home
        remote_password {pw['home']}
        cleansession false
        try_private false
        keepalive_interval 60
        restart_timeout 10 300
        notifications true
        notifications_local_only true
        notification_topic termomade/{dev}/bridge
        topic state/# in 1 termomade/{dev}/ ha/{dev}/
        topic history/batch in 1 termomade/{dev}/ ha/{dev}/
        topic history/ack out 1 termomade/{dev}/ ha/{dev}/
        topic set/# out 0 termomade/{dev}/ ha/{dev}/
        """, 0o600)
    print("Ready in %s for %s:%d" % (out, c["host"], c["port"]))
    print("  VPS:            copy this folder there and run  sudo python3 tmctl.py install")
    print("  Thermostat:     paste thermostat.txt on its page (Impostazioni > Rete)")
    print("  Home Assistant: homeassistant/termomade.conf and termomade-ca.crt, see ha/README.md")
    print("  Keep a copy of %s somewhere safe." % a.secrets)


def install(a):
    if not hasattr(os, "geteuid") or os.geteuid() != 0:
        die("install runs on the VPS (Linux), with sudo")
    import grp
    import pwd
    out = a.out
    if not os.path.exists(os.path.join(out, "relay.toml")):
        die("nothing in %s: run render first" % out)
    c = site(a.site)
    env = dict(os.environ, DEBIAN_FRONTEND="noninteractive")
    print("packages...")
    run("apt-get", "update", env=env)
    run("apt-get", "install", "-y", "mosquitto", "mosquitto-clients", "python3-paho-mqtt", "tzdata", env=env)
    try:
        pwd.getpwnam("tm-relay")
    except KeyError:
        run("useradd", "--system", "--home", DATA, "--shell", "/usr/sbin/nologin", "tm-relay")
    uid, gid = pwd.getpwnam("tm-relay").pw_uid, grp.getgrnam("tm-relay").gr_gid
    mq = pwd.getpwnam("mosquitto")

    def put(src, dst, mode, owner=(0, 0)):
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy(os.path.join(out, src), dst)
        os.chown(dst, *owner)
        os.chmod(dst, mode)
    for f in ("passwd", "acl", "server.crt", "server.key"):
        put("mosquitto/" + f, os.path.join(MOSQ, f), 0o600, (mq.pw_uid, mq.pw_gid))
    put("mosquitto/termomade.conf", "/etc/mosquitto/conf.d/termomade.conf", 0o644)
    put("relay.toml", os.path.join(ETC, "relay.toml"), 0o600, (uid, gid))
    shutil.rmtree(LIB, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "tm_relay"), os.path.join(LIB, "tm_relay"), ignore=shutil.ignore_patterns("__pycache__"))
    os.makedirs(BACKUP, mode=0o700, exist_ok=True)
    for f in ("tm-relay.service", "tm-relay-backup.service", "tm-relay-backup.timer"):
        put(f, os.path.join("/etc/systemd/system", f), 0o644)
    run("systemctl", "daemon-reload")
    run("systemctl", "enable", "mosquitto", "tm-relay", "tm-relay-backup.timer")
    run("systemctl", "restart", "mosquitto", "tm-relay", "tm-relay-backup.timer")
    if shutil.which("ufw") and "Status: active" in run("ufw", "status"):
        run("ufw", "allow", "%d/tcp" % c["port"])
        print("ufw: port %d opened" % c["port"])
    print("Installed. Open TCP port %d in the provider's firewall too, then: python3 tmctl.py check" % c["port"])


def check(a):
    c = site(a.site)
    ctx = ssl.create_default_context(cafile=os.path.join(a.secrets, "ca.crt"))
    try:
        with socket.create_connection((c["host"], c["port"]), 10) as s, ctx.wrap_socket(s, server_hostname=c["host"]) as t:
            print("OK  %s:%d answers, %s, certificate valid until %s" % (c["host"], c["port"], t.version(), t.getpeercert()["notAfter"]))
    except ssl.SSLError as e:
        die("reached, but the certificate is wrong: %s (render and install again?)" % e)
    except OSError as e:
        die("%s:%d does not answer: %s (firewall of the provider? name not yet active?)" % (c["host"], c["port"], e))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("command", choices=("render", "install", "check"))
    for k, d in (("site", "site.toml"), ("secrets", "secrets"), ("out", "out")):
        p.add_argument("--" + k, default=os.path.join(HERE, d))
    a = p.parse_args()
    {"render": render, "install": install, "check": check}[a.command](a)


if __name__ == "__main__":
    main()
