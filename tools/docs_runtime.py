import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def sanitized_python_env():
    return {
        k: v
        for k, v in os.environ.items()
        if k.upper() not in {"PYTHONHOME", "PYTHONPATH", "PYTHONNOUSERSITE"}
    }


def resolve_docs_python(explicit=None):
    selected = explicit if explicit is not None else os.environ.get("VISIONRT_DOCS_PYTHON")
    candidates = (
        [selected]
        if selected is not None
        else [sys.executable, shutil.which("python"), shutil.which("python3")]
    )
    for candidate in dict.fromkeys(candidates):
        if candidate:
            try:
                probe = subprocess.run(
                    [str(candidate), "-B", "-c", "import sphinx,myst_parser,furo,jieba"],
                    env=sanitized_python_env(),
                    capture_output=True,
                )
                if probe.returncode == 0:
                    return Path(shutil.which(str(candidate)) or candidate).resolve()
            except OSError:
                pass
    raise RuntimeError(f"文档 Python 不可用：{selected or candidates}。请在所选环境安装 docs/requirements.txt。")


def compile_html(source, target, python_exe, cache):
    subprocess.run(
        [
            str(resolve_docs_python(python_exe)),
            "-B",
            "-m",
            "sphinx",
            "-q",
            "-b",
            "html",
            "-W",
            "--keep-going",
            "-d",
            str(cache),
            str(source),
            str(target),
        ],
        env=sanitized_python_env(),
        check=True,
    )
    (target / ".buildinfo").unlink(missing_ok=True)


def publish_html(output, builder):
    output = Path(output).absolute()
    if output.is_symlink() or (
        output.exists()
        and (
            not output.is_dir()
            or (any(output.iterdir()) and not (output / ".documentation-output").is_file())
        )
    ):
        raise RuntimeError(f"输出目录不属于文档构建器：{output}")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".manual-", dir=output.parent) as temp:
        work = Path(temp)
        site = work / "html"
        builder(work, site)
        (site / ".documentation-output").touch()
        old = work / "previous"
        if output.exists():
            output.rename(old)
        try:
            site.rename(output)
        except OSError:
            if old.exists():
                old.rename(output)
            raise
    return output
