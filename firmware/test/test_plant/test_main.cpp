// Unit tests for tmc::Plant (simulated apartment) and Controller::restoreLearned.
#include <cstdio>
#include <unity.h>
#include "tm_controller.h"
#include "tm_plant.h"

using namespace tmc;

void setUp() {}
void tearDown() {}

// Reference from tools/sim/thermal_sim.py simulate(): valve commanded open for the first hour,
// then closed; T_out -2 C constant; air 18 C at the start, walls in steady state; dt 5 s.
// Python records each minute m after the step that starts at m*60 s, i.e. after m*12 + 1 steps.
struct Ref {
    int minute;
    double air_c, return_c;
    int open;
};
static const Ref kRef[] = {
    {1, 17.909220, 17.999688, 1},  {2, 17.876809, 18.164872, 1},  {5, 18.061666, 44.463094, 1},
    {10, 18.623992, 63.406368, 1}, {30, 19.634286, 63.852704, 1}, {60, 20.035437, 63.964565, 1},
    {61, 20.042144, 62.774135, 0}, {70, 19.706727, 48.696867, 0}, {90, 18.556737, 33.045980, 0},
    {119, 17.689886, 24.299237, 0},
};

static void test_plant_matches_python_model() {
    Plant pl;
    pl.reset(18.0, -2.0);
    int steps = 0;
    for (const Ref& r : kRef) {
        const int target = r.minute * 12 + 1;
        while (steps < target) {
            const double t = steps * 5.0;
            pl.step(5.0, t < 3600.0, -2.0);
            ++steps;
        }
        char msg[32];
        snprintf(msg, sizeof msg, "minute %d", r.minute);
        TEST_ASSERT_DOUBLE_WITHIN_MESSAGE(1e-4, r.air_c, pl.airC(), msg);
        TEST_ASSERT_DOUBLE_WITHIN_MESSAGE(1e-4, r.return_c, pl.returnC(), msg);
        TEST_ASSERT_EQUAL_MESSAGE(r.open, pl.valveOpen() ? 1 : 0, msg);
    }
}

static void test_plant_valve_delay_and_billing() {
    Plant pl;
    pl.reset(20.0, 0.0);
    pl.step(25.0, true, 0.0);
    TEST_ASSERT_FALSE(pl.valveOpen());              // still in its 30 s stroke
    pl.step(10.0, true, 0.0);
    TEST_ASSERT_TRUE(pl.valveOpen());
    pl.step(180.0, true, 0.0);
    TEST_ASSERT_DOUBLE_WITHIN(5.0, 185.0, pl.openS());   // open from ~30 s to 215 s
    pl.step(1.0, false, 0.0);
    TEST_ASSERT_TRUE(pl.valveOpen());               // closing takes the stroke too
    pl.step(60.0, false, 0.0);
    TEST_ASSERT_FALSE(pl.valveOpen());
}

static void test_plant_cools_toward_outdoor_and_sensor_lags() {
    Plant pl;
    pl.reset(20.0, 0.0);
    pl.step(3600.0, false, 0.0);
    TEST_ASSERT_TRUE(pl.airC() < 20.0);
    TEST_ASSERT_TRUE(pl.airC() > 0.0);
    TEST_ASSERT_TRUE(pl.sensorC() > pl.airC());     // falling air, lagging sensor
    TEST_ASSERT_DOUBLE_WITHIN(0.3, pl.airC(), pl.sensorC());
    TEST_ASSERT_EQUAL_FLOAT(0.0, pl.openS());
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 3600.0, pl.elapsedS());
}

static void test_restore_learned_after_a_simulation() {
    Controller c;
    PersistentState ps;
    ps.i_comfort = 0.22;
    ps.i_away = 0.05;
    ps.base_offset = 1.5;
    ps.offset_learned_s = 7200.0;
    c.begin(0, ControlParams{}, WeekSchedule::makeDefault(), ps, Mode::Comfort);
    const PersistentState before = c.persistent();
    c.resetLearning(true, true);                    // what a simulation could have done
    TEST_ASSERT_FALSE(c.persistent().base_offset == before.base_offset);
    c.restoreLearned(before);
    const PersistentState after = c.persistent();
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, before.i_comfort, after.i_comfort);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, before.i_away, after.i_away);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, before.base_offset, after.base_offset);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, before.offset_learned_s, after.offset_learned_s);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_plant_matches_python_model);
    RUN_TEST(test_plant_valve_delay_and_billing);
    RUN_TEST(test_plant_cools_toward_outdoor_and_sensor_lags);
    RUN_TEST(test_restore_learned_after_a_simulation);
    return UNITY_END();
}
