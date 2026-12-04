"""Offline cache-hint marker presentation contracts."""
from pathlib import Path
import unittest

from source_contracts import method_body


ROOT = Path(__file__).resolve().parents[1]
MANAGER = (ROOT / "Scripts/Game/INF_CacheObjective.c").read_text()


def hint_colour(distance):
    if distance < 300:
        return "bright red"
    if distance < 750:
        return "dark red"
    if distance < 1250:
        return "amber"
    if distance < 2000:
        return "light amber"
    return "white"


class CacheHintMarkerContracts(unittest.TestCase):
    def test_colour_bands_are_coarse_and_ordered_cold_to_hot(self):
        self.assertEqual(
            [hint_colour(value) for value in (0, 299, 300, 749, 750, 1249, 1250, 1999, 2000, 5000)],
            ["bright red", "bright red", "dark red", "dark red", "amber", "amber", "light amber", "light amber", "white", "white"],
        )
        colour = method_body(MANAGER, "protected int INF_CacheHintColorEntry(")
        for threshold in ("distMetres < 300", "distMetres < 750", "distMetres < 1250", "distMetres < 2000"):
            self.assertIn(threshold, colour)
        self.assertIn("placed.GetColorEntries()", colour)
        self.assertIn("if (entries.Count() < 5)", colour)
        self.assertIn("return tier", colour)
        creation = method_body(MANAGER, "override protected void CreateCacheMarker(")
        self.assertIn("override protected void CreateCacheMarker(int worldX, int worldZ, int distMetres, int cacheIndex)", MANAGER)
        # The colour must be on the marker before the base mod's insert broadcasts it to connected players.
        pending = creation.index("INF_SetNextColorEntry(INF_CacheHintColorEntry(distMetres))")
        insert = creation.index("super.CreateCacheMarker(worldX, worldZ, distMetres, cacheIndex)")
        self.assertLess(pending, insert)
        self.assertIn("INF_SetNextColorEntry(-1)", creation[insert:])
        self.assertNotIn("SetColorEntry(INF_CacheHintColorEntry", creation)
        markers = (ROOT / "Scripts/Game/INF_GMDebugMarkers.c").read_text()
        hook = method_body(markers, "override void InsertStaticMarker(")
        self.assertIn("override void InsertStaticMarker(SCR_MapMarkerBase marker, bool isLocal, bool isServerMarker = false)", markers)
        self.assertLess(hook.index("marker.SetColorEntry(s_iINFNextColorEntry)"), hook.index("super.InsertStaticMarker("))
        self.assertIn("s_iINFNextColorEntry = -1", hook)
        self.assertNotIn("SetTextVisible", creation)
        self.assertNotIn("SetText(", creation)
        self.assertNotIn("SetIconEntry", creation)
        self.assertNotIn("SetWorldPos", creation)

    def test_marker_style_has_no_runtime_polling_or_visual_geometry(self):
        creation = method_body(MANAGER, "override protected void CreateCacheMarker(")
        forbidden = ("EOnFrame", "OnUpdate", "CallLater", "CanvasWidget", "TessellateCircle",
                     "PolygonDrawCommand", "LineDrawCommand", "SetSize", "SetIconEntry")
        for token in forbidden:
            self.assertNotIn(token, creation)

    def test_player_and_gm_maps_share_native_marker_widget_component(self):
        gm = (ROOT / "Scripts/Game/INF_GMMapMarkersUI.c").read_text()
        config = (ROOT / "Configs/Map/INF_MapEditor.conf").read_text()
        self.assertIn("class INF_GMMapMarkersUI : SCR_MapMarkersUI", gm)
        self.assertIn("super.OnMapOpen(config)", gm)
        self.assertIn('SCR_MapConfig : "{19C76194B21EC3E1}Configs/Map/MapEditor.conf"', config)
        self.assertNotIn("INF_GMMapMarkersUI", MANAGER)


if __name__ == "__main__":
    unittest.main()
