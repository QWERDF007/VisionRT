import hashlib
import json
import os
import shutil
from unittest.mock import patch

from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build_docs as docs


class DocumentationBuild(unittest.TestCase):
    def test_site_build_rebuild_and_offline_gates(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            platform = root / "platform"
            platform.mkdir()
            shutil.copy2(ROOT / "docs/manual/conf.py", platform / "conf.py")
            shutil.copytree(ROOT / "docs/manual/_static", platform / "_static")
            (platform / "index.md").write_text(
                "# 手册\n\n<!-- AUTO_TOOL_REFERENCE_TOCTREE -->\n", encoding="utf-8"
            )
            package = root / "package"
            (package / "tools").mkdir(parents=True)
            declaration = b'{"name_en":"test"}'
            (package / "tools/test.json").write_bytes(declaration)
            (package / "module_index.json").write_text(
                json.dumps({"tools": [{"tool_id": "test", "definition": "tools/test.json"}]})
            )
            row = dict(
                tool_id="test",
                name_zh="试验",
                category_slug="base",
                category_path="基础",
                doc_path="tool_reference/tools/test.md",
                declaration_sha256=hashlib.sha256(declaration).hexdigest(),
            )
            category = dict(slug="base", doc_path="tool_reference/categories/base.md", tool_ids=["test"])
            bundle = root / "bundle.zip"
            with zipfile.ZipFile(bundle, "w") as z:
                z.writestr(
                    "bundle_manifest.json",
                    json.dumps(dict(schema_version=1, tools=[row], categories=[category])),
                )
                z.writestr("tool_reference/index.md", "# 工具参考总览\n")
                z.writestr(category["doc_path"], "# 基础\n\n```{toctree}\n../tools/test\n```\n")
                z.writestr(row["doc_path"], "# 试验\n")
            site = root / "中文 空格 #1"
            with patch.dict(
                os.environ,
                {"PYTHONHOME": str(root / "absent"), "PYTHONPATH": "bad", "PYTHONNOUSERSITE": "1"},
            ):
                docs.build_docs(platform, bundle, site, version="1.0")
            self.assertEqual([], docs.verify_documentation_integrity(site, tools_package_dir=package))
            index_html = (site / "index.html").read_text(encoding="utf-8")
            self.assertIn("工具参考</span>", index_html)
            self.assertIn('href="tool_reference/categories/base.html"', index_html)
            (site / "obsolete.html").write_text("obsolete")
            with self.assertRaises(RuntimeError):
                docs.build_docs(platform, bundle, site, root / "missing-python", version="1.0")
            self.assertTrue((site / "obsolete.html").is_file())
            docs.build_docs(platform, bundle, site, version="1.0")
            self.assertFalse((site / "obsolete.html").exists())
            (site / "_sources").mkdir()
            (site / "bad.css").write_text('@import "https://example.invalid/style.css";')
            (site / "broken.html").write_text(
                '<a href="absent.html">1</a><a href="index.html#missing-anchor">2</a><img srcset="//example.invalid/img.png 1x">'
            )
            (package / "tools/test.json").write_bytes(b"{}")
            (site / "tool_reference/tools/test.html").unlink()
            errors = "\n".join(docs.verify_documentation_integrity(site, tools_package_dir=package))
            for issue in (
                "_sources",
                "absent.html",
                "missing-anchor",
                "style.css",
                "img.png",
                "工具页缺失",
                "声明不匹配",
            ):
                self.assertIn(issue, errors)

    def test_bundle_refuses_escaping_and_duplicate_paths(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for name in [
                "../escape.md",
                "tool_reference/../outside.md",
                "C:/tmp/a.md",
                "tool_reference\\evil.md",
                "tool_reference/index.md",
            ]:
                with zipfile.ZipFile(root / "case.zip", "w") as z:
                    z.writestr("tool_reference/index.md", "# 工具")
                    z.writestr(name, "invalid")
                with self.assertRaises((ValueError, RuntimeError)):
                    docs.extract_tools_docs_bundle(root / "case.zip", root / "stage")
            self.assertFalse((root / "escape.md").exists())


if __name__ == "__main__":
    unittest.main()
