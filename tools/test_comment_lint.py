#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

import importlib.util
import tempfile
import unittest
from pathlib import Path

SPEC = importlib.util.spec_from_file_location(
    "comment_lint", Path(__file__).resolve().parent / "comment-lint.py"
)
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


class ScanTests(unittest.TestCase):
    def test_c_like_ignores_strings(self):
        text = 'int a; // one\nconst char* s = "// not";\n/* two\nlines */\n'
        comments = MODULE.scan_c_like(text)
        self.assertEqual([comment.text for comment in comments], ["// one", "/* two\nlines */"])
        self.assertEqual(comments[1].start_line, 3)
        self.assertEqual(comments[1].end_line, 4)

    def test_c_like_ignores_raw_strings(self):
        text = 'auto s = R"(// not\n/* not */)"; // yes\n'
        comments = MODULE.scan_c_like(text)
        self.assertEqual([comment.text for comment in comments], ["// yes"])

    def test_exemptions(self):
        self.assertTrue(MODULE.is_exempt("// SPDX-License-Identifier: GPL-3.0-or-later"))
        self.assertTrue(MODULE.is_exempt("// clang-format off"))
        self.assertTrue(MODULE.is_exempt("# shellcheck disable=SC2086"))
        self.assertFalse(MODULE.is_exempt("// explains the next line"))

    def test_comment_lines_exclude_exempt_and_strings(self):
        text = '// SPDX-License-Identifier: GPL-3.0-or-later\nconst char* s = "// text"; // real\n'
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "sample.cpp"
            path.write_text(text, encoding="utf-8")
            _, active, comment_lines, exempt = MODULE.analyze_file(path)
        self.assertEqual(len(active), 1)
        self.assertEqual(comment_lines, {2})
        self.assertEqual(exempt, {1})


class RatchetTests(unittest.TestCase):
    def test_increase_is_a_violation(self):
        violations, stale = MODULE.report_differences({"a": 2}, {"a": 1})
        self.assertEqual(violations, [("a", 1, 2)])
        self.assertEqual(stale, [])

    def test_decrease_is_stale(self):
        violations, stale = MODULE.report_differences({"a": 1}, {"a": 2})
        self.assertEqual(violations, [])
        self.assertEqual(stale, [("a", 2, 1)])


if __name__ == "__main__":
    unittest.main()
