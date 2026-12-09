"""Export Language/INF_*.st runtime tables; use --check to detect stale exports."""
import argparse
from pathlib import Path
import re
import sys


ROOT = Path(__file__).resolve().parents[1]
LANGUAGES = ("cs_cz", "de_de", "en_us", "es_es", "fr_fr", "it_it", "ja_jp",
             "ko_kr", "pl_pl", "pt_br", "ru_ru", "uk_ua", "zh_cn")


def read_items(text):
    items = []
    seen = set()
    blocks = re.findall(r'CustomStringTableItem "\{[0-9A-F]{16}\}" \{(.*?)\n  \}', text, re.S)
    if not blocks or len(blocks) != text.count('CustomStringTableItem "{'):
        raise ValueError("Missing or malformed localization entries")
    for block in blocks:
        match = re.search(r'^\s*Id "([^"]+)"', block, re.M)
        if not match:
            raise ValueError("Localization entry has no Id")
        key = match[1]
        if key in seen:
            raise ValueError(f"Duplicate localization Id: {key}")
        seen.add(key)
        pairs = re.findall(r'^\s*Target_(\w+) "((?:[^"\\]|\\.)*)"\s*$', block, re.M)
        targets = dict(pairs)
        if len(pairs) != len(targets):
            raise ValueError(f"Duplicate language for {key}")
        if set(targets) != set(LANGUAGES) or not all(targets.values()):
            raise ValueError(f"Incomplete or invalid languages for {key}")
        items.append((key, targets))
    return items


def runtime(items, language):
    ids = "".join(f'  "{key}"\n' for key, _ in items)
    texts = "".join(f'  "{targets[language]}"\n' for _, targets in items)
    return f"StringTableRuntime {{\n Ids {{\n{ids} }}\n Texts {{\n{texts} }}\n}}\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    stale = []
    sources = sorted((ROOT / "Language").glob("INF_*.st"))
    if not sources:
        parser.error("No INF string tables found")
    tables = []
    seen = set()
    for source in sources:
        try:
            items = read_items(source.read_text(encoding="utf-8"))
        except ValueError as error:
            parser.error(f"{source.name}: {error}")
        keys = {key for key, _ in items}
        if seen & keys:
            parser.error(f"Duplicate localization Ids across tables: {sorted(seen & keys)}")
        seen.update(keys)
        tables.append((source, items))
    for source, items in tables:
        for language in LANGUAGES:
            path = source.with_suffix(f".{language}.conf")
            content = runtime(items, language).replace("\n", "\r\n").encode("utf-8")
            if args.check:
                if not path.exists() or path.read_bytes() != content:
                    stale.append(path.name)
            else:
                path.write_bytes(content)
    if stale:
        print("Out of date; run python Tools\\export_string_table.py:", ", ".join(stale))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
