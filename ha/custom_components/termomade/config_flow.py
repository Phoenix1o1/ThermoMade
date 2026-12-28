"""Setup: only the device name, as in server/site.toml. The VPS address is in the broker's bridge file."""
from __future__ import annotations

import re

import voluptuous as vol

from homeassistant.config_entries import ConfigFlow, ConfigFlowResult

from .const import CONF_DEVICE, DEFAULT_DEVICE, DOMAIN


class TermoMadeFlow(ConfigFlow, domain=DOMAIN):
    """One step."""

    VERSION = 1

    async def async_step_user(self, user_input: dict | None = None) -> ConfigFlowResult:
        """Ask for the device name."""
        errors = {}
        if user_input is not None:
            device = user_input[CONF_DEVICE].strip()
            if re.fullmatch(r"[a-z0-9]+(_[a-z0-9]+)*", device) and len(device) <= 16:
                await self.async_set_unique_id(device)
                self._abort_if_unique_id_configured()
                return self.async_create_entry(title="TermoMade" if device == DEFAULT_DEVICE else f"TermoMade {device}", data={CONF_DEVICE: device})
            errors[CONF_DEVICE] = "bad_device"
        return self.async_show_form(step_id="user", data_schema=vol.Schema({vol.Required(CONF_DEVICE, default=DEFAULT_DEVICE): str}), errors=errors)
