"""Hours measured while the house was offline, as long-term statistics with their real time.

Entities cannot get old values; statistics can. They appear as termomade:<device>_temperature and so on."""
from __future__ import annotations

import asyncio
from collections.abc import Awaitable, Callable
from datetime import timedelta
import logging
import math

from homeassistant.components.recorder import get_instance
from homeassistant.components.recorder.models import StatisticData, StatisticMeanType, StatisticMetaData
from homeassistant.components.recorder.statistics import async_add_external_statistics, get_last_statistics, statistics_during_period
from homeassistant.const import PERCENTAGE, UnitOfTemperature, UnitOfTime
from homeassistant.core import HomeAssistant
from homeassistant.util import dt as dt_util
from homeassistant.util.unit_conversion import DurationConverter, TemperatureConverter, UnitlessRatioConverter

from .const import DOMAIN

_LOGGER = logging.getLogger(__name__)
# column of the first value in a row: start, t, t_min, t_max, rh, rh_min, rh_max, sp, total_s
SERIES = {
    "temperature": ("TermoMade temperature", UnitOfTemperature.CELSIUS, TemperatureConverter.UNIT_CLASS, (1, 2, 3)),
    "humidity": ("TermoMade humidity", PERCENTAGE, UnitlessRatioConverter.UNIT_CLASS, (4, 5, 6)),
    "setpoint": ("TermoMade setpoint", UnitOfTemperature.CELSIUS, TemperatureConverter.UNIT_CLASS, (7, 7, 7)),
}
VALVE = "valve_open"


def _good(row) -> bool:
    return (isinstance(row, list) and len(row) == 9 and isinstance(row[0], int) and row[0] % 3600 == 0
            and 1_700_000_000 < row[0] < dt_util.utcnow().timestamp() + 86400
            and all(v is None or (isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v) and abs(v) < 1e9) for v in row[1:])
            and row[8] is not None)


class HistoryImporter:
    """Writes the batches of the VPS and confirms them once they are in the database."""

    def __init__(self, hass: HomeAssistant, device: str, confirm: Callable[[dict], Awaitable[None]]) -> None:
        self.hass, self.device, self._confirm = hass, device, confirm

    def statistic_id(self, key: str) -> str:
        return f"{DOMAIN}:{self.device}_{key}"

    async def async_empty(self) -> bool:
        """True if nothing was ever imported."""
        sid = self.statistic_id(VALVE)
        return not await get_instance(self.hass).async_add_executor_job(get_last_statistics, self.hass, 1, sid, True, {"sum"})

    async def async_import(self, batch: dict) -> None:
        """Writing an hour twice replaces it, so a repeated batch is harmless."""
        rows = batch.get("rows")
        if batch.get("v") != 1 or not isinstance(rows, list) or not isinstance(batch.get("id"), int):
            return
        good = [r for r in rows if _good(r)]
        if len(good) != len(rows):
            _LOGGER.warning("%d damaged history rows skipped", len(rows) - len(good))
        for key, (name, unit, unit_class, (mean, low, high)) in SERIES.items():
            data = [StatisticData(start=dt_util.utc_from_timestamp(r[0]), mean=r[mean], min=r[low], max=r[high])
                    for r in good if r[mean] is not None and r[low] is not None and r[high] is not None]
            if data:
                async_add_external_statistics(self.hass, self._meta(key, name, unit, unit_class, False), data)
        data = [StatisticData(start=dt_util.utc_from_timestamp(r[0]), state=r[8] / 3600, sum=r[8] / 3600) for r in good]
        if data:
            async_add_external_statistics(
                self.hass, self._meta(VALVE, "TermoMade valve open", UnitOfTime.HOURS, DurationConverter.UNIT_CLASS, True), data)
        if good and not await self._stored(good[-1]):
            _LOGGER.warning("History not stored yet: the VPS will send it again")
            return
        await self._confirm({"id": batch["id"]})

    async def _stored(self, row: list) -> bool:
        """The recorder works in the background: read the last hour back before confirming."""
        sid = self.statistic_id(VALVE)
        start = dt_util.utc_from_timestamp(row[0])
        for _ in range(20):
            await get_instance(self.hass).async_block_till_done()
            found = await get_instance(self.hass).async_add_executor_job(
                statistics_during_period, self.hass, start, start + timedelta(hours=1), {sid}, "hour", None, {"sum"})
            if any(s["start"] == row[0] and math.isclose(s.get("sum") or 0, row[8] / 3600, abs_tol=1e-6) for s in found.get(sid, [])):
                return True
            await asyncio.sleep(0.5)
        return False

    def _meta(self, key: str, name: str, unit: str, unit_class: str | None, has_sum: bool) -> StatisticMetaData:
        return StatisticMetaData(mean_type=StatisticMeanType.NONE if has_sum else StatisticMeanType.ARITHMETIC, has_sum=has_sum, name=name,
                                 source=DOMAIN, statistic_id=self.statistic_id(key), unit_class=unit_class, unit_of_measurement=unit)
