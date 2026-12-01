# VOC-04 implementation and owner verification

> Historical report. The active Voice behavior and acceptance requirements are in [Phase 6E-1-R](../../docs/PHASE_6E_1_R_REPORT.md).


VOC-04 retains the existing BSP, microphone format, AFE/WakeNet setup, MultiNet6
English model, Event Queue, Wish states and EXP-03 rendering. Expression is
unchanged. Voice reports intents, Behavior owns confirmed task records and
selects faces, and Audio Player alone writes spoken PCM to the speaker.

## Files

Created: `main/voice/audio/audio_player.{h,c}`,
`main/voice/audio/clips/README.md`, `main/Kconfig.projbuild`,
`tools/generate_placeholder_clips.py`, `tests/voc04/` host tests/stubs, and this
report. Modified: `main/voice/voice.{h,c}`, `main/behavior/behavior.{h,c}`,
`main/firmware.c`, `main/CMakeLists.txt`. No new component dependencies or
partition changes are required. EXP-03 and the legacy INT-02 mock remain.

## Configuration and startup

`CONFIG_ARUKA_VOC04_LOCAL_SIMULATION` defaults to enabled for this offline demo.
Disable it in menuconfig before INT-03 authoritative task synchronization:
voice intents then cannot confirm tasks or claim rewards locally, and startup
does not automatically start a cycle. Confirmed-ID and reward-confirmed events
remain available. Progress is volatile and resets on restart.

`CONFIG_ARUKA_VOC04_COMPLETION_COOLDOWN_MS` defaults to 1500 (range 500–10000).
It begins when a Request is armed after its presentation, not at recognition.
`INT02_MOCK_TEST` remains 0; explicitly enabling it suppresses normal Voice and
the VOC-04 startup cycle, retaining the old automatic queue test.

Startup: Expression → Behavior → speaker/playback queue → microphone/AFE and
MultiNet registration → readiness signals from feed/detect tasks → one local
CYCLE_START. There is no fixed-delay startup approximation. Speaker failure is
logged and Voice still starts; playback failures return completion results.

The BSP speaker initializer and microphone initializer reuse the same BSP I2S
data interface. They run sequentially before capture begins. Both devices use
mono PCM16 at 16000 Hz; speaker volume is 60. The ES8311 driver owns amplifier
control. No second I2S driver or per-clip Codec reconfiguration is introduced.

## Commands

Wake phrase remains **Hi ESP**. Registration uses the installed ESP-SR 2.6.2
`esp_mn_commands_alloc/clear/add/update` APIs. The update result is an error-list
pointer. Model registration is performed on the device, not verified by host
compilation. The exact final phrases are printed as `Registered command N: ...`.

| ID | Registered phrase | Behavior intent |
| --- | --- | --- |
| 1 | COMPLETE TASK | TASK_COMPLETION_REQUESTED |
| 2 | NEXT TASK | NEXT_TASK_REQUESTED |
| 3 | NOT NOW | REMIND_LATER_REQUESTED |
| 4 | GRANT WISH | REWARD_CLAIM_REQUESTED |
| 5 | THANKS | PRAISE_RECEIVED |

Rejected phrases are logged individually. The player never guesses successful
recognition or task completion. Legacy emotion event values remain for source
compatibility, but no emotion phrases are actively registered.

## Playback and recognition synchronization

`aruka_audio_play()` is non-blocking. Behavior uses
`aruka_audio_play_sequence(clips, count, token)` for atomic ordered batches of
one or two clips. A dedicated task services a bounded two-entry batch queue.
Queue overflow returns ESP_ERR_TIMEOUT and logs the rejected token. Behavior
has only one batch outstanding; newer state-driven prompts coalesce into one
latest deferred batch, replacing obsolete deferred prompts.

A pending counter gates recognition *before* a batch enters the worker. A
monotonic audio generation also catches very short or failed playback between
AFE fetches. Capture and AFE feed continue uninterrupted; the detect task drains
and discards recognition while pending output exists and during a 400 ms
DMA/echo guard. MultiNet is cleaned and WakeNet re-enabled on resumption. This
is half duplex; input during speech is intentionally ignored. The existing M
input has no configured speaker reference; echo cancellation is not assumed.

All success/error paths complete the batch and release the recognition gate.
Behavior polls a separate completion mailbox at most 50 ms after queue activity
(or every 50 ms while idle), so a full Behavior Event Queue cannot lose an audio
completion. Tokens must match the outstanding batch. A new batch cannot be
submitted by Behavior until its predecessor completes; stale tokens cannot arm
a different Request or end a later cycle. Token-zero fire-and-forget playback
does not overwrite the completion mailbox. Nonzero tokens are reserved for the
single Behavior completion consumer.

