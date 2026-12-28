import os

import custom_components
import pytest

# the test Home Assistant brings its own custom_components package: look in ours too
custom_components.__path__.insert(0, os.path.join(os.path.dirname(__file__), "..", "custom_components"))


@pytest.fixture(autouse=True)
def custom(recorder_mock, enable_custom_integrations):
    """The recorder first: it must exist before the test Home Assistant does."""


@pytest.fixture
def expected_lingering_timers():
    """The MQTT integration keeps a timer in tests that end before it unloads."""
    return True
