"""Buttons. ARRIVO and the window need the thermostat online now; the return can be cancelled any time."""
from __future__ import annotations

from homeassistant.components.button import ButtonEntity

from .hub import Hub, TermoMadeEntity

BUTTONS = (("arrive", "arrive", True), ("window_closed", "window", True), ("cancel_return", "return_cancel", False))


async def async_setup_entry(hass, entry, add) -> None:
    """Add them."""
    add(TermoMadeButton(entry.runtime_data, *b) for b in BUTTONS)


class TermoMadeButton(TermoMadeEntity, ButtonEntity):
    """One request without a value."""

    def __init__(self, hub: Hub, key: str, kind: str, live: bool) -> None:
        super().__init__(hub, key)
        self._kind, self.live = kind, live

    @property
    def available(self) -> bool:
        """Needs at least the VPS."""
        return self.hub.link and super().available

    async def async_press(self) -> None:
        """Send it."""
        await self.hub.async_request(self._kind)
