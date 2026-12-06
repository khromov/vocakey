# Audio tap

A listening-test build of the firmware. Every dictation still goes to the transcription service and is still
typed, and the same WAV, with what the service made of it, also goes to a small server on this computer. There you
can listen to it, look at it, and compare builds.

```sh
python3 scripts/audio-tap/server.py          # leave running; open http://127.0.0.1:8765/
scripts/audio-tap/build.sh                   # -> build-audiotap/, with this computer's address compiled in
BUILD_DIR=build-audiotap tools/flash.sh
```

The first flash over a shipping build needs download mode: switch the board off (hold PWR until the screen goes
dark), then hold BOOT, tap PWR, release BOOT. The tap build uses the bring-up config, so after that it reflashes
without buttons and its log stays on the same port (`python3 -m esp_idf_monitor --port /dev/cu.usbmodem101`, look
for `tap:` lines). Typing goes over Bluetooth only in this config. `--ship` builds the shipping config instead
(USB keyboard too, into `build-audiotap-ship/`).

To go back to the normal firmware: `tools/idf.sh build && tools/flash.sh`.

## Comparing builds

Label each build with what it changes, then dictate the same sentences with each:

```sh
scripts/audio-tap/build.sh --variant baseline
scripts/audio-tap/build.sh --variant gain36 --gain 36   # mic gain override; main/ is untouched
scripts/audio-tap/build.sh --variant hpf                # after changing audio code in main/
```

The page's table gives each variant's median levels, how many clips were transcribed, the transcription time, and
your average rating. Click a row to show only that variant. A clip's label can be edited on the page if a build was
labelled wrong.

With the level stage on (`CONFIG_VOCAKEY_AUDIO_LEVEL`), every dictation arrives twice: as uploaded, and as recorded
before the device levelled it. The card's **Uploaded / Before clean-up** switch flips between them; while a clip
plays, it carries on from the same moment in the other one. The numbers and pictures follow the switch.

What the numbers mean, all from the WAV shown:

| | |
|---|---|
| peak | loudest sample, dBFS. 0 is full scale; red waveform columns and a nonzero *clipped* count mean it hit it |
| speech | level of the loudest 5% of 20 ms frames |
| noise | level of the quietest 10% of 20 ms frames: the floor between words |
| SNR | speech minus noise. Needs no silence marked by hand, so it is rough, but comparable between clips |
| DC | mean sample value as % of full scale |

The waveform and spectrogram are on fixed absolute scales (waveform: peak level from −60 dBFS at the centre line to
0 dBFS at the edge; spectrogram: −120 to −30 dBFS per bin), so a quieter or noisier build looks quieter or noisier. *Normalize playback* raises each clip to −1 dBFS
peak while you listen, which makes the noise floor audible; untick it to hear the true level.

Keys: `↑`/`↓` move between clips, `space` plays, `1`–`5` rate, `0` clears the rating. *Auto-play new clips* plays
each one as it arrives, so you can dictate and listen without touching the computer. The board types each dictation
into whatever has focus, the page included, so space and the digits act only when pressed on their own: a typed
transcript (many keys tens of ms apart) does nothing on the page.

## How it hooks in

Nothing under `main/` changes. `build.sh` adds `audio_tap/` as an extra component, and that component asks the linker
to `--wrap` seven calls:

- `stt_start()`: the upload starts (and connects while the clip is levelled); start the clock.
- `stt_body_ready()`: the levelled clip is released to the upload; copy the WAV.
- `app_sm_post()`: catch the transcription's result (`EV_STT_OK`, `EV_STT_EMPTY` or `EV_STT_FAIL`) and the
  transcript.
- `esp_codec_dev_set_in_gain()`: record the microphone gain, or replace it with `--gain`.
- `cleanup_stream_begin()`, `cleanup_stream_feed()`, `cleanup_stream_finish()`: the level stage high-passes the
  samples as they are recorded, so the samples as they were are copied as they are fed (one-second PSRAM blocks,
  on the capture task), and become the "before" WAV at the release, with what the stage did.

The clip is sent after the transcription finishes, so it never competes with the real upload. The costs on the
dictation path: a 160-byte copy per 5 ms chunk on the capture task (and a 32 KB PSRAM block taken each second), and
at the release two PSRAM copies of the clip on the state machine's task, the "before" one just before levelling and
the uploaded one just after the upload has been told to send it (the `tap: copied` log line gives its time). A clip
whose upload could not start at all (`not-started`) is copied as recorded, from the blocks: the clip itself was
high-passed as it was recorded, and nothing levels a clip that is not uploaded. The blocks of a clip that is dropped
(too short, cancelled, Wi-Fi lost) go back to the heap when the next recording starts. Because the hooks attach to
function names, a change under `main/` that renames or re-signatures one of those seven fails this build, and does not
silently stop tapping.

The server's address is compiled in. If this computer's address changes, run `build.sh` again. The page answers
only `127.0.0.1`, and uploads are accepted from the LAN. If macOS asks whether Python may accept incoming
connections, allow it. Clips are kept in `scripts/audio-tap/clips/` (gitignored). Delete moves them to
`clips/.trash/`.
