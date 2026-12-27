"""Isolated state tests: run actual legacy mode functions against a passive recorder.

No firmware, motor, controller, transport, or hardware is started. Only
the requested STOP state and timer reset are checked.
"""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SKETCH = ROOT / "ConquerorCar_Driver_20220311"


def function(source, name):
    start = source.index("void ApplicationFunctionSet::" + name + "(void)")
    # Top-level definition ends with an unindented brace.
    end = source.index("\n}\n", start) + 2
    return source[start:end]


class LegacyModeStateTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.work.cleanup)
        source = (SKETCH / "ApplicationFunctionSet_xxx0.cpp").read_text(encoding="utf-8")
        harness = r"""
#include <cstdint>
#include <cassert>
#include <cstring>

enum Mode { Standby_mode, ObstacleAvoidance_mode, Follow_mode };
enum Motion { stop_it, Forward, Backward, Left, Right };
struct { Mode Functional_Mode = Standby_mode; } Application_ConquerorCarxxx0;
bool Car_LeaveTheGround = true;
uint16_t UltrasoundData_cm;
constexpr uint16_t FollowDetection = 20, ObstacleDetection = 22;
constexpr int ObstacleTurnSpeed = 250;
uint32_t clockMs;
unsigned long millis() { return clockMs; }
bool function_xxx(long x, long s, long e) { return s <= x && x <= e; }
struct {
    uint16_t cm = 100;
    bool valid = true;
    bool Start(uint16_t) { return true; }
    bool Pending() const { return false; }
    uint16_t Distance() const { return valid ? cm : 150; }
    bool DistanceValid() const { return valid; }
} AppULTRASONIC;
struct ApplicationFunctionSet {
    bool stopped = true;
    unsigned requests = 0;
    void ApplicationFunctionSet_Follow(void);
    void ApplicationFunctionSet_Obstacle(void);
    void ApplicationFunctionSet_ConquerorCarMotionControl(Motion m, int) {
        stopped = m == stop_it;
        ++requests;
    }
};
"""
        harness += function(source, "ApplicationFunctionSet_Follow") + "\n"
        harness += function(source, "ApplicationFunctionSet_Obstacle") + "\n"
        harness += r"""
int main(int argc, char **argv) {
    assert(argc == 2);
    ApplicationFunctionSet app;
    auto &mode = Application_ConquerorCarxxx0.Functional_Mode;
    if (!std::strcmp(argv[1], "reentry")) {
        // A normal mode entry starts its idle phase. Leaving and re-entering
        // much later must again explicitly request the idle phase.
        mode = Follow_mode; clockMs = 100;
        app.ApplicationFunctionSet_Follow();
        assert(app.stopped && app.requests == 1);
        mode = Standby_mode; clockMs = 200;
        app.ApplicationFunctionSet_Follow();
        mode = Follow_mode; clockMs = 5000;
        app.ApplicationFunctionSet_Follow();
        assert(app.stopped && app.requests == 2);
    } else if (!std::strcmp(argv[1], "follow-no-sample")) {
        mode = Follow_mode;
        AppULTRASONIC.valid = false;
        app.ApplicationFunctionSet_Follow();
        clockMs = 750;
        app.ApplicationFunctionSet_Follow();
        assert(app.stopped);
    } else {
        mode = ObstacleAvoidance_mode;
        AppULTRASONIC.valid = false;
        app.ApplicationFunctionSet_Obstacle();
        app.ApplicationFunctionSet_Obstacle();
        assert(app.stopped);
    }
}
"""
        unit = Path(cls.work.name) / "legacy_modes.cpp"
        unit.write_text(harness, encoding="utf-8")
        cls.binary = Path(cls.work.name) / ("legacy_modes.exe" if os.name == "nt" else "legacy_modes")
        subprocess.run([os.environ.get("CXX") or "c++", "-std=c++17",
                        "-Wall", "-Wextra", "-Werror", str(unit),
                        "-o", str(cls.binary)], check=True)

    def test_follow_reentry(self):
        subprocess.run([str(self.binary), "reentry"], check=True, timeout=10)

    def test_follow_no_measurement_remains_idle(self):
        subprocess.run([str(self.binary), "follow-no-sample"], check=True, timeout=10)

    def test_obstacle_no_measurement_remains_idle(self):
        subprocess.run([str(self.binary), "obstacle-no-sample"], check=True, timeout=10)
