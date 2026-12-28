"""Sensors."""
from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
from datetime import datetime

from homeassistant.components.sensor import SensorDeviceClass, SensorEntity, SensorEntityDescription, SensorStateClass
from homeassistant.const import PERCENTAGE, SIGNAL_STRENGTH_DECIBELS_MILLIWATT, EntityCategory, UnitOfInformation, UnitOfTemperature, UnitOfTime
from homeassistant.util import dt as dt_util

from .const import RESULTS
from .hub import Hub, TermoMadeEntity

DIAG = EntityCategory.DIAGNOSTIC


@dataclass(frozen=True, kw_only=True)
class Desc(SensorEntityDescription):
    """value: from the hub. live: see TermoMadeEntity."""

    value: Callable[[Hub], float | str | datetime | None]
    live: bool = True


def _time(source: str, key: str) -> Callable[[Hub], datetime | None]:
    return lambda h: dt_util.utc_from_timestamp(t) if (t := h.time(getattr(h, source), key)) else None


def _result(h: Hub) -> str:
    r = h.meta.get("request")
    return r["result"] if isinstance(r, dict) and r.get("result") in RESULTS else "none"


def _backlog(h: Hub) -> float | None:
    v = h.meta.get("backlog_kb")
    return v if isinstance(v, (int, float)) else None


SENSORS = (
    Desc(key="temperature", device_class=SensorDeviceClass.TEMPERATURE, state_class=SensorStateClass.MEASUREMENT,
         native_unit_of_measurement=UnitOfTemperature.CELSIUS, suggested_display_precision=1, value=lambda h: h.number("t")),
    Desc(key="humidity", device_class=SensorDeviceClass.HUMIDITY, state_class=SensorStateClass.MEASUREMENT,
         native_unit_of_measurement=PERCENTAGE, suggested_display_precision=0, value=lambda h: h.number("rh")),
    Desc(key="valve_today", device_class=SensorDeviceClass.DURATION, native_unit_of_measurement=UnitOfTime.MINUTES, suggested_display_precision=0,
         state_class=SensorStateClass.TOTAL_INCREASING, value=lambda h: round(v / 60, 1) if (v := h.number("billed_s")) is not None else None),
    Desc(key="node_battery", device_class=SensorDeviceClass.BATTERY, native_unit_of_measurement=PERCENTAGE, entity_category=DIAG,
         value=lambda h: h.number("node_bat")),
    Desc(key="wifi", device_class=SensorDeviceClass.SIGNAL_STRENGTH, native_unit_of_measurement=SIGNAL_STRENGTH_DECIBELS_MILLIWATT,
         entity_category=DIAG, value=lambda h: h.number("wifi")),
    Desc(key="memory_low", device_class=SensorDeviceClass.DATA_SIZE, native_unit_of_measurement=UnitOfInformation.BYTES, entity_category=DIAG,
         entity_registry_enabled_default=False, value=lambda h: h.number("heap_min")),
    Desc(key="last_seen", device_class=SensorDeviceClass.TIMESTAMP, live=False, value=_time("meta", "last_seen")),
    Desc(key="history_until", device_class=SensorDeviceClass.TIMESTAMP, live=False, entity_category=DIAG, value=_time("meta", "history_until")),
    Desc(key="history_missing", device_class=SensorDeviceClass.DATA_SIZE, native_unit_of_measurement=UnitOfInformation.KILOBYTES, live=False,
         entity_category=DIAG, value=_backlog),
    Desc(key="last_request", device_class=SensorDeviceClass.ENUM, options=RESULTS, live=False, value=_result),
)


async def async_setup_entry(hass, entry, add) -> None:
    """Add them."""
    add(TermoMadeSensor(entry.runtime_data, d) for d in SENSORS)


class TermoMadeSensor(TermoMadeEntity, SensorEntity):
    """One value."""

    entity_description: Desc

    def __init__(self, hub: Hub, desc: Desc) -> None:
        super().__init__(hub, desc.key)
        self.entity_description = desc
        self.live = desc.live

    @property
    def native_value(self):
        """Value."""
        return self.entity_description.value(self.hub)

    @property
    def extra_state_attributes(self):
        """What the last request was."""
        r = self.hub.meta.get("request")
        if self.entity_description.key != "last_request" or not isinstance(r, dict):
            return None
        return {"kind": r.get("kind"), "value": r.get("value"), "at": r.get("at")}
