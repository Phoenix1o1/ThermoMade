"""The thermostat itself."""
from __future__ import annotations

from typing import Any

from homeassistant.components.climate import (PRESET_AWAY, PRESET_COMFORT, PRESET_NONE, PRESET_SLEEP, ClimateEntity, ClimateEntityFeature,
                                              HVACAction, HVACMode)
from homeassistant.const import ATTR_TEMPERATURE, UnitOfTemperature

from .const import MODE_AUTO, MODE_AWAY, MODE_COMFORT, MODE_NIGHT, MODE_OFF
from .hub import TermoMadeEntity

PRESETS = {MODE_COMFORT: PRESET_COMFORT, MODE_NIGHT: PRESET_SLEEP, MODE_AWAY: PRESET_AWAY}


async def async_setup_entry(hass, entry, add) -> None:
    """Add it."""
    add([Thermostat(entry.runtime_data, "thermostat")])


class Thermostat(TermoMadeEntity, ClimateEntity):
    """AUTO = schedule; HEAT with a preset = GIORNO / NOTTE / VIA."""

    _attr_name = None
    _attr_temperature_unit = UnitOfTemperature.CELSIUS
    _attr_hvac_modes = [HVACMode.AUTO, HVACMode.HEAT, HVACMode.OFF]
    _attr_preset_modes = [PRESET_NONE, PRESET_COMFORT, PRESET_SLEEP, PRESET_AWAY]
    _attr_supported_features = (ClimateEntityFeature.TARGET_TEMPERATURE | ClimateEntityFeature.PRESET_MODE
                                | ClimateEntityFeature.TURN_ON | ClimateEntityFeature.TURN_OFF)
    _attr_min_temp, _attr_max_temp, _attr_target_temperature_step = 5, 25, 0.5

    @property
    def _mode(self) -> int | None:
        m = self.hub.number("mode")
        return int(m) if m is not None else None

    @property
    def hvac_mode(self) -> HVACMode | None:
        """Mode."""
        m = self._mode
        return None if m is None else HVACMode.AUTO if m == MODE_AUTO else HVACMode.OFF if m == MODE_OFF else HVACMode.HEAT

    @property
    def preset_mode(self) -> str | None:
        """Preset."""
        return PRESETS.get(self._mode, PRESET_NONE)

    @property
    def hvac_action(self) -> HVACAction | None:
        """Heating = the valve is open."""
        if self.hub.number("valve"):
            return HVACAction.HEATING
        return HVACAction.OFF if self._mode == MODE_OFF else HVACAction.IDLE

    @property
    def current_temperature(self) -> float | None:
        """Room."""
        return self.hub.number("t")

    @property
    def current_humidity(self) -> float | None:
        """Room."""
        return self.hub.number("rh")

    @property
    def target_temperature(self) -> float | None:
        """Setpoint."""
        return self.hub.number("sp")

    async def async_set_temperature(self, **kwargs: Any) -> None:
        """In AUTO until the next change of the schedule, else for that mode."""
        if (t := kwargs.get(ATTR_TEMPERATURE)) is not None:
            await self.hub.async_request("sp", t)

    async def async_set_hvac_mode(self, hvac_mode: HVACMode) -> None:
        """HEAT = GIORNO."""
        await self.hub.async_request("mode", {HVACMode.AUTO: MODE_AUTO, HVACMode.HEAT: MODE_COMFORT, HVACMode.OFF: MODE_OFF}[hvac_mode])

    async def async_set_preset_mode(self, preset_mode: str) -> None:
        """No preset = AUTO."""
        await self.hub.async_request("mode", next((m for m, p in PRESETS.items() if p == preset_mode), MODE_AUTO))

    async def async_turn_on(self) -> None:
        """AUTO."""
        await self.hub.async_request("mode", MODE_AUTO)

    async def async_turn_off(self) -> None:
        """OFF (antifreeze stays)."""
        await self.hub.async_request("mode", MODE_OFF)
