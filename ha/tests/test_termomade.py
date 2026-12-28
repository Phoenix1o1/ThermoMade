"""The integration inside a real (test) Home Assistant, with the messages tm-relay really sends."""
import json
import time
from datetime import timedelta

import pytest
from homeassistant.components.recorder import get_instance
from homeassistant.components.recorder.statistics import statistics_during_period
from homeassistant.exceptions import HomeAssistantError, ServiceValidationError
from homeassistant.util import dt as dt_util
from pytest_homeassistant_custom_component.common import MockConfigEntry, async_fire_mqtt_message

LIVE = {"v": 1, "ts": 1798412400, "fw": "0.11", "t": 19.62, "rh": 45.0, "sp": 20.0, "mode": 0, "valve": 1, "billed_s": 2040, "alarms": 2,
        "window": 0, "node_err": 0, "node_bat": None, "wifi": -71, "heap_min": 61000, "ret_at": 0}
P = "termomade/termomade/"


@pytest.fixture
async def entry(hass, mqtt_mock):
    e = MockConfigEntry(domain="termomade", data={"device": "termomade"}, unique_id="termomade", title="TermoMade")
    e.add_to_hass(hass)
    assert await hass.config_entries.async_setup(e.entry_id)
    await hass.async_block_till_done()
    return e


async def fire(hass, leaf, payload):
    async_fire_mqtt_message(hass, P + leaf, payload if isinstance(payload, str) else json.dumps(payload))
    await hass.async_block_till_done()


async def go_online(hass, **kw):
    await fire(hass, "bridge", "1")
    await fire(hass, "state/online", "1")
    await fire(hass, "state/live", {**LIVE, **kw})


def sent(mqtt_mock):
    return [(c.args[0], c.args[1]) for c in mqtt_mock.async_publish.call_args_list]


async def test_config_flow(hass, mqtt_mock):
    r = await hass.config_entries.flow.async_init("termomade", context={"source": "user"})
    r = await hass.config_entries.flow.async_configure(r["flow_id"], {"device": "Bad Name"})
    assert r["errors"] == {"device": "bad_device"}
    r = await hass.config_entries.flow.async_configure(r["flow_id"], {"device": "termomade"})
    assert r["type"] == "create_entry"
    await hass.async_block_till_done()
    r = await hass.config_entries.flow.async_init("termomade", context={"source": "user"})
    r = await hass.config_entries.flow.async_configure(r["flow_id"], {"device": "termomade"})
    assert r["reason"] == "already_configured"


async def test_states(hass, entry):
    assert hass.states.get("sensor.termomade_temperature").state == "unavailable"
    await go_online(hass)
    s = hass.states.get
    assert s("sensor.termomade_temperature").state == "19.62"
    c = s("climate.termomade")
    assert c.state == "auto" and c.attributes["temperature"] == 20.0 and c.attributes["hvac_action"] == "heating"
    assert s("binary_sensor.termomade_valve").state == "on"
    assert s("sensor.termomade_valve_open_today").state == "34.0"
    assert s("binary_sensor.termomade_problem").state == "on"
    assert s("binary_sensor.termomade_problem").attributes["alarms"] == ["base_sensor_lost"]
    await fire(hass, "state/live", {**LIVE, "mode": 3, "valve": 0, "alarms": 0, "sp": 7.0})
    c = s("climate.termomade")
    assert (c.state, c.attributes["preset_mode"], c.attributes["hvac_action"]) == ("heat", "away", "idle")
    assert s("binary_sensor.termomade_problem").state == "off"
    # offline: no old temperature pretending to be new, but the times and the return stay
    await fire(hass, "state/meta", {"last_seen": 1798412400, "history_until": 1798412340, "backlog_kb": 0, "request": None})
    await fire(hass, "state/online", "0")
    assert s("sensor.termomade_temperature").state == s("climate.termomade").state == "unavailable"
    assert s("binary_sensor.termomade_thermostat_online").state == "off"
    assert s("sensor.termomade_last_seen").state == "2026-12-27T23:00:00+00:00"
    assert s("datetime.termomade_planned_return").state == "unknown"