Praise keeps Wish=GRANTED and Nanika visible while SATISFIED plays; only its
matching completion returns the cycle to NONE/Alluka. Failed or missing clips
also complete and allow recovery, rather than leaving the robot speaking forever.

## Request advancement and accidental completions

Behavior selects the first unfinished task ID as the single active Request.
A Request is disarmed while its prompt/acknowledgement is pending. On matching
completion it is armed and logged, and the cooldown starts. If speech is
missing, the explicitly logged Request is the local demo presentation.

Voice numbers wake sessions and emits at most one intent per session. Behavior
consumes that session before acting, checks the session's captured slot and
presentation revision, rejects replayed wake sessions, and rejects completion
while audio is pending, before arming, during cooldown, or outside REQUESTING.
Accepted local completion disarms the slot and passes its ID through the same
confirmed-task handler used by `aruka_behavior_post_task_confirmed(id)`.
Per-ID deduplication remains intact. Only prompt completion arms the next slot.

Tasks 1 and 2 play THANKS then NEXT/LAST respectively. Task 3 immediately changes
to Nanika WISH_READY and plays WISH_READY. Reward claim is accepted only from
READY, using the existing reward-confirmed transition; duplicate claims cannot
grant twice. Repeat and postpone do not change progress. Postpone explicitly
logs that no future reminder was scheduled.

This is local acceptance, not task verification. A fresh intentional second
utterance after a new wake, re-arming and cooldown cannot be distinguished
perfectly from a false positive. INT-03 must replace acceptance with authoritative
backend task IDs or an explicit confirmation flow. No durable progress, actual
reward fulfillment or reminder scheduler is claimed.

## Audio assets

All nine clips are currently missing. **No spoken phrase is yet testable from
the checked-in assets.** The macOS offline synthesis tool returned zero samples;
empty output was rejected. See `main/voice/audio/clips/README.md` for exact names,
phrases, encoding and reproducible generation/conversion instructions.

Missing assets log e.g. `Missing dialogue clip: ask.wav`, return NOT_FOUND, and
leave Voice operational. Unsupported WAVs return an error without Codec writes.
The local cycle can still be tested through Voice plus the displayed/logged
Request slots; this does not verify spoken playback.

## Reproducible host checks

From the repository root:

```sh
python3 firmware/tests/voc04/run.py
```

These compile the actual Behavior and Audio Player C sources with mocked
FreeRTOS, clock, Codec and facial API. They check slot arming, cooldown,
one-command sessions, replay rejection, task/reward deduplication, repeat,
postpone, persona restoration, delayed praise completion, stale-token rejection,
prompt coalescing, missing/enqueue-failure recovery, disabled local acceptance,
RIFF metadata padding, truncation/format rejection, PCM-only Codec writes,
Codec-write failure recovery and bounded playback queue. The two-sample WAV
fixture exists only in host test stubs and is not a dialogue asset.
They do not execute WakeNet/MultiNet models or real audio hardware.

## Build verification

Full ESP-IDF 5.5 / ESP32-S3 build and link passed with the installed managed
components, including ESP-SR 2.6.2 and LVGL 9.6.0. Application image size:
**1,459,184 bytes (0x1643f0)**; factory partition **8,388,608 bytes (8 MiB)**;
**6,929,424 bytes free (83% as reported by ESP-IDF)**. This build contains no
speech WAVs; recheck size after adding them. The 16 MiB flash/8 MiB app/6 MiB
model layout was preserved. The external model image is 3,914,170 bytes,
which fits the existing 6,291,456-byte model partition (2,377,286 bytes free).
The enabled INT-02 mock startup and disabled-simulation Firmware/Behavior
variants also passed standalone ESP32-S3 compiler checks.

The build host blocks process-tree enumeration used by the installed component
manager. For this verification only, a temporary PYTHONPATH `sitecustomize.py`
selected the manager's documented POSIX `os.getppid()` fallback. No installed
toolchain files were edited. The final build used the normal component manager,
repository lockfile and original managed components, with SDKCONFIG and outputs
in `/tmp`, preserving the project's existing audio/model/display settings.
Earlier attempts with the manager disabled could not resolve its namespaced
transitive dependencies and were not used for the successful build.

Host simulation checks passed; this is separate from the full embedded build.
No runtime speech model registration, speaker playback, microphone acoustics,
LCD acceptance, flashing or hardware test was performed. All speech clips remain
missing; model phrase acceptance must be confirmed from the
device's registration logs.

## Expected serial messages

