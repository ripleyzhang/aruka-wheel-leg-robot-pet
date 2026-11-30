#!/usr/bin/env python3
"""Generate neutral OFFLINE macOS speech placeholders; never character recordings.

Requires an installed English macOS voice, say, and afconvert. No downloads.
Refuses empty speech output (some sandboxed hosts return success but no samples).
"""
import argparse
import shutil
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

PHRASES = {
    "ask": "Can you do something for me?",
    "thanks": "Thank you!",
    "next": "Can you do one more thing for me?",
    "last": "Just one more!",
    "reminder": "Can you do it later?",
    "repeat": "Here's your next request!",
    "wish_ready": "I can grant your wish now.",
    "wish_granted": "Your wish has been granted.",
    "satisfied": "Thank you!",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--voice", default="Samantha", help="Already installed English voice")
    parser.add_argument("--output", type=Path,
                        default=Path(__file__).resolve().parents[1] / "main/voice/audio/clips")
    args = parser.parse_args()
    if not shutil.which("say") or not shutil.which("afconvert"):
        parser.error("macOS say and afconvert must be installed; record PCM WAVs instead")
    with tempfile.TemporaryDirectory(prefix="aruka-placeholder-") as folder:
        stage = Path(folder)
        for name, phrase in PHRASES.items():
            source, target = stage / f"{name}.aiff", stage / f"{name}.wav"
            subprocess.run(["say", "-v", args.voice, "-r", "165", "-o", str(source), phrase], check=True)
            subprocess.run(["afconvert", "-f", "WAVE", "-d", "LEI16@16000", "-c", "1",
                            str(source), str(target)], check=True)
            with wave.open(str(target), "rb") as wav:
                if (wav.getnchannels(), wav.getsampwidth(), wav.getframerate(), wav.getcomptype()) != (1, 2, 16000, "NONE"):
                    raise RuntimeError(f"Unsupported generated format: {name}")
                if wav.getnframes() < 1600:
                    raise RuntimeError(f"No usable offline speech for {name}; no assets installed")
        args.output.mkdir(parents=True, exist_ok=True)
        for name in PHRASES:
            shutil.copyfile(stage / f"{name}.wav", args.output / f"{name}.wav")
        (args.output / "PLACEHOLDERS.txt").write_text(
            f"Neutral offline macOS {args.voice} TTS placeholders, 165 words/min.\n"
            "Not character recordings. Mono PCM16 LE WAV, 16000 Hz.\n")
    print(f"Generated nine neutral placeholder clips in {args.output}")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, subprocess.CalledProcessError) as error:
        sys.exit(f"Placeholder generation failed: {error}")
