"""Base service panel: event-driven server counts, event-driven base markers and reuse of the vanilla Conflict panel."""
from pathlib import Path
import re
import unittest

from source_contracts import mask_literals, method_body


SCRIPTS = Path(__file__).resolve().parents[1] / "Scripts" / "Game"
SERVICES = (SCRIPTS / "INF_CampServices.c").read_text()
OBJECTIVES = (SCRIPTS / "INF_CacheObjective.c").read_text()


class CampServices(unittest.TestCase):
    def test_counts_are_event_driven_without_loops(self):
        code = mask_literals(SERVICES)
        for loop in ("SetEventMask", "EOnFrame", "EOnPostFrame"):
            self.assertNotIn(loop, code)
        # The only scheduled call is the one-shot re-placement of the hover panel after the marker lays out.
        calls = re.findall(r"CallLater\([^;]*\);", code)
        self.assertEqual(["CallLater(PlaceUnderAnchor, 0, false);"], calls)
        changed = method_body(SERVICES, "static void ServiceChanged(")
        self.assertIn("Replication.IsServer()", changed)
        self.assertIn("Count(point);", changed)

    def test_arsenal_boxes_do_not_count_as_services(self):
        changed = method_body(SERVICES, "static void ServiceChanged(")
        self.assertLess(changed.index("FindComponent(SCR_ArsenalComponent)"), changed.index("services.Insert(service)"))

    def test_camps_always_show_their_arsenal_and_vehicle_stand(self):
        camp = method_body(SERVICES, "protected static int CampServices(")
        # Every buildable composition carries INF_CampOwnershipComponent, so camps are recognised by the camp system.
        self.assertIn("INF_ForestCamps.IsCampEntity(point)", camp)
        self.assertNotIn("INF_CampOwnershipComponent", camp)
        self.assertIn("1 << SCR_EServicePointType.ARMORY", camp)
        self.assertIn("!patrols.INF_UsesCampConstruction()", camp)
        self.assertIn("SCR_EServicePointType.LIGHT_VEHICLE_DEPOT", camp)
        self.assertIn("point.INF_SetServices(mask | CampServices(point));", method_body(SERVICES, "protected static void Count("))

    def test_player_bases_get_a_callsign_from_the_camp_name_pool(self):
        camps = (SCRIPTS / "INF_ForestCamps.c").read_text()
        spawn = method_body(camps, "static bool SpawnLayout(")
        self.assertLess(spawn.index("s_bSpawningCamp = true;"), spawn.index("INF_Spawn.Prefab("))
        self.assertLess(spawn.index("INF_Spawn.Prefab("), spawn.index("s_bSpawningCamp = false;"))
        self.assertIn("CampRoots().Insert(prop);", spawn)
        self.assertIn("CampRoots().RemoveItem(prop);", method_body(camps, "static void Cleanup("))
        name = method_body(SERVICES, "protected void INF_NameUnnamedBase(")
        self.assertIn("GetSpawnPointName().IsEmpty()", name)
        for skipped in ("SCR_PlayerSpawnPoint", "INF_ForestCamps.IsCampEntity(this)", "SCR_CampaignMilitaryBaseComponent"):
            self.assertIn(skipped, name)
        self.assertNotIn("INF_CampOwnershipComponent", name)
        self.assertIn('SetSpawnPointName("Base " + callsign)', name)
        self.assertIn("Replication.IsServer()", method_body(SERVICES, "override protected void OnSetFactionKey("))
        camps = (SCRIPTS / "INF_ForestCamps.c").read_text()
        self.assertIn("INF_BaseNames.NextCallsign(faction)", method_body(camps, "protected string GetCampName("))

    def test_callsigns_are_tracked_per_faction_without_a_retry_loop(self):
        camps = (SCRIPTS / "INF_ForestCamps.c").read_text()
        pick = method_body(camps, "static string NextCallsign(")
        # A shared list with a random retry loop hung when factions had different pool sizes.
        self.assertIn("s_mUsed.Get(key)", pick)
        self.assertIn("scrFaction.GetFactionKey()", pick)
        self.assertIn("free.GetRandomElement()", pick)
        self.assertNotIn("while", pick)

    def test_a_base_restored_after_its_saved_services_still_counts_them(self):
        init = method_body(SERVICES, "override void EOnInit(")
        self.assertLess(init.index("super.EOnInit(owner);"), init.index("INF_CampServices.SpawnPointAdded(this);"))

    def test_base_markers_rebuild_on_events_not_a_poll(self):
        refresh = method_body(OBJECTIVES, "protected void INF_RefreshBaseMarkers(")
        # A rebuild never schedules another; a failed placement waits for the next map open or change.
        self.assertNotIn("CallLater(", refresh)
        self.assertNotIn("CallLater(INF_RefreshBaseMarkers, 3000", method_body(OBJECTIVES, "override void OnGameModeStart("))
        queue = method_body(OBJECTIVES, "protected void INF_QueueBaseMarkers(")
        self.assertLess(queue.index("mapEntity.IsOpen()"), queue.index("CallLater("))
        watch = method_body(OBJECTIVES, "protected void INF_WatchBaseSpawnPoints(")
        for event in ("Event_SpawnPointAdded", "Event_SpawnPointRemoved", "Event_SpawnPointFactionAssigned",
                      "OnSpawnPointNameChanged", "GetOnMapOpen()"):
            self.assertIn(event + ".Insert(", watch)
            self.assertIn(event + ".Remove(", watch)
        self.assertIn("INF_WatchBaseSpawnPoints(false);", method_body(OBJECTIVES, "override void OnGameModeEnd("))

    def test_every_base_marker_is_registered_for_the_panel(self):
        place = method_body(OBJECTIVES, "protected void INF_PlaceBaseMarker(")
        self.assertIn("INF_CampServicePanel.RegisterBase(marker, point);", place)

    def test_base_markers_stay_off_the_respawn_menu(self):
        refresh = method_body(OBJECTIVES, "protected void INF_RefreshBaseMarkers(")
        self.assertIn("!INF_IsDeployMapOpen()", refresh)
        self.assertIn("EMapEntityMode.SPAWNSCREEN", method_body(OBJECTIVES, "protected bool INF_IsDeployMapOpen("))

    def test_respawn_menu_spawn_points_show_the_service_row(self):
        hover = SERVICES.split("modded class SCR_MapUISpawnPoint", 1)[1]
        self.assertIn("INF_CampServicePanel.ShowForSpawnPoint(m_wRoot, m_SpawnPoint);", method_body(hover, "override bool OnMouseEnter("))
        self.assertIn("INF_CampServicePanel.Hide();", method_body(hover, "override bool OnMouseLeave("))

    def test_base_markers_are_drawn_once_and_unowned_even_with_the_map_open(self):
        place = method_body(OBJECTIVES, "protected void INF_PlaceBaseMarker(")
        self.assertIn("markerMgr.INF_InsertLocalMarker(marker);", place)
        self.assertNotIn("InsertStaticMarker(", place)
        insert = method_body((SCRIPTS / "INF_GMDebugMarkers.c").read_text(), "void INF_InsertLocalMarker(")
        self.assertLess(insert.index("SetMarkerOwnerID(-1)"), insert.index("m_aDisabledMarkers.Insert(marker)"))
        # The per-frame update runs OnUpdate on active markers before creating widgets; an active marker without one crashes.
        self.assertNotIn("m_aStaticMarkers.Insert", insert)
        self.assertNotIn("OnCreateMarker", insert)

    def test_panel_reuses_the_vanilla_conflict_layout_and_icons(self):
        self.assertIn('"{14E86B20D0ED993F}UI/layouts/Campaign/ServiceContainer.layout"', SERVICES)
        self.assertIn('"{0DBF4B0B6DFDF109}Configs/Map/BaseServiceIcons.conf"', SERVICES)


if __name__ == "__main__":
    unittest.main()
