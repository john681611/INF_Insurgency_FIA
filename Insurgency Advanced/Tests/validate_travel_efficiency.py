"""Timed travel activation contracts; no engine execution."""
from pathlib import Path
import re
import unittest

from source_contracts import method_body

ROOT = Path(__file__).resolve().parents[1]
RULES = (ROOT / "Scripts" / "Game" / "INF_BlockControl.c").read_text()
GRID = (ROOT / "Scripts" / "Game" / "INF_BuildingGrid.c").read_text()
EDITOR = (ROOT / "Scripts" / "Game" / "INF_ZoneEditorAttributes.c").read_text()
CONFIG = (ROOT / "Configs" / "Editor" / "AttributeLists" / "Edit.conf").read_text()
DEFAULTS = {
    field: float(re.search(r"static const float TRAVEL_" + field + r" = ([\d.]+);", RULES).group(1))
    for field in ("ENTER_SPEED", "ENTER_SECONDS", "EARLY_SPEED", "EARLY_SECONDS", "EXIT_SPEED", "EXIT_SECONDS")
}


class TravelModel:
    def __init__(self):
        self.fast = False
        self.above = None
        self.early = None
        self.below = None

    def sample(self, kph, now):
        if not self.fast:
            self.below = None
            if kph >= DEFAULTS["EARLY_SPEED"]:
                if self.early is None:
                    self.early = now
            else:
                self.early = None
            if kph >= DEFAULTS["ENTER_SPEED"]:
                if self.above is None:
                    self.above = now
            else:
                self.above = None
            if (self.early is not None and now - self.early >= DEFAULTS["EARLY_SECONDS"]) or \
                    (self.above is not None and now - self.above >= DEFAULTS["ENTER_SECONDS"]):
                self.fast = True
                self.above = None
                self.early = None
        else:
            self.above = None
            self.early = None
            if kph < DEFAULTS["EXIT_SPEED"]:
                if self.below is None:
                    self.below = now
                if now - self.below >= DEFAULTS["EXIT_SECONDS"]:
                    self.fast = False
                    self.below = None
            else:
                self.below = None
        return self.fast


class TravelEfficiency(unittest.TestCase):
    def test_defaults_and_exact_sustained_entry_boundary(self):
        self.assertEqual(DEFAULTS, {"ENTER_SPEED": 50, "ENTER_SECONDS": 20, "EARLY_SPEED": 100,
                                    "EARLY_SECONDS": 5, "EXIT_SPEED": 30, "EXIT_SECONDS": 15})
        model = TravelModel()
        self.assertFalse(model.sample(50, 0))
        for _ in range(50):
            self.assertFalse(model.sample(50, 0))
        self.assertFalse(model.sample(50, 19.999))
        self.assertTrue(model.sample(50, 20))

    def test_interrupted_entry_is_not_accumulated(self):
        model = TravelModel()
        for speed, now, expected in ((60, 0, False), (60, 19, False),
                                     (49, 19.5, False), (60, 20, False),
                                     (60, 39.999, False), (60, 40, True)):
            self.assertEqual(model.sample(speed, now), expected)

    def test_high_speed_enters_early(self):
        model = TravelModel()
        self.assertFalse(model.sample(100, 0))
        self.assertFalse(model.sample(100, 4.999))
        self.assertTrue(model.sample(100, 5))

    def test_high_speed_interruption_resets_only_the_early_timer(self):
        model = TravelModel()
        for speed, now, expected in ((120, 0, False), (120, 4, False), (80, 4.5, False),
                                     (120, 5, False), (120, 9.999, False), (120, 10, True)):
            self.assertEqual(model.sample(speed, now), expected)
        model = TravelModel()
        for speed, now, expected in ((60, 0, False), (120, 16, False), (80, 18, False),
                                     (80, 20, True)):
            self.assertEqual(model.sample(speed, now), expected)

    def test_exit_requires_fifteen_continuous_seconds_strictly_below_thirty(self):
        model = TravelModel()
        model.sample(60, 0)
        self.assertTrue(model.sample(60, 20))
        self.assertTrue(model.sample(29, 21))
        self.assertTrue(model.sample(29, 35.999))
        self.assertTrue(model.sample(30, 36))  # Resets rather than completes.
        self.assertTrue(model.sample(29, 37))
        self.assertTrue(model.sample(29, 51.999))
        self.assertFalse(model.sample(29, 52))

    def test_middle_band_preserves_mode_but_resets_pending_transitions(self):
        model = TravelModel()
        self.assertFalse(model.sample(40, 0))
        model.sample(60, 1)
        self.assertTrue(model.sample(60, 21))
        self.assertTrue(model.sample(40, 200))
        self.assertTrue(model.sample(29, 201))
        self.assertTrue(model.sample(40, 214))
        self.assertTrue(model.sample(29, 215))
        self.assertFalse(model.sample(29, 230))

    def test_engine_logic_uses_world_time_and_clears_stale_identity(self):
        body = RULES.split("static bool IsFast(", 1)[1].split("static int ZoneLimit(", 1)[0]
        self.assertIn("state.m_Character != character", body)
        self.assertIn("kph >= TRAVEL_EARLY_SPEED", body)
        self.assertIn("kph >= TRAVEL_ENTER_SPEED", body)
        self.assertIn("speed * 3.6 < TRAVEL_EXIT_SPEED", body)
        self.assertIn("now - state.m_EarlySince >= TRAVEL_EARLY_SECONDS * 1000", body)
        self.assertIn("now - state.m_AboveSince >= TRAVEL_ENTER_SECONDS * 1000", body)
        self.assertIn("now - state.m_BelowSince >= TRAVEL_EXIT_SECONDS * 1000", body)
        self.assertIn("GetGame().GetWorld().GetWorldTime(), patrols, entity", RULES)
        self.assertIn("s_FastPlayers.Remove(id)", RULES)
        self.assertIn("s_FastPlayers.Remove(s_FastPlayers.GetKey(stale))", RULES)

    def test_altitude_limit_applies_only_to_vehicle_occupants(self):
        collect = RULES.split("void Collect(IEntity owner, INF_BlockPresence presence", 1)[1].split("while (!pending.IsEmpty())", 1)[0]
        self.assertIn("static const float MAX_VEHICLE_ALTITUDE = 30;", RULES)
        self.assertIn("if (motionEntity && HeightAboveSurface(pos) > MAX_VEHICLE_ALTITUDE)", collect)
        self.assertLess(collect.index("CompartmentAccessComponent.GetVehicleIn(entity)"),
                        collect.index("MAX_VEHICLE_ALTITUDE"))

    def test_boats_over_deep_water_measure_from_the_water_surface(self):
        height = method_body(RULES, "static float HeightAboveSurface(")
        # Water is only looked up when the vehicle is already high above the terrain (the seabed at sea).
        self.assertLess(height.index("if (height <= MAX_VEHICLE_ALTITUDE)"), height.index("GetWaterSurfaceY"))
        self.assertIn("Vector(pos[0], ground, pos[2])", height)
        self.assertIn("world.GetOceanBaseHeight()", height)
        self.assertIn("Math.Min(height,", height)

    def test_travel_values_are_not_game_settings(self):
        for source in (GRID, EDITOR, CONFIG, (ROOT / "README.txt").read_text()):
            self.assertNotIn("INFTravel", source)
            self.assertNotIn("TravelSetting", source)


if __name__ == "__main__":
    unittest.main()
