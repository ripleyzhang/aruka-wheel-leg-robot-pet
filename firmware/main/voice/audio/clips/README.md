# VOC-04 prerecorded dialogue

No usable voice recordings are currently included. All nine WAVs below are
optional at build time. Missing clips are logged, completed as failed playback,
and do not disable recognition. No beep substitutes for spoken dialogue.
Local Requests remain testable through the serial log when clips are missing.

| Filename | Intended phrase |
| --- | --- |
| ask.wav | Can you do something for me? |
| thanks.wav | Thank you! |
| next.wav | Can you do one more thing for me? |
| last.wav | Just one more! |
| reminder.wav | Can you do it later? |
| repeat.wav | Here's your next request! |
| wish_ready.wav | I can grant your wish now. |
| wish_granted.wav | Your wish has been granted. |
| satisfied.wav | Thank you! |

Required encoding: RIFF/WAVE, integer PCM format 1, mono, 16000 Hz,
16-bit signed little-endian samples; byte rate 32000, block alignment 2.
Use short recordings with minimal leading/trailing silence and no clipping.
The player walks RIFF chunks (including padded metadata) and sends only data
samples to the Codec. Floating point, compressed, stereo, empty, truncated,
and other-rate files are rejected.

To create **neutral placeholder speech**, on an unrestricted macOS host with
an already installed English voice, from the repository root:

```sh
python3 firmware/tools/generate_placeholder_clips.py --voice Samantha
```

This uses only local `say` and `afconvert`, validates all clips before copying
any into this directory, and labels them in PLACEHOLDERS.txt. It does not mimic
Alluka or Nanika. On the implementation host, `say` returned no audio samples;
the generator correctly rejected the result and installed no assets.

To convert your own recording locally on macOS:

```sh
afconvert -f WAVE -d LEI16@16000 -c 1 recorded_ask.aiff ask.wav
```

Or, with an already installed FFmpeg:

```sh
ffmpeg -i recorded_ask.wav -ac 1 -ar 16000 -c:a pcm_s16le ask.wav
```

Copy each converted file here using the exact filename, then run
`idf.py -C firmware reconfigure build` in the ESP-IDF environment. CMake embeds
only files that exist during configuration; reconfigure after adding/removing
clips. Present assets use strong linker references so embedded objects are
retained. Audio consumes 32000 bytes per second plus WAV headers, directly
from flash rather than a whole-clip RAM allocation. Check application size
again after adding recordings; the factory application partition is 8 MiB.
