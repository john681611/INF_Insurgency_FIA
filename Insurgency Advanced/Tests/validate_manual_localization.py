"""Field manual string-table coverage and resource integrity checks."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
MANUAL_PATH = ROOT / "Configs" / "FieldManual" / "FieldManualConfigRoot.conf"
TABLE_PATH = ROOT / "Language" / "INF_manual.st"
LANGUAGES = (
    "cs_cz", "de_de", "en_us", "es_es", "fr_fr", "it_it", "ja_jp",
    "ko_kr", "pl_pl", "pt_br", "ru_ru", "uk_ua", "zh_cn",
)


def balanced_braces(text):
    without_strings = re.sub(r'"(?:\\.|[^"\\])*"', '""', text)
    depth = 0
    for char in without_strings:
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth < 0:
                return False
    return depth == 0


def balanced_quotes(text):
    for line in text.splitlines():
        quoted = False
        escaped = False
        for char in line:
            if char == "\\" and quoted and not escaped:
                escaped = True
                continue
            if char == '"' and not escaped:
                quoted = not quoted
            escaped = False
        if quoted:
            return False
    return True


def markup_tags_are_balanced(text):
    stack = []
    for match in re.finditer(r"<(/?)([A-Za-z][A-Za-z0-9]*)(?:\s[^<>]*)?(/?)>", text):
        closing, name, self_closing = match.groups()
        if self_closing:
            continue
        if closing:
            if not stack or stack.pop() != name:
                return False
        else:
            stack.append(name)
    return not stack


class ManualLocalization(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.manual = MANUAL_PATH.read_text(encoding="utf-8")
        cls.table = TABLE_PATH.read_text(encoding="utf-8")

    def test_every_manual_field_uses_a_localized_key_except_addon_identity(self):
        manual_section = self.manual.split('m_sTitle "Insurgency Advanced"', 1)[1]
        fields = re.findall(r'm_s(?:Title|Text) "([^"]+)"', manual_section)
        self.assertEqual(fields[:1], ["Insurgency Advanced"])
        self.assertEqual(len(fields), 39)
        references = fields[1:]
        self.assertEqual(len(references), 38)
        self.assertTrue(all(value.startswith("#INF-Manual-") for value in references))
        self.assertEqual(len(references), len(set(references)))
        self.assertTrue(balanced_braces(self.manual))
        self.assertTrue(balanced_quotes(self.manual))

    def test_every_key_has_all_languages_and_preserves_formatting(self):
        self.assertTrue(balanced_braces(self.table))
        self.assertTrue(balanced_quotes(self.table))
        blocks = re.findall(
            r'  CustomStringTableItem "\{([0-9A-F]{16})\}" \{\n(.*?)\n  \}',
            self.table,
            flags=re.DOTALL,
        )
        self.assertEqual(len(blocks), 38)
        self.assertEqual(len({guid for guid, _ in blocks}), len(blocks))

        entries = {}
        entry_order = []
        for _, body in blocks:
            key_match = re.search(r'^\s*Id "([^"]+)"$', body, flags=re.MULTILINE)
            self.assertIsNotNone(key_match)
            key = key_match.group(1)
            translations = dict(re.findall(
                r'^\s*Target_([a-z]{2}_[a-z]{2}) "((?:\\.|[^"\\])*)"$',
                body,
                flags=re.MULTILINE,
            ))
            self.assertEqual(set(translations), set(LANGUAGES), key)
            self.assertTrue(all(text.strip() for text in translations.values()), key)
            english = translations["en_us"]
            placeholders = re.findall(r"%\d+", english)
            tags = re.findall(r"</?[A-Za-z][^<>]*>", english)
            self.assertTrue(markup_tags_are_balanced(english), key)
            for language, text in translations.items():
                with self.subTest(key=key, language=language):
                    self.assertEqual(re.findall(r"%\d+", text), placeholders)
                    self.assertEqual(re.findall(r"</?[A-Za-z][^<>]*>", text), tags)
                    self.assertTrue(markup_tags_are_balanced(text))
            self.assertNotIn(key, entries)
            entries[key] = translations
            entry_order.append(key)

        manual_section = self.manual.split('m_sTitle "Insurgency Advanced"', 1)[1]
        references = re.findall(
            r'm_s(?:Title|Text) "(#INF-Manual-[^"]+)"',
            manual_section,
        )
        self.assertEqual(references, ["#" + key for key in entry_order])

    def test_source_and_runtime_meta_resources_are_unique_and_well_formed(self):
        meta_paths = [ROOT / "Language" / "INF_manual.st.meta"]
        meta_paths.extend(ROOT / "Language" / f"INF_manual.{language}.conf.meta"
                          for language in LANGUAGES)
        identifiers = []
        for path in meta_paths:
            contents = path.read_text(encoding="utf-8")
            match = re.search(r'Name "\{([0-9A-F]{16})\}([^"]+)"', contents)
            self.assertIsNotNone(match, path.name)
            identifiers.append(match.group(1))
            self.assertEqual(match.group(2), f"Language/{path.name.removesuffix('.meta')}")
            self.assertTrue(balanced_braces(contents), path.name)
        self.assertEqual(len(identifiers), len(set(identifiers)))


if __name__ == "__main__":
    unittest.main()
