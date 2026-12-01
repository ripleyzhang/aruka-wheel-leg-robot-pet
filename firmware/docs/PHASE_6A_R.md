# Phase 6A-R — Memory-Aware Mode Lifecycle

> Historical report. The active Voice behavior and acceptance requirements are in [Phase 6E-1-R](../../docs/PHASE_6E_1_R_REPORT.md).


## Implemented

- Boot stays lightweight: networking, display/touch, behavior event queue, and
  Mode Manager start without allocating ESP-SR models or microphone capture.
- The Mode Manager owns BOOT, IDLE, ACTIVATING, VOICE_ACTIVE, AUDIO_ONLY,
  VISION_ACTIVE, and RELEASING. It returns through RELEASING to IDLE before
  another active mode can start. A cleanup timeout holds RELEASING to prevent
  overlapping voice/audio resources.
- Touch starts the voice session; WakeNet is disabled. AFE/VAD and MultiNet are
  initialized on demand, voice task stacks prefer PSRAM, and the voice session
  stops after 30 seconds without speech/command activity. Session shutdown
  closes capture, waits for feed/detect tasks, and releases MultiNet, AFE,
  speech-model, microphone, and event-group allocations.
- The serialized network worker polls device commands every five seconds. It
  acknowledges `TASK_REMINDER`, sends a reminder event to the Mode Manager,
  reports the result, and stores the last accepted reminder ID in NVS.
- Reminders enter AUDIO_ONLY and use the embedded 16 kHz PCM WAV chime without
  starting speech recognition. A reminder first sends any active mode through
  cleanup and IDLE.
- Explore performs one bounded on-screen listening expression and returns to
  IDLE after 1.5 seconds. The repository has no camera/vision processing mode;
  this is a placeholder response for that bounded action, not image analysis.

## Hardware verification

Build with ESP-IDF 5.5:

```sh
source ~/esp/esp-idf/export.sh
idf.py build
```

The current build completed successfully. Manual board checks remain:

1. Confirm boot reports IDLE without AFE/WakeNet/MultiNet allocation.
2. Tap the screen and confirm the voice session starts without a wake word.
3. Speak supported commands continuously; confirm speech re-arms after each
   response and the session exits after 30 seconds of silence.
4. Queue a task reminder during Explore; confirm Explore cleans up first, then
   the chime plays and the manager returns to IDLE.
5. Repeat voice start/stop and monitor free internal RAM/PSRAM for leaks or
   overlap.

The sandbox could build but could not open `/dev/cu.usbmodem14101`; flash and
hardware behavior have not been verified here. Sensor sampling and hourly
telemetry are not implemented in this phase.
