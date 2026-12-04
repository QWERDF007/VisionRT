"""装配平台手册与工具文档源包并验证离线发行内容。"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile

from dependency_utils import project_version
from docs_integrity import verify_site_files
from docs_runtime import compile_html, publish_html, sanitized_python_env

ROOT = Path(__file__).resolve().parents[1]
CONTRACT = json.loads((ROOT / "config/doc_contract.json").read_text(encoding="utf-8"))
DOC_DIR_NAME = CONTRACT["doc_dir_name"]
DOC_ENTRY_FILE = CONTRACT["doc_entry_file"]
TOOL_DOC_URL_PATTERN = CONTRACT["tool_doc_url_pattern"]
MANIFEST = "doc_manifest.json"


def extract_tools_docs_bundle(tools_docs, target_dir):
    source = Path(tools_docs).resolve()
    if source.is_dir():
        exporter = source / "tools/build_docs.py"
        if not exporter.is_file() or not (source / "tools/package_catalog.json").is_file():
            raise ValueError(f"不是 VisionTools 源码目录：{source}")
        with tempfile.TemporaryDirectory() as temp:
            bundle = Path(temp) / "tools.docs.zip"
            subprocess.run(
                [sys.executable, "-B", str(exporter), "--export-bundle", str(bundle)],
                cwd=source,
                env=sanitized_python_env(),
                check=True,
            )
            return extract_tools_docs_bundle(bundle, target_dir)
    with zipfile.ZipFile(source) as archive:
        names = set()
        for member in archive.infolist():
            name = member.filename
            p = PurePosixPath(name)
            if (
                str(p) != name
                or "\\" in name
                or ":" in name
                or p.is_absolute()
                or ".." in p.parts
                or stat.S_ISLNK(member.external_attr >> 16)
                or name.casefold() in names
            ):
                raise ValueError(f"文档包条目不合法或重复：{name}")
            names.add(name.casefold())
        if "bundle_manifest.json" not in archive.namelist():
            raise ValueError("文档源包缺少 bundle_manifest.json")
        manifest = json.loads(archive.read("bundle_manifest.json"))
        if manifest.get("schema_version") != 1:
            raise ValueError("不支持的文档源包版本")
        allowed = {"bundle_manifest.json", "tool_reference/index.md"}
        members = {}
        for row in manifest["tools"]:
            ident = row["tool_id"]
            expected = f"tool_reference/tools/{ident}.md"
            if (
                not re.fullmatch(r"[\w-]+(?:\.[\w-]+)*", ident)
                or expected.casefold() in {n.casefold() for n in allowed}
                or row["doc_path"] != expected
                or not re.fullmatch("[0-9a-f]{64}", row["declaration_sha256"])
            ):
                raise ValueError(f"工具文档路径或摘要无效：{ident}")
            allowed.add(expected)
            members[ident] = row["category_slug"]
        classified = {}
        for row in manifest["categories"]:
            slug = row["slug"]
            expected = f"tool_reference/categories/{slug}.md"
            if not re.fullmatch("[a-z0-9_]+", slug) or row["doc_path"] != expected or expected in allowed:
                raise ValueError(f"分类文档无效：{slug}")
            allowed.add(expected)
            for ident in row["tool_ids"]:
                if ident in classified:
                    raise ValueError(f"重复工具分类：{ident}")
                classified[ident] = slug
        if classified != members:
            raise ValueError("工具分类和清单不一致")
        packaged = set(archive.namelist())
        images = {
            n
            for n in packaged
            if n.startswith("tool_reference/_images/")
            and PurePosixPath(n).suffix.lower() in {".png", ".svg"}
        }
        if packaged != allowed | images:
            raise ValueError(f"源包文件与清单不匹配：{sorted(packaged ^ (allowed | images))}")
        if (target_dir / "tool_reference").exists():
            raise ValueError("平台源目录不可包含工具参考副本")
        for name in sorted(packaged - {"bundle_manifest.json"}):
            out = target_dir / name
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(archive.read(name))
        return manifest


def compare_package(tools: dict, index: dict, read_file) -> list[str]:
    expected = {t["tool_id"]: t["definition"] for t in index["tools"]}
    errors = [f"工具与手册清单不一致：{sorted(set(expected)^set(tools))}"] if expected.keys() != tools.keys() else []
    for ident in expected.keys() & tools.keys():
        relative = expected[ident]
        p = PurePosixPath(relative)
        if not p.is_relative_to("tools") or ".." in p.parts or ":" in relative or "\\" in relative:
            errors.append(f"{ident} 声明路径无效：{relative}")
        elif hashlib.sha256(read_file(relative)).hexdigest() != tools[ident]["declaration_sha256"]:
            errors.append(f"{ident} 的手册与工具声明不匹配")
    return errors


def verify_documentation_integrity(
    doc_dir, *, tools_package_dir=None, expected_tool_ids=None, owned_files=None
):
    errors = verify_site_files(doc_dir, DOC_ENTRY_FILE, owned_files)
    try:
        m = json.loads((doc_dir / MANIFEST).read_text(encoding="utf-8"))
        if (
            m["schema_version"] != 1
            or m["entry"] != DOC_ENTRY_FILE
            or m["tool_doc_url_pattern"] != TOOL_DOC_URL_PATTERN
        ):
            errors.append("离线站点清单与路径契约不一致")
        for ident, row in m["tools"].items():
            if not re.fullmatch(r"[\w-]+(?:\.[\w-]+)*", ident) or row["url"] != TOOL_DOC_URL_PATTERN.format(
                tool_id=ident
            ):
                errors.append(f"{ident} 工具页 URL 无效")
            elif not (doc_dir / row["url"]).is_file() or not (doc_dir / row["url"]).stat().st_size:
                errors.append(f"{ident} 工具页缺失或为空")
        if expected_tool_ids is not None and m["tools"].keys() != expected_tool_ids:
            errors.append("工具页面集合与源包不一致")
        if tools_package_dir is not None:
            index = json.loads((tools_package_dir / "module_index.json").read_text(encoding="utf-8"))
            errors.extend(
                compare_package(m["tools"], index, lambda rel: (tools_package_dir / rel).read_bytes())
            )
    except (ValueError, OSError, KeyError, TypeError) as e:
        errors.append(str(e))
    return errors


def build_docs(platform_source_dir, tools_docs, output_dir, python_exe=None, version=None):
    if version is None:
        version = project_version()

    def build(work, site):
        stage = work / "source"
        shutil.copytree(platform_source_dir, stage)
        source = extract_tools_docs_bundle(tools_docs, stage)
        root_index = stage / "index.md"
        marker = "<!-- AUTO_TOOL_REFERENCE_TOCTREE -->"
        if root_index.is_file():
            index_text = root_index.read_text(encoding="utf-8")
            if marker in index_text:
                paths = [
                    "tool_reference/index",
                    *(f"tool_reference/categories/{c['slug']}" for c in source["categories"]),
                ]
                block = "```{toctree}\n:maxdepth: 2\n:hidden:\n:caption: 工具参考\n\n" + "\n".join(paths) + "\n```"
                root_index.write_text(index_text.replace(marker, block), encoding="utf-8")
        compile_html(stage, site, python_exe, work / "cache")
        tools = {
            r["tool_id"]: {
                k: r[k] for k in ("name_zh", "category_slug", "category_path", "declaration_sha256")
            }
            | {"url": TOOL_DOC_URL_PATTERN.format(tool_id=r["tool_id"])}
            for r in source["tools"]
        }
        manifest = dict(
            schema_version=1,
            product="VisionRT",
            version=version,
            entry=DOC_ENTRY_FILE,
            search_page="search.html",
            tool_doc_url_pattern=TOOL_DOC_URL_PATTERN,
            tools=tools,
        )
        (site / MANIFEST).write_text(
            json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
        )
        errors = verify_documentation_integrity(site, expected_tool_ids=set(tools))
        if errors:
            raise ValueError("\n".join(errors))

    return publish_html(output_dir, build)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--platform-source", type=Path, default=ROOT / "docs/manual")
    p.add_argument("--output", type=Path, default=ROOT / "build/bin" / DOC_DIR_NAME)
    mode = p.add_mutually_exclusive_group(required=True)
    mode.add_argument("--tools-docs", type=Path)
    mode.add_argument("--check-only", type=Path)
    p.add_argument("--tools-package", type=Path)
    p.add_argument("--python")
    args = p.parse_args()
    try:
        if args.check_only:
            problems = verify_documentation_integrity(args.check_only, tools_package_dir=args.tools_package)
            if problems:
                raise ValueError("\n".join(problems))
        else:
            build_docs(args.platform_source, args.tools_docs, args.output, args.python)
    except (
        OSError,
        ValueError,
        KeyError,
        RuntimeError,
        zipfile.BadZipFile,
        subprocess.CalledProcessError,
    ) as error:
        p.exit(1, str(error) + "\n")
