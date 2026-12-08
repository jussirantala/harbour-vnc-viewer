"""Static sanity checks that need neither Qt nor a compiler (run by the pre-commit hook).

QML: brackets balance, only ES5 JavaScript (Qt 5.6 on Sailfish OS has no let/const/arrow
functions/template strings), and every page loaded by URL exists.
Packaging: the desktop file's Sailjail names match main.cpp, the spec has a sane version.
"""

import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
QML_FILES = sorted((ROOT / "qml").rglob("*.qml"))


def strip_strings_and_comments(text):
    """Returns the code with string literals and comments replaced by spaces."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            end = text.find("\n", i)
            end = n if end < 0 else end
            out.append(" " * (end - i))
            i = end
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append(re.sub(r"[^\n]", " ", text[i:end]))
            i = end
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                if text[j] == "\n":
                    raise ValueError("unterminated string at offset %d" % i)
                j += 2 if text[j] == "\\" else 1
            out.append(" " * (j + 1 - i))
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


class Qml(unittest.TestCase):
    def test_files_found(self):
        self.assertGreater(len(QML_FILES), 0)

    def test_brackets_balance(self):
        pairs = {")": "(", "]": "[", "}": "{"}
        for path in QML_FILES:
            code = strip_strings_and_comments(path.read_text())
            stack = []
            for line_no, line in enumerate(code.split("\n"), 1):
                for c in line:
                    if c in "([{":
                        stack.append((c, line_no))
                    elif c in pairs:
                        self.assertTrue(stack and stack[-1][0] == pairs[c],
                                        "%s:%d: unbalanced %s" % (path.relative_to(ROOT), line_no, c))
                        stack.pop()
            self.assertEqual(stack, [], "%s: unclosed brackets" % path.relative_to(ROOT))

    def test_es5_only(self):
        es6 = re.compile(r"\blet\s+\w|\bconst\s+\w|=>|`|\bclass\s+\w+\s*\{|\.\.\.\w")
        for path in QML_FILES:
            code = strip_strings_and_comments(path.read_text())
            for line_no, line in enumerate(code.split("\n"), 1):
                self.assertIsNone(es6.search(line), "%s:%d: not ES5: %s"
                                  % (path.relative_to(ROOT), line_no, line.strip()))

    def test_imports_first(self):
        for path in QML_FILES:
            first = path.read_text().lstrip().split("\n", 1)[0]
            self.assertTrue(first.startswith("import "), "%s: should start with imports" % path.name)

    def test_resolved_urls_exist(self):
        for path in QML_FILES:
            for name in re.findall(r'Qt\.resolvedUrl\("([^"]+)"\)', path.read_text()):
                self.assertTrue((path.parent / name).is_file(),
                                "%s refers to missing %s" % (path.relative_to(ROOT), name))


class Packaging(unittest.TestCase):
    def test_sailjail_names_match_main(self):
        desktop = (ROOT / "harbour-vnc-viewer.desktop").read_text()
        main = (ROOT / "src" / "main.cpp").read_text()
        org = re.search(r"^OrganizationName=(.+)$", desktop, re.M).group(1).strip()
        app = re.search(r"^ApplicationName=(.+)$", desktop, re.M).group(1).strip()
        self.assertIn('setOrganizationName(QStringLiteral("%s"))' % org, main)
        self.assertIn('setApplicationName(QStringLiteral("%s"))' % app, main)
        self.assertIn("Exec=harbour-vnc-viewer", desktop)
        self.assertIn("Permissions=Internet", desktop)

    def test_spec_version(self):
        spec = (ROOT / "rpm" / "harbour-vnc-viewer.spec").read_text()
        version = re.search(r"^Version:\s*(\S+)$", spec, re.M).group(1)
        self.assertRegex(version, r"^\d+\.\d+\.\d+$")
        self.assertRegex(spec, r"(?m)^Name:\s*harbour-vnc-viewer$")

    def test_sources_listed_in_pro(self):
        pro = (ROOT / "harbour-vnc-viewer.pro").read_text()
        for path in sorted((ROOT / "src").iterdir()):
            self.assertIn("src/" + path.name, pro, "%s missing from harbour-vnc-viewer.pro" % path.name)


if __name__ == "__main__":
    unittest.main()
