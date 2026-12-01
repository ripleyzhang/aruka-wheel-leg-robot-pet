#!/usr/bin/env python3
"""Run the firmware Voice API worker logic against scripted HTTP exchanges."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parent
firmware = root.parents[1]
cjson = firmware / "managed_components/espressif__cjson/cJSON"
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "voice-api-test"
    subprocess.run([
        "cc", "-std=gnu11", "-I", str(root),
        "-I", str(root.parent / "voc04/stubs"), "-I", str(firmware / "main"),
        "-I", str(cjson), str(root / "test.c"),
        str(firmware / "main/network/voice_api.c"), str(cjson / "cJSON.c"),
        "-o", str(binary),
    ], check=True)
    subprocess.run([str(binary)], check=True)
    behavior = Path(tmp) / "voice-behavior-test"
    subprocess.run([
        "cc", "-std=gnu11", "-I", str(root.parent / "voc04/stubs"),
        "-I", str(firmware / "main"), str(root / "behavior_test.c"), "-o", str(behavior),
    ], check=True)
    subprocess.run([str(behavior)], check=True)
    recognition = Path(tmp) / "voice-recognition-test"
    subprocess.run([
        "cc", "-std=gnu11", "-I", str(firmware / "main"),
        str(root / "recognition_test.c"), "-o", str(recognition),
    ], check=True)
    subprocess.run([str(recognition)], check=True)
