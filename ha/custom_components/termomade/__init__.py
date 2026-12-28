"""TermoMade thermostat, through the private VPS and this home's MQTT broker (docs/17)."""
from __future__ import annotations

from homeassistant.config_entries import ConfigEntry
from homeassistant.const import Platform
from homeassistant.core import HomeAssistant

from .hub import Hub

PLATFORMS = [Platform.BINARY_SENSOR, Platform.BUTTON, Platform.CLIMATE, Platform.DATETIME, Platform.SENSOR]
type TermoMadeEntry = ConfigEntry[Hub]


async def async_setup_entry(hass: HomeAssistant, entry: TermoMadeEntry) -> bool:
    """Subscribe first: the retained topics fill the entities as they are created."""
    hub = Hub(hass, entry)
    await hub.async_start()
    entry.runtime_data = hub
    await hass.config_entries.async_forward_entry_setups(entry, PLATFORMS)
    return True


async def async_unload_entry(hass: HomeAssistant, entry: TermoMadeEntry) -> bool:
    """Subscriptions end with entry.async_on_unload."""
    return await hass.config_entries.async_unload_platforms(entry, PLATFORMS)
