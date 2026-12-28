"""Run with python3 test/test_i18n_packing.py (standard library only).

The packed tables gen_i18n.py writes must read back as the text in the YAML files.
"""

import ast
import contextlib
import io
import re
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import gen_i18n


def read_tables(cpp):
    """Return {array name: bytes or list of ints}, as a compiler would build them."""
    tables = {}
    for name, body in re.findall(r"char (\w+)\[\] =\n(.*?);\nstatic_assert", cpp, re.S):
        tables[name] = b"".join(ast.literal_eval("b" + line.strip()) for line in body.splitlines())
    for name, body in re.findall(r"(ENGLISH_OFFSETS|TRANSLATIONS_\w+)\[\] = \{\n(.*?)\n\};", cpp, re.S):
        tables[name] = [int(n) for n in re.findall(r"\d+", body)]
    return tables


def text_at(blob, offset):
    return blob[offset : blob.index(b"\0", offset)].decode("utf-8")


class PackingTest(unittest.TestCase):
    def check(self, codes, names, keys, translations):
        with tempfile.TemporaryDirectory() as folder, contextlib.redirect_stdout(io.StringIO()):
            output = Path(folder) / "strings.cpp"
            gen_i18n.generate_strings_cpp(codes, names, keys, translations, str(output))
            tables = read_tables(output.read_text(encoding="utf-8"))
        for lang, code in enumerate(codes):
            numbers = tables.get(f"TRANSLATIONS_{code}", [])
            ids, offsets = numbers[::2], numbers[1::2]
            self.assertEqual(ids, sorted(set(ids)), "I18n::get does a binary search")
            own = dict(zip(ids, offsets))
            for i, key in enumerate(keys):
                if i in own:
                    text = text_at(tables[f"TEXT_{code}"], own[i])
                else:
                    text = text_at(tables["ENGLISH_TEXT"], tables["ENGLISH_OFFSETS"][i])
                self.assertEqual(text, translations[key][lang], f"{code} {key}")

    def test_escapes_and_shared_endings(self):
        rows = [("n", "n"), ("a\\n", "ä\\"), ("b\nc", "\\"), ("c", "1c"), ('say "é1"', "x\n"), ('"', '"'), ("", "")]
        keys = [f"STR_{i}" for i in range(len(rows))]
        self.check(["EN", "DE"], ["English", "Deutsch"], keys, dict(zip(keys, rows)))

    def test_all_translations(self):
        with contextlib.redirect_stdout(io.StringIO()):
            loaded = gen_i18n.load_translations(str(ROOT / "lib/I18n/translations"))
        self.check(*loaded)

    def test_too_much_text_is_an_error(self):
        with self.assertRaises(ValueError):
            gen_i18n.pack_strings("EN", [f"{i:05}" + "x" * 60 for i in range(1000)])


if __name__ == "__main__":
    unittest.main()
