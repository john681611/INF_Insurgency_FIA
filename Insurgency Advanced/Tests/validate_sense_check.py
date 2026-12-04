"""Objective sense check contracts; not an engine simulation."""
from collections import Counter
from pathlib import Path
import re
import unittest

from source_contracts import mask_literals, method_body

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "Scripts/Game"
SENSE = (SCRIPTS / "INF_SenseCheck.c").read_text()
INTEL = (SCRIPTS / "INF_CacheObjective.c").read_text()
GRID = (SCRIPTS / "INF_BuildingGrid.c").read_text()
LOCAL = re.compile(r"(?:^|[(,;{]|foreach\s*\()\s*(?:ref\s+)?(?!(?:return|else|new|delete|case)\b)[A-Za-z_]\w*(?:<[^>\n]+>)?\s+([a-z]\w*)\s*(?=[=;,:)])", re.MULTILINE)


class SenseCheck(unittest.TestCase):
    def test_a_fault_is_repaired_only_when_seen_on_two_passes_and_within_budget(self):
        resolve = method_body(SENSE, "protected void Resolve(")
        self.assertLess(resolve.index("repairs >= REPAIR_LIMIT"), resolve.index("Repair(fault)"))
        self.assertLess(resolve.index("!m_mSuspects.Contains(fault.m_sId)"), resolve.index("Repair(fault)"))
        self.assertIn("Schedule(RECHECK_MS)", resolve)
        # Report-only faults never reach Repair.
        self.assertLess(resolve.index("INF_ESenseRepair.NONE"), resolve.index("m_mRepairs.Get"))
        checks = "".join(method_body(SENSE, sig) for sig in (
            "protected void CheckCaches(", "protected void CheckCamps(", "protected void CheckOfficers("))
        for action in ("Repair(", "Rebuild(", "Down(", "Delete", "RespawnCache(", "MakeFriendly("):
            self.assertNotIn(action, checks, "detection must only read the registries")

    def test_respawned_cache_takes_the_vanished_slot_before_the_late_registration_rejection(self):
        register = method_body(INTEL, "override void RegisterCache(")
        replace = register.index("INF_ReplaceCacheEntity(slot, cacheEntity)")
        self.assertLess(replace, register.index("Rejected cache registration"))
        guard = register[:replace]
        for condition in ("m_bINFIntelLoaded", "!m_aCacheDestroyed[slot]", "!m_aCacheEntities[slot]"):
            self.assertIn(condition, guard)
        swap = method_body(INTEL, "void INF_ReplaceCacheEntity(")
        for registry in ("m_aCacheEntities.Set(index, entity)", "INF_ForestCampRewards.SetCacheEntity(", "ReplaceCache(pos, entity)"):
            self.assertIn(registry, swap)

    def test_moved_or_wrecked_cache_is_deleted_before_the_delayed_respawn(self):
        replace = method_body(SENSE, "protected bool ReplaceCache(")
        self.assertLess(replace.index("INF_ReplaceCacheEntity(index, null)"), replace.index("DeleteEntityAndChildren(old)"))
        self.assertLess(replace.index("DeleteEntityAndChildren(old)"), replace.index("CallLater(DelayedRespawn"))
        self.assertIn("destroyed[index] || Present(entities[index])", method_body(SENSE, "protected bool RespawnCache("))

    def test_runs_from_the_zone_loop_on_a_timestamp_without_its_own_timer(self):
        zones = (SCRIPTS / "INF_ZoneStateSystem.c").read_text()
        tick = method_body(zones, "protected void ZoneTick(")
        self.assertIn("patrols.INF_StepUpkeep()", tick)
        upkeep = method_body(GRID, "bool INF_StepUpkeep(")
        self.assertIn("m_INFSenseCheck.Step()", upkeep)
        self.assertIn("m_INFForestCamps.StepServices(now)", upkeep)
        # Only prisoners with players online keep the loop awake.
        self.assertIn("return INF_PrisonerComponent.StepAll(now) && GetGame().GetPlayerManager().GetPlayerCount() > 0", upkeep)
        camps = (SCRIPTS / "INF_ForestCamps.c").read_text()
        self.assertNotIn("CallLater(MaintainServices", camps)
        self.assertIn("m_ServiceTimer.Due(now, SERVICE_CHECK_MS)", method_body(camps, "void StepServices("))
        step = method_body(SENSE, "void Step(")
        self.assertIn("m_Timer.Due(", step)
        self.assertNotIn("CallLater(Pass", SENSE)
        self.assertNotIn("CallLater", method_body(SENSE, "protected void Schedule("))
        # Every zone-loop step shares the one timing gate rather than its own timestamp field.
        for field in ("m_fINFNextProximityAt", "m_fINFNextAttackStepAt", "m_fINFNextMonitorAt"):
            self.assertNotIn(field, GRID)
        self.assertNotIn("m_fNextAt", SENSE)
        for timer in ("m_INFProximityTimer.Due(", "m_INFAttackStepTimer.Due(", "m_INFMonitorTimer.Due("):
            self.assertIn(timer, GRID)

    def test_starts_after_static_sites_are_ready_and_stops_with_the_mission(self):
        ready = method_body(GRID, "void INF_StaticCampLayoutsReady(")
        self.assertLess(ready.index("m_bINFCampsReady = true"), ready.index("m_INFSenseCheck.Start(m_iINFSenseCheckMinutes)"))
        self.assertIn("m_INFSenseCheck.Stop()", method_body(GRID, "override void OnGameModeEnd("))
        self.assertIn('"m_iINFSenseCheckMinutes", m_iINFSenseCheckMinutes', GRID)

    def test_enforce_limits(self):
        source = mask_literals(SENSE)
        self.assertNotRegex(SENSE, r"%1\d", "string.Format supports %1 to %9 only")
        self.assertNotRegex(source, r"case [\w.]+:\s*case ", "no stacked case labels")
        for method in re.finditer(r"^\t(?:protected |static |override )*[\w<>]+ (\w+)\([^)]*\)\s*\{", source, re.MULTILINE):
            body = method_body(source, method.group(0).rstrip("{").rstrip())
            names = LOCAL.findall(body)
            repeated = [name for name, count in Counter(names).items() if count > 1]
            with self.subTest(method=method.group(1)):
                self.assertEqual(repeated, [], "Enforce locals must be unique across a whole function")


if __name__ == "__main__":
    unittest.main()
