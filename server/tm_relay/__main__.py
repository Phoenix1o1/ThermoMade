"""python3 -m tm_relay /etc/tm-relay/relay.toml"""
import logging
import signal
import sys
import time
import tomllib

import paho.mqtt.client as mqtt

from . import __version__
from .relay import Relay
from .store import Store


def make_client(cid):
    if hasattr(mqtt, "CallbackAPIVersion"):                    # paho 2 (Debian 13) and paho 1 (Debian 12)
        return mqtt.Client(mqtt.CallbackAPIVersion.VERSION1, client_id=cid)
    return mqtt.Client(client_id=cid)


def main():
    with open(sys.argv[1], "rb") as f:
        c = tomllib.load(f)
    logging.basicConfig(level=c.get("log", "INFO"), format="%(levelname)s %(name)s: %(message)s")
    store = Store(c["data"], c.get("timezone", "Europe/Rome"))
    client = make_client("tm-relay")
    client.username_pw_set(c["user"], c["password"])
    relay = Relay(store, lambda t, p, q, r: client.publish(t, p, q, r), time.time, c.get("device", "termomade"), c.get("first_days", 60))

    def on_connect(cl, *_):
        rc = _[2]
        if rc != 0:
            logging.error("broker refused the login (%s)", rc)
            return
        cl.subscribe(relay.topics())
        relay.started()
    client.on_connect = on_connect
    client.on_message = lambda cl, u, m: relay.message(m.topic, m.payload, m.retain)

    stop = []
    signal.signal(signal.SIGTERM, lambda *_: stop.append(1))
    logging.info("tm-relay %s, device %s, data %s", __version__, c.get("device"), c["data"])
    connected = False
    last = 0.0
    while not stop:                                            # one thread: nothing to lock
        try:
            if not connected:
                client.connect(c.get("host", "127.0.0.1"), c.get("port", 1883), 30)
                connected = True
            if client.loop(0.2) != 0:
                connected = False
                logging.warning("broker connection lost")
                time.sleep(2)
        except OSError as e:
            connected = False
            logging.warning("broker not reachable: %s", e)
            time.sleep(2)
        if time.time() - last >= 1:
            last = time.time()
            relay.tick()
    client.disconnect()


if __name__ == "__main__":
    main()
