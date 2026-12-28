"""What the topics say, and the requests. All data comes from outside this home: checked before use."""
from __future__ import annotations

import json
import logging
import math

from homeassistant.components import mqtt
from homeassistant.config_entries import ConfigEntry, ConfigEntryNotReady
from homeassistant.core import CALLBACK_TYPE, HomeAssistant, callback
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.device_registry import DeviceInfo
from homeassistant.helpers.entity import Entity

from .const import CONF_DEVICE, DOMAIN
from .history import HistoryImporter

_LOGGER = logging.getLogger(__name__)


class Hub:
    """One thermostat."""

    def __init__(self, hass: HomeAssistant, entry: ConfigEntry) -> None:
        self.hass, self.entry = hass, entry
        self.device: str = entry.data[CONF_DEVICE]
        self.base = f"termomade/{self.device}/"
        self.live: dict = {}
        self.meta: dict = {}
        self.online = False         # thermostat <-> VPS
        self.link = False           # this home <-> VPS
        self._listeners: list[CALLBACK_TYPE] = []
        self.history = HistoryImporter(hass, self.device, self._confirm)

    async def async_start(self) -> None:
        """Wait for MQTT and subscribe."""
        if not await mqtt.async_wait_for_mqtt_client(self.hass):
            raise ConfigEntryNotReady("MQTT is not available")
        for leaf, handler in (("bridge", self._on_link), ("state/online", self._on_online), ("state/live", self._on_live),
                              ("state/meta", self._on_meta), ("history/batch", self._on_batch)):
            self.entry.async_on_unload(await mqtt.async_subscribe(self.hass, self.base + leaf, handler, qos=1))
        if await self.history.async_empty():      # new here (or database lost): ask for everything
            await self._confirm({"resend": True})

    @callback
    def listen(self, update: CALLBACK_TYPE) -> CALLBACK_TYPE:
        """Call update after every message."""
        self._listeners.append(update)
        return lambda: self._listeners.remove(update)

    @callback
    def _changed(self) -> None:
        for update in list(self._listeners):
            update()

    @staticmethod
    def _json(msg) -> dict | None:
        try:
            d = json.loads(msg.payload)
        except ValueError:
            d = None
        if not isinstance(d, dict):
            _LOGGER.debug("Ignored message on %s", msg.topic)
            return None
        return d

    @callback
    def _on_link(self, msg) -> None:
        self.link = msg.payload == "1"
        self._changed()

    @callback
    def _on_online(self, msg) -> None:
        self.online = msg.payload == "1"
        self._changed()

    @callback
    def _on_live(self, msg) -> None:
        if (d := self._json(msg)) is not None:
            self.live = d
            self._changed()

    @callback
    def _on_meta(self, msg) -> None:
        if (d := self._json(msg)) is not None:
            self.meta = d
            self._changed()

    async def _on_batch(self, msg) -> None:
        if (d := self._json(msg)) is not None:
            await self.history.async_import(d)

    async def _confirm(self, payload: dict) -> None:
        await mqtt.async_publish(self.hass, self.base + "history/ack", json.dumps(payload), qos=1)

    # ---- values
    def number(self, key: str) -> float | None:
        """A finite number from the live state, else None."""
        v = self.live.get(key)
        return v if isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v) else None

    def time(self, source: dict, key: str) -> int | None:
        """A plausible unix time, else None."""
        v = source.get(key)
        return int(v) if isinstance(v, (int, float)) and 1.7e9 < v < 4.1e9 else None

    # ---- requests
    async def async_request(self, kind: str, value: float | None = None) -> None:
        """Send a request. Its result comes back in the state (sensor "Last request")."""
        if not self.link:
            raise HomeAssistantError(translation_domain=DOMAIN, translation_key="no_link")
        await mqtt.async_publish(self.hass, f"{self.base}set/{kind}", "" if value is None else f"{value:.10g}", qos=0)


class TermoMadeEntity(Entity):
    """Common parts. live = True: unavailable while the thermostat is offline, instead of an old value."""

    _attr_has_entity_name = True
    _attr_should_poll = False
    live = True

    def __init__(self, hub: Hub, key: str) -> None:
        self.hub = hub
        self._attr_translation_key = key
        self._attr_unique_id = f"{hub.device}_{key}"
        self._attr_device_info = DeviceInfo(identifiers={(DOMAIN, hub.device)}, name="TermoMade", manufacturer="DIY",
                                            model="TermoMade", sw_version=str(hub.live.get("fw", "")) or None)

    async def async_added_to_hass(self) -> None:
        """Follow the hub."""
        self.async_on_remove(self.hub.listen(self.async_write_ha_state))

    @property
    def available(self) -> bool:
        """Live values need both connections."""
        return not self.live or (self.hub.link and self.hub.online and bool(self.hub.live))
