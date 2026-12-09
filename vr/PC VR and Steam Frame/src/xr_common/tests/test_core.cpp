// Unit tests for the platform-independent core. Build & run on any PC:
//   cd src/xr_common/tests && g++ -std=c++17 -I.. test_core.cpp ../{input_mode_manager,touch_mapper,perf_presets}.cpp -o test_core && ./test_core
#include <cassert>
#include <cmath>
#include <cstdio>
#include "input_mode_manager.h"
#include "perf_presets.h"
#include "touch_mapper.h"

using namespace lq;

static int g_checks = 0;
#define CHECK(x) do { ++g_checks; if (!(x)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

static int TestModes() {
    InputModeManager m;
    ModeInputs in;
    // Start with a gamepad plugged in -> Flat.
    in.now_s = 0; in.gamepad_connected = true; in.touch_tracked = true;
    auto r = m.Update(in);
    CHECK(r.mode == PlayMode::Flat && r.changed && r.reason == ModeReason::Startup);

    // Pick up Touch too soon (dwell) -> stays Flat.
    in.now_s = 0.3; in.touch_activity = true;
    CHECK(m.Update(in).mode == PlayMode::Flat);

    // After dwell -> VR.
    in.now_s = 1.0;
    r = m.Update(in);
    CHECK(r.mode == PlayMode::VR && r.reason == ModeReason::TouchPickedUp);

    // Press gamepad -> Flat.
    in.now_s = 2.0; in.touch_activity = false; in.gamepad_activity = true;
    r = m.Update(in);
    CHECK(r.mode == PlayMode::Flat && r.reason == ModeReason::GamepadUsed);

    // Unplug gamepad -> VR immediately (no dwell).
    in.now_s = 2.1; in.gamepad_activity = false; in.gamepad_connected = false;
    r = m.Update(in);
    CHECK(r.mode == PlayMode::VR && r.reason == ModeReason::GamepadDisconnected);

    // Nothing usable -> pause.
    in.now_s = 5; in.touch_tracked = false;
    CHECK(m.Update(in).pause_requested);

    // A lock made before the first update survives the startup default.
    InputModeManager m3;
    m3.Lock(PlayMode::VR);
    ModeInputs in3; in3.gamepad_connected = true; in3.touch_tracked = true;
    CHECK(m3.Update(in3).mode == PlayMode::VR);
    in3.now_s = 5; in3.gamepad_activity = true;
    CHECK(m3.Update(in3).mode == PlayMode::VR);
    InputModeManager m3b;
    m3b.Lock(PlayMode::Flat);
    ModeInputs in3b; in3b.touch_tracked = true;  // no gamepad
    CHECK(m3b.Update(in3b).mode == PlayMode::Flat);

    // No gamepad at startup -> VR.
    InputModeManager m2;
    ModeInputs in2; in2.touch_tracked = true;
    CHECK(m2.Update(in2).mode == PlayMode::VR);
    return 0;
}

static int TestMapper() {
    TouchMapper tm;
    TouchState t;
    t.right.tracked = true;
    t.right.primary = true;     // A
    t.left.secondary = true;    // Y
    t.right.trigger = 0.9f;     // ZR
    t.left.grip = 0.6f;         // L
    t.left.stick_x = 1.0f;
    auto o = tm.Map(t, 0.0);
    CHECK(o.pad.Has(BTN_A) && o.pad.Has(BTN_Y) && o.pad.Has(BTN_ZR) && o.pad.Has(BTN_L));
    CHECK(!o.pad.Has(BTN_B) && !o.pad.Has(BTN_ZL));
    CHECK(std::fabs(o.pad.left.x - 1.0f) < 1e-4f);

    // Trigger hysteresis: 0.5 stays pressed, 0.4 releases.
    t.right.trigger = 0.5f;
    CHECK(tm.Map(t, 0.01).pad.Has(BTN_ZR));
    t.right.trigger = 0.4f;
    CHECK(!tm.Map(t, 0.02).pad.Has(BTN_ZR));

    // Deadzone.
    Stick s = TouchMapper::ApplyDeadzone(0.05f, 0.05f, 0.12f);
    CHECK(s.x == 0 && s.y == 0);

    // Menu tap -> + pulse.
    TouchMapper tm2;
    TouchState u;
    u.left.menu = true;  tm2.Map(u, 1.0);
    u.left.menu = false; auto tap = tm2.Map(u, 1.1);
    CHECK(tap.pad.Has(BTN_PLUS));
    CHECK(!tm2.Map(u, 1.3).pad.Has(BTN_PLUS));

    // Menu hold + stick up -> D-pad up, stick itself neutral, no + on release.
    u.left.menu = true;  tm2.Map(u, 2.0);
    u.left.stick_y = 1.0f;
    auto sh = tm2.Map(u, 2.5);
    CHECK(sh.pad.Has(BTN_DUP) && sh.pad.left.y == 0.0f);
    // Menu + A -> Home, Menu + Y -> recenter (edge).
    u.right.primary = true; u.left.secondary = true;
    sh = tm2.Map(u, 2.6);
    CHECK(sh.pad.Has(BTN_HOME) && sh.recenter_requested && !sh.pad.Has(BTN_A));
    CHECK(!tm2.Map(u, 2.7).recenter_requested);
    // Menu + R3 -> exit (edge), and R3 is not sent to the game.
    u.right.primary = false; u.left.secondary = false; u.right.stick_click = true;
    auto ex = tm2.Map(u, 2.75);
    CHECK(ex.exit_requested && !ex.pad.Has(BTN_RSTICK));
    CHECK(!tm2.Map(u, 2.76).exit_requested);
    u = {};
    CHECK(!tm2.Map(u, 2.8).pad.Has(BTN_PLUS));

    // Motion: at rest, controller level -> accel ~ +1g on Switch Z, zero gyro.
    TouchMapper tm3;
    TouchState r;
    r.right.tracked = true;
    auto mo = tm3.Map(r, 0);
    CHECK(mo.pad.motion.valid && std::fabs(mo.pad.motion.accel[2] - 1.0f) < 1e-4f);
    return 0;
}

static int TestPerf() {
    CHECK(DefaultPresetForModel("Quest 2") == PresetId::Potato);
    CHECK(DefaultPresetForModel("Quest 3S") == PresetId::Low);
    CHECK(DefaultPresetForModel("Quest 3") == PresetId::Balanced);
    auto s = ToEmulatorSettings(GetPreset(PresetId::Potato));
    CHECK(s["resolution_setup"] == "1" && s["scaling_filter"] == "6");

    PerfGovernor g(PresetId::Balanced, PresetId::Balanced, 30.0);
    double t = 0;
    bool changed = false;
    for (int i = 0; i < 400 && !changed; ++i, t += 0.0333) changed = g.Update(t, 45.0);  // too slow
    CHECK(changed && g.Current() == PresetId::Low);
    changed = false;
    for (int i = 0; i < 1000 && !changed; ++i, t += 0.0333) changed = g.Update(t, 12.0);  // fast
    CHECK(changed && g.Current() == PresetId::Balanced);
    // Never above user max.
    for (int i = 0; i < 1000; ++i, t += 0.0333) g.Update(t, 5.0);
    CHECK(g.Current() == PresetId::Balanced);
    return 0;
}

int main() {
    if (TestModes() || TestMapper() || TestPerf()) return 1;
    std::printf("all %d checks passed\n", g_checks);
    return 0;
}