async def test_requests(hass, entry, mqtt_mock):
    await go_online(hass)
    mqtt_mock.async_publish.reset_mock()

    async def call(domain, service, entity, **data):
        await hass.services.async_call(domain, service, {"entity_id": entity, **data}, blocking=True)
    await call("climate", "set_temperature", "climate.termomade", temperature=20.5)
    await call("climate", "set_preset_mode", "climate.termomade", preset_mode="away")
    await call("climate", "set_hvac_mode", "climate.termomade", hvac_mode="auto")
    await call("climate", "turn_off", "climate.termomade")
    await call("button", "press", "button.termomade_arrival_heat_now")
    at = dt_util.utcnow().replace(microsecond=0) + timedelta(days=5)
    await call("datetime", "set_value", "datetime.termomade_planned_return", datetime=at.isoformat())
    await call("button", "press", "button.termomade_cancel_planned_return")
    assert sent(mqtt_mock) == [(P + "set/sp", "20.5"), (P + "set/mode", "3"), (P + "set/mode", "0"), (P + "set/mode", "4"), (P + "set/arrive", ""),
                               (P + "set/return", str(int(at.timestamp()))), (P + "set/return_cancel", "")]
    with pytest.raises(ServiceValidationError):
        await call("datetime", "set_value", "datetime.termomade_planned_return", datetime="2020-01-01T00:00:00+00:00")
    # the house is offline: the return can still be set and shows as soon as the VPS has it
    await fire(hass, "state/online", "0")
    await call("datetime", "set_value", "datetime.termomade_planned_return", datetime=at.isoformat())
    await fire(hass, "state/meta", {"last_seen": 1798412400, "request": {"kind": "return", "value": int(at.timestamp()), "result": "waiting", "at": 1}})
    assert dt_util.parse_datetime(hass.states.get("datetime.termomade_planned_return").state) == at
    assert hass.states.get("sensor.termomade_last_request").state == "waiting"
    # no VPS: say so instead of losing the request
    await fire(hass, "bridge", "0")
    with pytest.raises(HomeAssistantError):
        await entry.runtime_data.async_request("mode", 0)


async def test_history(hass, entry, mqtt_mock):
    assert (P + "history/ack", '{"resend": true}') in sent(mqtt_mock)     # new installation: everything please
    t0 = int(time.time()) // 3600 * 3600 - 20 * 86400
    rows = [[t0 + i * 3600, 19 + i / 10, 18.5, 20.5, 45.0, 44.0, 46.0, 20.0, i * 900] for i in range(48)]
    rows[5][1] = rows[5][2] = rows[5][3] = None                            # an hour without a temperature
    await fire(hass, "history/batch", {"v": 1, "id": 77, "rows": rows})
    await get_instance(hass).async_block_till_done()
    await hass.async_block_till_done()
    assert sent(mqtt_mock)[-1] == (P + "history/ack", '{"id": 77}')

    async def stats():
        await get_instance(hass).async_block_till_done()
        ids = {"termomade:termomade_" + k for k in ("temperature", "humidity", "setpoint", "valve_open")}
        return await get_instance(hass).async_add_executor_job(
            statistics_during_period, hass, dt_util.utc_from_timestamp(t0), None, ids, "hour", None, {"mean", "min", "max", "sum"})
    s = await stats()
    t = s["termomade:termomade_temperature"]
    assert len(t) == 47 and t[0]["mean"] == 19 and t[0]["start"] == t0 and t[0]["max"] == 20.5
    v = s["termomade:termomade_valve_open"]
    assert len(v) == 48 and v[-1]["sum"] == pytest.approx(47 * 0.25)
    # a corrected hour replaces the old one, also when the batch comes twice
    rows[0][1] = 15.0
    for _ in range(2):
        await fire(hass, "history/batch", {"v": 1, "id": 78, "rows": rows[:1]})
    s = await stats()
    assert s["termomade:termomade_temperature"][0]["mean"] == 15 and len(s["termomade:termomade_temperature"]) == 47


async def test_untrusted_messages(hass, entry, mqtt_mock):
    await go_online(hass)
    for leaf in ("state/live", "state/meta", "history/batch"):
        for bad in ("", "x", "[]", "5", "null", '{"rows": 5, "v": 1, "id": 1}', '{"request": 7, "last_seen": "x"}', '{"t": "hot", "mode": [], "alarms": null}'):
            await fire(hass, leaf, bad)
    now = int(time.time()) // 3600 * 3600
    await fire(hass, "history/batch", {"v": 1, "id": 5, "rows": [[now + 1, 1, 1, 1, 1, 1, 1, 1, 1], [now, "a", 1, 1, 1, 1, 1, 1, 1], [now], 3,
                                                               [9999999999 // 3600 * 3600, 1, 1, 1, 1, 1, 1, 1, 1]]})
    await go_online(hass)
    assert hass.states.get("sensor.termomade_temperature").state == "19.62"
    assert await entry.runtime_data.history.async_empty()


async def test_unload(hass, entry):
    assert await hass.config_entries.async_unload(entry.entry_id)
