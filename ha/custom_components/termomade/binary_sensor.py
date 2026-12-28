"""On/off states."""
from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass

from homeassistant.components.binary_sensor import BinarySensorDeviceClass, BinarySensorEntity, BinarySensorEntityDescription
from homeassistant.const import EntityCategory

from .const import ALARMS
from .hub import Hub, TermoMadeEntity


@dataclass(frozen=True, kw_only=True)
class Desc(BinarySensorEntityDescription):
    """value: from the hub."""

    value: Callable[[Hub], bool]
    live: bool = True


def _alarms(h: Hub) -> list[str]:
    a = int(h.number("alarms") or 0)
    return [name for bit, name in ALARMS.items() if a >> bit & 1]


SENSORS = (
    Desc(key="online", device_class=BinarySensorDeviceClass.CONNECTIVITY, live=False, value=lambda h: h.link and h.online),
    Desc(key="server", device_class=BinarySensorDeviceClass.CONNECTIVITY, live=False, entity_category=EntityCategory.DIAGNOSTIC, value=lambda h: h.link),
    Desc(key="valve", device_class=BinarySensorDeviceClass.OPENING, value=lambda h: bool(h.number("valve"))),
    Desc(key="window", device_class=BinarySensorDeviceClass.WINDOW, value=lambda h: bool(h.number("window"))),
    Desc(key="problem", device_class=BinarySensorDeviceClass.PROBLEM, value=lambda h: bool(_alarms(h)) or bool(h.number("node_err"))),
)


async def async_setup_entry(hass, entry, add) -> None:
    """Add them."""
    add(TermoMadeBinary(entry.runtime_data, d) for d in SENSORS)


class TermoMadeBinary(TermoMadeEntity, BinarySensorEntity):
    """One state."""

    entity_description: Desc

    def __init__(self, hub: Hub, desc: Desc) -> None:
        super().__init__(hub, desc.key)
        self.entity_description = desc
        self.live = desc.live

    @property
    def is_on(self) -> bool:
        """State."""
        return self.entity_description.value(self.hub)

    @property
    def extra_state_attributes(self):
        """Which alarms."""
        return {"alarms": _alarms(self.hub)} if self.entity_description.key == "problem" else None
