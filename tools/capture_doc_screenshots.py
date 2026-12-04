"""驱动已安装的 VisionRT.exe 自动采集文档用实机运行截图。"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_VISIONTOOLS_ROOT = REPO_ROOT.parent / "VisionTools"
DEFAULT_INSTALL_DIR = Path("F:/tmp/VisionRT")
DEFAULT_PYTHON = Path("D:/Software/anaconda3/envs/py312/python.exe")


def _run_shot(
    exe: Path,
    output: Path,
    *,
    project: Path | None = None,
    select_node: str | None = None,
    run_once: bool = False,
    demo_flag: str | None = None,
    delay_ms: int = 1600,
) -> None:
    output.parent.mkdir(parents=True, exist_ok=True)
    cmd = [str(exe)]
    if project is not None:
        cmd.extend(["--project", str(project)])
    if select_node is not None:
        cmd.extend(["--select-node", select_node])
    if run_once:
        cmd.append("--run-once")
    if demo_flag:
        cmd.append(demo_flag)
    cmd.extend(["--screenshot-delay", str(delay_ms), "--screenshot", str(output)])
    print("capture:", output.name)
    res = subprocess.run(cmd, cwd=exe.parent, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if res.returncode != 0 or not output.is_file() or output.stat().st_size == 0:
        raise RuntimeError(f"截图失败 ({output.name}, code={res.returncode}): {res.stderr or res.stdout}")


def _set_temp_python(prefs_path: Path, python_exe: Path) -> bytes | None:
    original = prefs_path.read_bytes() if prefs_path.is_file() else None
    doc = json.loads(original.decode("utf-8")) if original else {}
    if not isinstance(doc, dict):
        doc = {}
    doc["schema_version"] = 1
    python_section = doc.get("python")
    if not isinstance(python_section, dict):
        python_section = {}
        doc["python"] = python_section
    python_section["executable"] = str(python_exe).replace("\\", "/")
    prefs_path.write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return original


def _restore_prefs(prefs_path: Path, original: bytes | None) -> None:
    if original is None:
        prefs_path.unlink(missing_ok=True)
    else:
        prefs_path.write_bytes(original)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--install-dir", type=Path, default=DEFAULT_INSTALL_DIR)
    parser.add_argument("--python-env", type=Path, default=DEFAULT_PYTHON)
    parser.add_argument("--visiontools-root", type=Path, default=DEFAULT_VISIONTOOLS_ROOT)
    args = parser.parse_args()

    install_dir = args.install_dir.resolve()
    exe = install_dir / "VisionRT.exe"
    if not exe.is_file():
        raise RuntimeError(f"未找到可执行文件：{exe}")

    ex_root = install_dir / "examples" / "综合示例"
    ex_multi = ex_root / "多分支视觉检测" / "多分支视觉检测.vrtapp"
    ex_cable = ex_root / "识别线缆颜色" / "识别线缆颜色.vrtapp"
    ex_ruler = ex_root / "变距尺子标定测量" / "变距尺子标定测量.vrtapp"
    ex_distorted = ex_root / "畸变标尺校正测量" / "畸变标尺校正测量.vrtapp"
    ex_pins = ex_root / "弯曲引脚检测" / "弯曲引脚检测.vrtapp"

    vrt_img = REPO_ROOT / "docs" / "manual" / "_images"
    vt_img = args.visiontools_root.resolve() / "docs" / "manual" / "tool_reference" / "_images"
    vrt_img.mkdir(parents=True, exist_ok=True)
    vt_img.mkdir(parents=True, exist_ok=True)

    prefs_path = install_dir / "ui-preferences.json"
    original_prefs = None
    if args.python_env.is_file():
        original_prefs = _set_temp_python(prefs_path, args.python_env)

    try:
        # 平台工作台与综合示例实机截图
        _run_shot(exe, vrt_img / "screenshot_workbench_overview.png", project=ex_cable, select_node="3", run_once=True)
        _run_shot(exe, vrt_img / "screenshot_library_canvas.png", project=ex_multi, select_node="2", run_once=True)
        _run_shot(exe, vrt_img / "screenshot_viewport_roi.png", project=ex_multi, select_node="5", run_once=True)
        _run_shot(exe, vrt_img / "screenshot_parameters_outputs.png", project=ex_pins, select_node="2", run_once=True)
        _run_shot(
            exe,
            vrt_img / "screenshot_training_view.png",
            project=ex_pins,
            select_node="4",
            demo_flag="--demo-training",
            delay_ms=1400,
        )
        _run_shot(exe, vrt_img / "screenshot_file_menu.png", demo_flag="--demo-file-menu", delay_ms=1200)
        _run_shot(exe, vrt_img / "screenshot_example_multi_branch.png", project=ex_multi, select_node="5", run_once=True)
        _run_shot(exe, vrt_img / "screenshot_example_cable_color.png", project=ex_cable, select_node="3", run_once=True)
        _run_shot(exe, vrt_img / "screenshot_example_ruler_calib.png", project=ex_ruler, select_node="3", run_once=True, delay_ms=2200)
        _run_shot(exe, vrt_img / "screenshot_example_distorted_ruler.png", project=ex_distorted, select_node="4", run_once=True, delay_ms=2200)
        _run_shot(exe, vrt_img / "screenshot_example_bent_pins.png", project=ex_pins, select_node="4", run_once=True, delay_ms=2200)

        # VisionTools 代表性工具运行效果截图
        _run_shot(exe, vt_img / "tool_read_image.png", project=ex_cable, select_node="1", run_once=True)
        _run_shot(exe, vt_img / "tool_adaptive_threshold.png", project=ex_multi, select_node="4", run_once=True)
        shutil.copyfile(vrt_img / "screenshot_viewport_roi.png", vt_img / "tool_measure_circle.png")
        shutil.copyfile(vrt_img / "screenshot_example_ruler_calib.png", vt_img / "tool_measure_row_spacing.png")
        _run_shot(
            exe,
            vt_img / "tool_calibrate_camera.png",
            project=ex_ruler,
            select_node="2",
            demo_flag="--demo-training",
            delay_ms=1400,
        )
        _run_shot(exe, vt_img / "tool_rectify_image.png", project=ex_distorted, select_node="3", run_once=True, delay_ms=2200)
        _run_shot(exe, vt_img / "tool_align_straight_border.png", project=ex_cable, select_node="2", run_once=True)
        shutil.copyfile(vrt_img / "screenshot_parameters_outputs.png", vt_img / "tool_align_matching.png")
        shutil.copyfile(vrt_img / "screenshot_example_cable_color.png", vt_img / "tool_recognize_color.png")
        shutil.copyfile(vrt_img / "screenshot_example_bent_pins.png", vt_img / "tool_check_presence.png")
    finally:
        if args.python_env.is_file():
            _restore_prefs(prefs_path, original_prefs)

    print("all screenshots captured successfully.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
