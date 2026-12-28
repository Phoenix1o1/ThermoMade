"""Planned return: the house stays on VIA and is warm at that time."""
from __future__ import annotations

from datetime import datetime

from homeassistant.components.datetime import DateTimeEntity
from homeassistant.exceptions import ServiceValidationError
from homeassistant.util import dt as dt_util

from .const import DOMAIN
from .hub import TermoMadeEntity


async def async_setup_entry(hass, entry, add) -> None:
    """Add it."""
    add([PlannedReturn(entry.runtime_data, "return")])


class PlannedReturn(TermoMadeEntity, DateTimeEntity):
    """Works while the house is offline: the VPS keeps the request until the house is reached or the date has passed."""

    live = False

    @property
    def available(self) -> bool:
        """Needs only the VPS."""
        return self.hub.link

    @property
    def native_value(self) -> datetime | None:
        """A waiting request, else what the thermostat has."""
        r = self.hub.meta.get("request")
        t = None
        if isinstance(r, dict) and r.get("kind") == "return" and r.get("result") == "waiting":
            t = self.hub.time(r, "value")
        t = t or self.hub.time(self.hub.live, "ret_at")
        return dt_util.utc_from_timestamp(t) if t else None

    async def async_set_value(self, value: datetime) -> None:
        """Send it."""
        if value <= dt_util.utcnow():
            raise ServiceValidationError(translation_domain=DOMAIN, translation_key="past_date")
        await self.hub.async_request("return", int(value.timestamp()))
