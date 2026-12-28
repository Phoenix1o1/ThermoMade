"""Constants. Values and names of requests match server/tm_relay/relay.py."""
DOMAIN = "termomade"
CONF_DEVICE = "device"
DEFAULT_DEVICE = "termomade"

MODE_AUTO, MODE_COMFORT, MODE_NIGHT, MODE_AWAY, MODE_OFF = range(5)
# bits of "alarms" (firmware tm_types.h); bit 1 (thermostat's own sensor) and 3 (time) are reported as attributes only
ALARMS = {0: "room_sensor_lost", 1: "base_sensor_lost", 2: "no_sensor", 3: "sensors_disagree", 4: "clock_unknown",
          5: "valve_open_long", 6: "daily_limit"}
RESULTS = ["none", "waiting", "applied", "expired", "local_change", "too_soon", "bad_value", "old", "future", "bad_format"]
