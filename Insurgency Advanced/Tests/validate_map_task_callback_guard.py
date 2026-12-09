"""Guard the vanilla campaign map task callback when no local faction exists."""
from pathlib import Path
import unittest

from source_contracts import method_body


ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "Scripts/Game/INF_MapCampaignUI.c").read_text()


class MapTaskCallbackGuard(unittest.TestCase):
    def test_task_callback_skips_campaign_map_work_without_local_faction(self):
        callback = method_body(SOURCE, "override protected void OnTaskAdded(")
        guard = "if (!SCR_FactionManager.SGetLocalPlayerFaction())"
        self.assertIn(guard, callback)
        self.assertIn("super.OnTaskAdded(task)", callback)
        self.assertLess(callback.index(guard), callback.index("super.OnTaskAdded(task)"))


if __name__ == "__main__":
    unittest.main()
