"""Capture-status popup conditions and player delivery contracts."""
from pathlib import Path
import unittest

from source_contracts import method_body


ROOT = Path(__file__).resolve().parents[1]
BLOCK = (ROOT / "Scripts/Game/INF_BlockControl.c").read_text()
GRID = (ROOT / "Scripts/Game/INF_BuildingGrid.c").read_text()
STATE = (ROOT / "Scripts/Game/INF_ZoneStateSystem.c").read_text()
HINTS = (ROOT / "Scripts/Game/INF_GMDebugMarkers.c").read_text()


class CaptureStatusPopups(unittest.TestCase):
    def test_only_active_capture_players_receive_nearby_status(self):
        collect = method_body(BLOCK, "void CollectPlayers(")
        self.assertIn("m_CapturerIDs.Clear()", collect)
        self.assertIn("m_Capturers.Insert(pos)", collect)
        self.assertIn("m_CapturerIDs.Insert(id)", collect)

        update = method_body(STATE, "protected void UpdateCaptureStatusPopups(")
        self.assertIn("CollectNearby(presence.m_Capturers, INF_BlockRules.PLAYER_CAPTURE_RADIUS, nearby)", update)
        self.assertIn("INF_BlockRules.InCaptureArea(state.m_vCenter, position)", update)
        self.assertIn("selected.Set(playerId, state)", update)
        self.assertIn("controller.INF_SendCaptureStatus(status, remainingMs, holdMs)", update)
        self.assertIn("controller.INF_SendCaptureStatus(INF_ECaptureStatus.NONE)", update)
        self.assertNotIn("m_mINFCaptureHintStatus", GRID + STATE)
        tick = method_body(STATE, "protected void ZoneTick(")
        self.assertEqual(tick.count("UpdateCaptureStatusPopups("), 1)
        self.assertIn("UpdateCaptureStatusPopups(GetPresence())", tick)
        self.assertNotIn("UpdateCaptureStatusPopups", method_body(STATE, "protected INF_BlockPresence StepCapture("))

    def test_contested_status_tracks_capture_blockers_only(self):
        check = method_body(STATE, "void CheckCapture(")
        self.assertIn("bool captureReady = (state.m_bEverHadLiving || state.m_bINFSpawnExhausted) && state.m_iINFPendingGroups == 0", check)
        self.assertIn("settled && presence.CanCapture(state.m_vCenter)", check)
        self.assertIn("!INF_Defences.GuardsAlive(state, presence)", check)
        self.assertIn("captureReady && capturers > 0", check)
        self.assertIn("!settled && state.m_bINFInboundWaiting", check)
        self.assertIn("settled && !eligible", check)
        self.assertIn("state.m_bINFHintContested = false", check)

    def test_counterattack_alert_is_sent_when_attack_launches(self):
        attack = method_body(STATE, "void AttackStarted(")
        self.assertIn("NotifyCounterattackStarted(state)", attack)

        retake = method_body(STATE, "void CheckRetake(")
        self.assertNotIn("NotifyCounterattackStarted", retake)
        notify = method_body(STATE, "protected void NotifyCounterattackStarted(")
        self.assertIn("COUNTERATTACK_NOTICE_MAX_DISTANCE", notify)
        self.assertNotIn("distanceSq <= 40000", notify)
        self.assertIn("controller.INF_SendCaptureStatus(INF_ECaptureStatus.RETAKING)", notify)

    def test_status_rpc_uses_persistent_non_modal_popup(self):
        send = method_body(HINTS, "void INF_SendCaptureStatus(")
        self.assertIn("Replication.IsServer()", send)
        self.assertIn("RplRcver.Owner", HINTS)
        self.assertIn("Rpc(INF_RpcCaptureStatus, status, remainingMs, holdMs)", send)
        receive = method_body(HINTS, "protected void INF_RpcCaptureStatus(")
        self.assertIn("GetPlayerId() != SCR_PlayerController.GetLocalPlayerId()", receive)
        self.assertIn("SCR_PopUpNotification.GetInstance()", receive)
        self.assertIn("#INF-Capture-Capturing", receive)
        self.assertIn("#INF-Capture-Contested", receive)
        self.assertIn("#INF-Capture-Retaking", receive)
        self.assertIn("message = WidgetManager.Translate(message)", receive)
        self.assertIn("popup.PopupMsg(message, -1, prio: priority", receive)
        self.assertIn("popup.PopupMsg(message, 5, prio:", receive)
        self.assertIn("progressStart: progressStart, progressEnd: progressEnd", receive)
        self.assertIn("popup.HideCurrentMsg()", receive)
        self.assertNotIn("ShowCustomHint", receive)

    def test_capture_popup_family_is_replaced_and_cleared(self):
        receive = method_body(HINTS, "protected void INF_RpcCaptureStatus(")
        family = receive.split("bool currentCaptureStatus = ", 1)[1].split(
            "if (status == INF_ECaptureStatus.NONE)", 1)[0]
        for priority in ("CAPTURING", "CONTESTED", "RETAKING", "INBOUND", "CAPTURED"):
            with self.subTest(priority=priority):
                self.assertIn(f"INF_ECaptureStatusPopupPriority.{priority}", family)

        clear = receive.split("if (status == INF_ECaptureStatus.NONE)", 1)[1].split(
            "string message;", 1)[0]
        self.assertIn("if (currentCaptureStatus)", clear)
        self.assertIn("popup.HideCurrentMsg()", clear)

        notice = receive.split(
            "if (status == INF_ECaptureStatus.RETAKING || status == INF_ECaptureStatus.CAPTURED)", 1
        )[1].split("if (status == INF_ECaptureStatus.CONTESTED", 1)[0]
        self.assertLess(notice.index("popup.HideCurrentMsg()"), notice.index("popup.PopupMsg("))

    def test_capture_popup_timing_uses_existing_capture_progress(self):
        update = method_body(STATE, "protected void UpdateCaptureStatusPopups(")
        self.assertIn("INF_BlockRules.CaptureHold(presence.CapturersInArea(state.m_vCenter))", update)
        self.assertIn("1 - state.m_fINFCaptureProgress", update)
        self.assertIn("controller.INF_SendCaptureStatus(status, remainingMs, holdMs)", update)
        send = method_body(HINTS, "void INF_SendCaptureStatus(")
        self.assertIn("status == m_iINFSentCaptureStatus && status != INF_ECaptureStatus.CAPTURING", send)
        receive = method_body(HINTS, "protected void INF_RpcCaptureStatus(")
        self.assertIn("currentMsg.m_fProgressStart = progressStart", receive)
        self.assertIn("currentMsg.m_fProgressEnd = progressEnd", receive)
        self.assertIn("popup.ChangeProgressBarFinish(progressEnd)", receive)

    def test_purple_zone_has_distinct_persistent_status(self):
        update = method_body(STATE, "protected int CaptureStatus(")
        self.assertIn("state.m_bINFInboundWaiting && !state.INF_IsCapturing()", update)
        self.assertLess(update.index("return INF_ECaptureStatus.INBOUND"),
                        update.index("return INF_ECaptureStatus.CONTESTED"))
        receive = method_body(HINTS, "protected void INF_RpcCaptureStatus(")
        self.assertIn('message = "#INF-Capture-Inbound"', receive)
        self.assertIn("status == INF_ECaptureStatus.CONTESTED || status == INF_ECaptureStatus.INBOUND", receive)
        self.assertIn("currentMsg.m_iPriority == INF_ECaptureStatusPopupPriority.INBOUND", receive)

    def test_capture_completion_notifies_only_present_capturers_after_commit(self):
        capture = method_body(STATE, "void CheckCapture(")
        self.assertLess(capture.index("CompleteCapture(state)"),
                        capture.index("NotifyCaptureCompleted(state, presence)"))
        notify = method_body(STATE, "protected void NotifyCaptureCompleted(")
        self.assertIn("presence.m_CapturerIDs", notify)
        self.assertIn("INF_BlockRules.InCaptureArea(state.m_vCenter, presence.m_Capturers[i])", notify)
        self.assertIn("controller.INF_SendCaptureStatus(INF_ECaptureStatus.CAPTURED)", notify)
        self.assertNotIn("NotifyCaptureCompleted", method_body(STATE, "protected void CompleteCapture("))
        receive = method_body(HINTS, "protected void INF_RpcCaptureStatus(")
        self.assertIn('message = "#INF-Capture-Completed"', receive)
        self.assertIn("status == INF_ECaptureStatus.RETAKING || status == INF_ECaptureStatus.CAPTURED", receive)
        self.assertNotIn("POSITION SECURED", receive)

    def test_leaving_one_overlapping_zone_does_not_clear_the_other(self):
        update = method_body(STATE, "protected void UpdateCaptureStatusPopups(")
        self.assertIn("vector.DistanceSqXZ(position, state.m_vCenter) < vector.DistanceSqXZ(position, current.m_vCenter)", update)
        cleanup = update.split("foreach (int playerId, INS_AmbientPatrolZoneState previous", 1)[1]
        self.assertLess(cleanup.index("if (selected.Contains(playerId))"),
                        cleanup.index("controller.INF_SendCaptureStatus(INF_ECaptureStatus.NONE)"))
        self.assertIn("m_CaptureStatusZones = selected", cleanup)
        self.assertNotIn("INF_SendCaptureStatus", method_body(STATE, "void NotifyChanged("))
        previous = {1: "A", 2: "A"}
        selected = {1: "B"}
        cleared = [player for player in previous if player not in selected]
        self.assertEqual(cleared, [2])

    def test_cleanup_does_not_depend_on_capture_candidates_or_player_eligibility(self):
        update = method_body(STATE, "protected void UpdateCaptureStatusPopups(")
        self.assertNotIn("m_Holds", update)
        self.assertNotIn("m_Candidates", update)
        self.assertIn("previous : m_CaptureStatusZones", update)
        self.assertIn("UpdateCaptureStatusPopups(null)", method_body(STATE, "void Stop("))
        tick = method_body(STATE, "protected void ZoneTick(")
        self.assertLess(tick.index("UpdateCaptureStatusPopups"), tick.index("if (keepAlive)"))

    def test_notices_suspend_updates_then_allow_unchanged_status_to_resume(self):
        send = method_body(HINTS, "void INF_SendCaptureStatus(")
        self.assertIn("m_fINFCaptureNoticeUntil = now + 5000", send)
        self.assertIn("m_iINFSentCaptureStatus = -1", send)
        self.assertLess(send.index("if (now < m_fINFCaptureNoticeUntil)"),
                        send.index("m_iINFSentCaptureStatus = status"))
        self.assertLess(send.index("if (now < m_fINFCaptureNoticeUntil)"),
                        send.index("Rpc(INF_RpcCaptureStatus"))
        # A notice invalidates delivery, not the selected zone's unchanged state.
        last_sent = -1
        notice_until = 5000
        sent_at = []
        for now in (2000, 4000, 6000, 8000):
            status = "contested"
            if now < notice_until or status == last_sent:
                continue
            last_sent = status
            sent_at.append(now)
        self.assertEqual(sent_at, [6000])

    def test_progress_timing_rescales_without_restarting_progress(self):
        receive = method_body(HINTS, "protected void INF_RpcCaptureStatus(")
        self.assertLess(receive.index("currentMsg.m_fProgressStart = progressStart"),
                        receive.index("popup.ChangeProgressBarFinish(progressEnd)"))
        for progress, hold_ms in ((0.2, 10000), (0.4, 2000), (0.8, 8000)):
            with self.subTest(progress=progress, hold_ms=hold_ms):
                now = 100000
                end = now + hold_ms * (1 - progress)
                start = end - hold_ms
                self.assertAlmostEqual((now - start) / (end - start), progress)
                self.assertAlmostEqual(end - now, hold_ms * (1 - progress))


if __name__ == "__main__":
    unittest.main()
