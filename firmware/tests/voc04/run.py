#!/usr/bin/env python3
"""Deterministic host checks of real C sources with mocked FreeRTOS/Codec/LVGL."""
import subprocess
import tempfile
from pathlib import Path
root = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix="aruka-voc04-tests-") as folder:
    for source, defines, name in [
        ("behavior_test.c", [], "behavior"),
        ("behavior_test.c", ["-DTEST_BACKEND_MODE=1"], "backend"),
        ("audio_test.c", [], "audio"),
        ("audio_test.c", ["-DTEST_WITH_ASSET=1"], "audio-present-and-write-error"),
    ]:
        binary = Path(folder) / name
        subprocess.run(["cc", "-std=gnu11", "-I", str(root / "stubs"),
                        "-I", str(root.parents[1] / "main"), *defines,
                        str(root / source), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
