"""Localization exports, resource registration and client-side formatting."""
from collections import Counter
import importlib.util
from pathlib import Path
import re
import unittest

from source_contracts import method_body


ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("inf_string_export", ROOT / "Tools" / "export_string_table.py")
EXPORT = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(EXPORT)


class Localization(unittest.TestCase):
    def test_all_referenced_keys_have_complete_unique_translations(self):
        keys = set()
        for source in (ROOT / "Language").glob("INF_*.st"):
            text = source.read_text(encoding="utf-8")
            items = EXPORT.read_items(text)
            self.assertEqual(len(items), len(re.findall(r'CustomStringTableItem "\{', text)))
            for key, targets in items:
                self.assertNotIn(key, keys)
                keys.add(key)
                expected = Counter(re.findall(r"%\d+", targets["en_us"]))
                for language, value in targets.items():
                    with self.subTest(key=key, language=language):
                        self.assertEqual(Counter(re.findall(r"%\d+", value)), expected)
                        self.assertNotIn("\ufffd", value)
        used = set()
        for folder in ("Scripts", "Prefabs", "Configs"):
            for path in (ROOT / folder).rglob("*"):
                if path.suffix in (".c", ".et", ".conf"):
                    used.update(re.findall(r"#(INF-[A-Za-z0-9_-]+)", path.read_text(encoding="utf-8")))
        self.assertTrue(used)
        self.assertEqual(used - keys, set())

    def test_runtime_exports_preserve_all_ids_texts_and_unicode(self):
        for source in (ROOT / "Language").glob("INF_*.st"):
            items = EXPORT.read_items(source.read_text(encoding="utf-8"))
            for language in EXPORT.LANGUAGES:
                path = source.with_suffix(f".{language}.conf")
                with self.subTest(path=path.name):
                    content = path.read_text(encoding="utf-8")
                    ids_block = re.search(r"Ids \{(.*?)\n \}", content, re.S)[1]
                    texts_block = re.search(r"Texts \{(.*?)\n \}", content, re.S)[1]
                    self.assertEqual(re.findall(r'^\s*"((?:[^"\\]|\\.)*)"', ids_block, re.M),
                                     [key for key, _ in items])
                    self.assertEqual(re.findall(r'^\s*"((?:[^"\\]|\\.)*)"', texts_block, re.M),
                                     [targets[language] for _, targets in items])

    def test_every_table_and_language_is_registered_with_matching_resource_metadata(self):
        project = (ROOT / "addon.gproj").read_text()
        definitions = re.findall(r'StringTableDefinition "\{[0-9A-F]{16}\}" \{(.*?)\n     \}', project, re.S)
        sources = set()
        guids = set()
        for block in definitions:
            source_guid, source_path = re.search(r'StringTableSource "\{([0-9A-F]{16})\}([^"]+)"', block).groups()
            sources.add(Path(source_path).name)
            languages = re.findall(r'Code "(\w+)"\s+StringTableRuntime "\{([0-9A-F]{16})\}([^"]+)"', block)
            self.assertEqual(sorted(code for code, _, _ in languages), sorted(EXPORT.LANGUAGES))
            for guid, resource in [(source_guid, source_path)] + [(guid, resource) for _, guid, resource in languages]:
                self.assertNotIn(guid, guids)
                guids.add(guid)
                path = ROOT / resource
                self.assertTrue(path.is_file(), resource)
                meta = path.with_suffix(path.suffix + ".meta").read_text()
                self.assertIn(f'Name "{{{guid}}}{resource}"', meta)
                kind = "StringTableResourceClass" if path.suffix == ".st" else "CONFResourceClass"
                for platform in ("PC", "XBOX_ONE", "XBOX_SERIES", "PS4", "PS5", "HEADLESS"):
                    self.assertIn(f"{kind} {platform}", meta)
        self.assertEqual(sources, {source.name for source in (ROOT / "Language").glob("INF_*.st")})

    def test_missing_and_duplicate_translations_fail_export_instead_of_silently_disappearing(self):
        source = (ROOT / "Language" / "INF_localization.st").read_text(encoding="utf-8")
        for invalid in (source.replace("Target_de_de", "Target_en_us", 1),
                        re.sub(r'^   Target_de_de "[^"]*"\n', "", source, count=1, flags=re.M),
                        source.replace('Id "INF-Capture-Contested"', 'Id "INF-Capture-Capturing"', 1)):
            with self.assertRaises(ValueError):
                EXPORT.read_items(invalid)

    def test_variable_text_is_localized_by_recipient_not_server(self):
        controller = (ROOT / "Scripts" / "Game" / "INF_GMDebugMarkers.c").read_text()
        receiver = method_body(controller, "protected void INF_RpcPrisonerResponse(")
        self.assertIn("WidgetManager.Translate(message, param)", receiver)
        self.assertNotIn("WidgetManager.Translate", method_body(controller, "void INF_SendPrisonerResponse("))
        intel = (ROOT / "Scripts" / "Game" / "INF_CacheObjective.c").read_text()
        task = method_body(intel, "protected SCR_Task INF_UpdateCaptureTask(")
        self.assertIn("task.GetTaskName(previousParams)", task)
        self.assertIn("previousParams[i] != titleParams[i]", task)
        self.assertIn("task.SetTaskName(title, titleParams)", task)
        self.assertNotIn("WidgetManager.Translate", task)


if __name__ == "__main__":
    unittest.main()
