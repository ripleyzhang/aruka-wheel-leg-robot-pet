#!/usr/bin/env python3
"""Deterministic host checks of real C sources with mocked FreeRTOS/Codec/LVGL."""
import subprocess
import tempfile
from pathlib import Path
root = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix="aruka-voc04-tests-") as folder:
    for source, defines, name in [
        ("audio_test.c", [], "audio-missing"),
        ("audio_test.c", ["-DTEST_WITH_ASSET=1"], "audio-present"),
        ("audio_test.c", ["-DTEST_WITH_ASSET=1", "-DTEST_WRITE_FAILURE=1"], "audio-write-error"),
    ]:
        binary = Path(folder) / name
        subprocess.run(["cc", "-std=gnu11", "-I", str(root / "stubs"),
                        "-I", str(root.parents[1] / "main"), *defines,
                        str(root / source), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)

subprocess.run(["python3", str(root.parent / "voice_api/run.py")], check=True)