Below are exact message bodies for normal acceptance with the primary phrases;
ESP-IDF level, timestamp and tag prefixes vary. Recognition confidence values
and wake-session IDs are runtime values. With the current missing assets,
`Missing dialogue clip: <filename>` and the dialogue-failure message appear
before each arm/finish. Unrelated BSP, EXP-03 and ESP-SR logs may interleave.

```text
Registered command 1: COMPLETE TASK
Registered command 2: NEXT TASK
Registered command 3: NOT NOW
Registered command 4: GRANT WISH
Registered command 5: THANKS
Voice interaction ready
VOC-04 LOCAL SIMULATION: volatile task slots; no real reward fulfillment
New Wish Cycle started
Persona: ALLUKA
Active Request: 1 (local simulated task slot)
Active Request: 1; armed after prompt; cooldown=1500 ms
Intent detected: COMPLETE TASK (user request)
Task 1 completion requested
Task 1 confirmed locally (simulation only)
Task 1 confirmed!
Progress: 1/3
Active Request: 2 (local simulated task slot)
Active Request: 2; armed after prompt; cooldown=1500 ms
Intent detected: COMPLETE TASK (user request)
Task 2 completion requested
Task 2 confirmed locally (simulation only)
Task 2 confirmed!
Progress: 2/3
Active Request: 3 (local simulated task slot)
Active Request: 3; armed after prompt; cooldown=1500 ms
Intent detected: COMPLETE TASK (user request)
Task 3 completion requested
Task 3 confirmed locally (simulation only)
Task 3 confirmed!
Progress: 3/3
ALLUKA -> NANIKA
WISH READY: reward can now be claimed
Intent detected: GRANT WISH (user request)
NANIKA: Wish granted!
Reward marked as claimed
Intent detected: THANKS (user request)
NANIKA: Thank you! Returning after acknowledgement
NANIKA -> ALLUKA; local cycle ended
```

Corresponding status messages include:

```text
Wish=REQUESTING | Persona=ALLUKA | Completed=1/3 | Voice=WAITING_FOR_WAKE
Wish=WISH_READY | Persona=NANIKA | Completed=3/3 | Voice=WAITING_FOR_WAKE
Wish=WISH_GRANTED | Persona=NANIKA | Completed=3/3 | Voice=WAITING_FOR_WAKE
Wish=NONE | Persona=ALLUKA | Completed=0/3 | Voice=WAITING_FOR_WAKE
```

Expected rejection messages (where applicable):

```text
Completion rejected: inactive/unarmed Request, stale session, or cooldown
Voice intent rejected: no matching wake session
Wake rejected: stale/replayed session
Voice intent rejected: dialogue in progress
Reward not ready; claim ignored
Praise received outside reward phase
Request 1 postponed; no future reminder scheduled
```

## Owner hardware acceptance (not performed)

1. Add valid dialogue assets and reconfigure/build. Confirm the app fits the
   existing 8 MiB factory partition. Use the owner's normal device deployment
   process; no device was flashed during implementation.
2. Enable VOC-04 local simulation, leave INT02_MOCK_TEST=0. Restart and verify
   actual command-registration logs, readiness, light Alluka face, Request 1
   speech and arming. Check speaker volume and absence of mic read errors.
3. Wait at least 1.5 seconds after arming. Say Hi ESP then COMPLETE TASK. Verify
   only Task 1 completes, THANKS precedes NEXT, and slot 2 arms after playback.
4. Speak commands during playback and repeat the completion in the same session:
   no extra task should complete. A fresh wake is required after playback.
5. Ask NEXT TASK; use NOT NOW. Verify unchanged completion
   count, correct spoken clips, and no promise of a scheduled reminder.
6. Repeat the wake/completion interaction for slots 2 and 3. Check LAST after
   task 2, Nanika's dark face/vertical mouth and WISH_READY speech after task 3.
7. Wake Nanika then let recognition time out. Verify WISH_READY is restored.
   Repeat in GRANTED later; timeout must restore WISH_GRANTED, never Alluka.
8. Try GRANT WISH before 3/3 and THANKS before grant: neither changes the
   cycle. At READY, claim once, verify horizontal mouth and WISH_GRANTED speech;
   another claim must not grant again.
9. Say Hi ESP then THANKS after grant. Nanika must remain throughout SATISFIED,
   then return to Alluka/NONE without automatically starting another cycle.
10. Remove a clip, then reconfigure/build and repeat its trigger: see missing
    asset logs, recognition recovery and no hang. Also test an invalid-format
    WAV. Verify no self-triggering with actual speaker acoustics.
11. Restart: progress resets, and enabled local mode presents a new slot 1.
    Disable simulation and verify no startup cycle and no voice-only acceptance.

EXP-04 facial animations, INT-03 task synchronization/real confirmation and
INT-04 timed reminders remain out of scope.
