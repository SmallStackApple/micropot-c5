from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import check_docs  # noqa: E402


class DocumentationCheckTests(unittest.TestCase):
    def test_resolves_links_and_ignores_external_urls_and_code_fences(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            guide = root / "guide.md"
            guide.write_text("# 指南\n\n## 使用说明\n", encoding="utf-8")
            readme = root / "README.md"
            readme.write_text(
                "# 项目\n\n[指南](guide.md#指南) [外链](https://example.com/a.md)\n\n"
                "```md\n[代码示例](missing.md)\n```\n",
                encoding="utf-8",
            )
            with patch.object(check_docs, "ROOT", root):
                self.assertEqual(check_docs.validate([readme.resolve()]), [])

    def test_reports_missing_files_and_heading_anchors(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "guide.md").write_text("# 指南\n", encoding="utf-8")
            readme = root / "README.md"
            readme.write_text("[错误锚点](guide.md#不存在) [缺失文件](absent.md)\n", encoding="utf-8")
            with patch.object(check_docs, "ROOT", root):
                errors = check_docs.validate([readme.resolve()])
            self.assertEqual(len(errors), 2)
            self.assertTrue(any("missing anchor" in error for error in errors))
            self.assertTrue(any("missing target" in error for error in errors))


if __name__ == "__main__":
    unittest.main()
