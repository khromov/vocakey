# DSP report: cleaning up VocaKey's audio before transcription

2 December 2026, updated 3 December. This collects the research into how the device should clean up its audio before
uploading it: the measurements, the options, the evidence on what helps a transcriber, and a recommended pipeline with
costs. It ends with a numbered list of candidate work items (section 8).

## Status (3 December)

Items 1–4 and 6 from section 8 are built, on the branch of PR #6 (`tone-free-clips`), and were listened to on the
board with the listening-test build (`scripts/audio-tap/`):

| What | Result on the board |
|---|---|
| Press tone (2.2) | Gone from the clips. Measured: heard 9–13 ms to 43–47 ms after it is asked for, but the room echoes it back about 50 dB down for 100–200 ms. Muting now runs to about 110 ms (the board logs 108), and the levelled clip fades in over 50 ms |
| Mic gain (2.1) | Verified on the chip: REG16 = 0x07 after the microphone opens, 0x00 after the speaker does. Pinned and read back at boot |
| Release click (2.3) | A 4–6 ms click at about −30 dBFS, 14–42 ms before the release registers. The first cut (40 ms) did not work, because the samples were already kept; now trimmed back to 60 ms before the release |
| Level stage (section 6, without the trim) | +39.5 dB median at 0 dB codec gain; speech uploads at about −22 dBFS. "Sounds much better" |
| 12 dB codec gain (the middle ground) | Verified: the room's noise floor before clean-up rose 11.6 dB, and the level stage added 12.0 dB less (+27.5 median). Uploads sound the same, but soft speech no longer hits the level stage's +40 dB cap |
| JSON request (2.4) | Works against the self-hosted endpoint; untried against OpenAI |

All of it was merged as PR #6. Its cost on the board, measured against the `main` before it, is in section 9.

**Where the facts come from.** Each claim is marked with how it is known:

- **[measured]**: computed from the 10 real dictations in `scripts/audio-tap/clips/`. They were recorded with the
  listening-test build *before* PR #6 (the press-tone fix).
- **[code]**: read in this repository or in `managed_components/`.
- **[docs]**: from a published page, linked.
- **[estimate]**: worked out but not run on the board. CPU times are instruction counts from the IDF 6.1.1 Xtensa
  compiler, and could be off by 2× either way.
- **[not verified]**: anything that still needs the board or a live API call.

A research agent did most of the measuring and reading. I checked its biggest claims myself, which section 2 says
where it matters. One of its claims did not hold up (the "hard ceiling", section 1).

---

## 1. What the recordings look like [measured]

| Aspect | What the 10 clips show |
|---|---|
| Speech level (RMS while speaking) | −43 to −63 dBFS, median −57.5. That is about **30 dB quieter** than typical recorded speech, with a 20 dB spread depending on how far away the mouth was |
| Speech peaks | −22 to −37 dBFS, edges of the clip excluded |
| Whole-clip peak | −20 to −22 dBFS in 9 of 10 clips, and in all 10 it is a transient at the very start or end, not speech (the tone, or the click below) |
| Noise floor | −75 to −87.5 dBFS. The quietest clips idle at 1.4–1.5 LSB RMS: the bottom few bits of a 16-bit sample |
| Signal-to-noise ratio | 28–42.5 dB. Good: transcribers do not degrade until about 10–20 dB (section 3) |
| DC offset | Negligible (−0.15 to −0.28 LSB). The codec's own high-pass already removes it |
| Mains hum | None found. The 50, 100 and 150 Hz lines are within 3 dB of the floor around them |
| Low-frequency energy | 2–17% of a clip's energy is below 100 Hz. The 17% is the clip spoken closest, where breath and plosives ("p", "b") land as rumble |
| Hiss | Low: −93 dBFS between 4 and 8 kHz. 45% of the noise power is a broad bump around 1–2 kHz |
| Digital clipping | None: no sample reaches full scale |
| Press tone | The tail of the 1320 Hz tone sits in the first 1–16 ms of all 10 clips, peaking at −21 to −50 dBFS. **Fixed by PR #6**, pending a check on the board |
| Release click | A ~4 ms broadband click at −21 to −25 dBFS, 9–38 ms before the end of 9 of 10 clips. It comes **before** the release tone, so PR #6 does not remove it. Most likely the BOOT button's own mechanical click, heard before the debounce lets the release count |

**On the "ceiling".** The agent reported a hard ceiling at about ±2500–2700 LSB (−22 dBFS) and a flat-topped press
tone. I checked the clips. Peaks do cluster at 2500–3100 in 9 of 10 clips, but in every clip only 1–5 samples are
within 3% of the peak. That is not a flat-topped clip. The clustering fits the peaks being the tone and the click,
which are about equally loud every time. Whether the analog stage saturates near −22 dBFS is **[not verified]**.

**The bottom line.** The audio is clean: no hum, little hiss, a good SNR, no clipping. It is just very quiet, and it
has a transient at each end. The level is the problem, not the information in it: at this level, quantization costs
about 0.2 dB of SNR [estimate].

---

## 2. Things to fix before any processing

### 2.1 The microphone gain is not the 42 dB the code asks for [code; verified on the chip]

`audio_capture.c` sets the mic gain to 42 dB, and its comment explains why. But the sequence at boot undoes it:

1. `audio_capture_start()` opens the microphone handle and sets 42 dB. That writes the ES8311's REG16 (ADC_SCALE).
2. `beeper_init()` opens the **speaker** handle, a second `esp_codec_dev` instance on the same chip:
   - `board_codec_speaker()` creates it as `ESP_CODEC_DEV_TYPE_IN_OUT`, following Waveshare's reference code.
   - `es8311_open()` writes REG16 = 0x24.
3. Because that handle is typed IN_OUT, `esp_codec_dev_open()` marks its input as open, and `_update_codec_setting()`
   calls `esp_codec_dev_set_in_gain(h, dev->mic_gain)` with that handle's `mic_gain`. It was never set, so it is 0.
   `es8311_set_mic_gain(0)` then writes `ES8311_MIC_GAIN_0DB` into REG16.

So the microphone records with REG16 at its 0 dB setting, not 42 dB. I traced this chain myself in
`managed_components/espressif__esp_codec_dev/esp_codec_dev.c` (`esp_codec_dev_open`, `_update_codec_setting`,
`esp_codec_dev_set_in_gain`) and `device/es8311/es8311.c` (`es8311_open`, `es8311_set_mic_gain`).

Notes:

- **The listening-test build reported 42 dB, wrongly.** The tap's `--wrap` only sees the call from
  `audio_capture.c`, not the one `esp_codec_dev` makes internally.
- **The history fits.** The 30 → 42 dB tuning in `audio_capture.c` was most likely done before the beeper existed.
  The beeper then reset the register silently.
- **24 dB is probably "unity", not 0 dB** [docs, per the agent]. 24 dB is REG16's reset default, and the datasheet
  gives it as the nominal scale at this oversampling ratio. Simply making 42 dB stick would therefore raise today's
  speech peaks by 42 dB, pushing them 5–20 dB past full scale. **Do not just fix the order and keep 42.**
- **Two sane choices**, set deliberately *after* the speaker opens:
  - **0 dB, explicitly** (what the agent recommends). Today's sound, no retuning, small files if FLAC comes later.
    The normalizer (section 6) supplies the level.
  - **24 dB.** Saner raw levels, but `METER_REF_PEAK` (the screen's level meter) would need retuning, and the
    normalizer would have only 0–15 dB left to add.
- **To confirm on the board:** log REG14, REG16 and REG17 once after boot
  (`esp_codec_dev_read_reg`). Or build `scripts/audio-tap/build.sh --gain 24` and check that the clips do not change,
  since today the override is overwritten too.

### 2.2 The press tone [measured; fixed in PR #6, not verified on the board]

PR #6 starts each clip when the press tone has died away, timed on the I2S clock instead of a fixed 50 ms trim. It
also stops keeping audio when the release tone is asked for. The 15 ms ring-down margin is an estimate until the
measurement build is run (it plays 12 tones, so it waits for a time when sound is fine).

### 2.3 The release click [measured]

A short click sits 9–38 ms before the end of almost every clip. This is the BOOT button's mechanical click: it
happens as the contact opens, before the debounce counts the release.

- **The fix:** on a BOOT release, also drop the audio taken in the last 40–60 ms before the release event. The tone
  gate already has the machinery: a window that starts slightly in the past.
- **Re-measure first.** PR #6 changed the release debounce to 20 ms, which moves where the click lands.
- **The on-screen button** has no mechanical click. A tap on the glass may still thump; the clips will show it.

### 2.4 The transcription request [docs; not tested against the live API]

Not audio quality, but found on the way and worth knowing:

- **`response_format=text` is not supported by the default models.** The OpenAI API reference says: "For
  `gpt-4o-transcribe` and `gpt-4o-mini-transcribe`, the only supported format is `json`."
  (https://developers.openai.com/api/reference/resources/audio/subresources/transcriptions/methods/create).
  - The firmware sends `text` (`stt_client.c`, via `core/multipart.c`). It has worked with the self-hosted endpoint
    these clips went to.
  - Whether OpenAI rejects `text` or quietly ignores it needs one real request.
  - If it must be `json`, the device needs to pull `"text"` out of a small JSON body. That is a small pure parser in
    `components/core`, with host tests.
- **The default model is being retired.** `whisper-1`, `gpt-4o-transcribe` and `gpt-4o-mini-transcribe` "are
  deprecated and will shut down on February 26, 2027". The guide recommends `gpt-transcribe` instead
  (https://developers.openai.com/api/docs/guides/speech-to-text). `CONFIG_DEFAULT_STT_MODEL` in `config_store.h` is
  `gpt-4o-mini-transcribe`.

---

## 3. What actually helps a transcriber [docs]

All the model evidence found is for **Whisper**. Nothing measures the gpt-4o or gpt-transcribe models, or the
self-hosted model these clips were transcribed with, and no transcription was run as part of this research. Treat
level processing as cheap insurance, not as a proven accuracy gain.

| Processing | Evidence | Verdict |
|---|---|---|
| **Noise suppression** | Whisper's error rate is flat from 40 dB down to 20 dB SNR, and only climbs below ~10 dB (https://arxiv.org/abs/2212.04356). Off-the-shelf speech enhancement made Whisper, Parakeet and Gemini *worse* in all 40 configurations tested (https://arxiv.org/abs/2512.17562; also https://arxiv.org/abs/2603.04710). The damage comes from the processing's artifacts (https://arxiv.org/abs/2201.06685). Google's own guidance is to turn noise reduction and AGC off (https://docs.cloud.google.com/speech-to-text/docs/best-practices) | **No.** Our SNR is 28–42 dB, where there is nothing to gain and artifacts to lose |
| **Level** | Whisper's log-mel front end is not level-invariant: a gain of G dB shifts every feature by G/40, and only its "max − 8" clamp is relative (https://github.com/openai/whisper/blob/main/whisper/audio.py). Measured: Whisper base.en is flat down to −30 dB of gain, then 4.3% error at −40, 5.0% at −50 and 8.1% at −60 (https://arxiv.org/html/2410.15608v2) | **Yes, cheaply.** These clips sit 16–36 dB below LibriSpeech level, so on the flat part, with the quietest at the knee |
| **Edge transients** | The agent re-implemented Whisper's front end locally [measured]. The press tone sets the clamp's maximum: in the two worst clips, 30–38% of the mel bins in speech frames were pinned to the floor. With the edges cut, at most 0.1% | **Yes.** Cutting the tone and click (2.2, 2.3) matters more than gain |
| **Compression / AGC** | No evidence of benefit in front of a fixed recognizer | **No** |
| **Clipping** | Large Whisper models tolerate a lot: 1.8% → 2.0% error with clipping at 10% of peak (informal: https://github.com/jobicari/noisy-speech-asr-benchmarking-pipeline/blob/main/analysis/v2/results.md). Small models do not | Avoid it: a limiter after the gain |
| **Silence** | Non-speech attached to a clip drives hallucinated text: 0.3% of the time with 1 s of it, 11.9% with 10 s (https://arxiv.org/html/2501.11378v1). But an over-eager VAD cuts words: whispered speech went from 10.1% to 51.4% error with a VAD in front (https://arxiv.org/abs/2611.16919) | **Trim, generously.** Leave wide margins around the speech |
| **Lossy codecs** | Opus at 16 kbps or more is within noise of PCM; MP3 needs 32 kbps or more (https://project-archive.inf.ed.ac.uk/msc/20236347/msc_proj.pdf). No Whisper-specific sweep was found | Lossless (FLAC) is the safe choice |
| **OpenAI server side** | `chunking_strategy: "auto"` normalizes loudness. Without it there is no documented normalization | Do not rely on the server |

---

## 4. Why naive normalization would fail on these clips [measured]

The loudest thing in every clip is the tone or the click, not the speech.

- **Peak normalization to −1 dBFS** would give every clip about +20 dB (19.5–23.9), whatever its speech level. The
  speech would land between −24 and −44 dBFS with the spread untouched, and the silent clip would be raised by
  +19.9 dB.
- **A plain mean level** is off by up to 19.6 dB, and the whole-clip RMS by 4–23 dB, depending on the transients and
  the pauses.
- **A speech-active level** is what works (section 6): the power mean of frames well above the noise floor, with the
  loudest few percent capped. It moved at most 0.4 dB whether the tone and click were in the clip or cut out.

---

## 5. Options compared

| Option | What it offers | Cost on the S3 [estimate] | Licence / fit with IDF 6.1 | Verdict |
|---|---|---|---|---|
| **a. ES8311 registers** | A high-pass (about 5 Hz: a DC blocker only; inferred from sibling chips). An ALC with no attack or release control. A noise gate (off, at most 28 dB). Digital volume from −95.5 to +32 dB. The PGA already at its 30 dB maximum. An EQ whose coefficient format is unpublished | No CPU | `esp_codec_dev` exposes only the gain; the rest needs raw `esp_codec_dev_write_reg`, and the driver rewrites REG14, 15 and 17 on enable | **Use only to pin the gain.** The ALC and gate run in real time: they would react to the tone and click, and pump |
| **b. Our own DSP in `components/core`** | High-pass, robust speech level, one fixed gain, a peak limiter, a silence trim | ~60 ms per 10 s after release, plus 0.3% of a core while recording. Under 1 KB internal RAM, 6–12 KB PSRAM, 2–3 KB flash | Ours; pure C and host-testable, like everything else in `core` | **Recommended** (section 6) |
| **c. ESP-SR** | WebRTC-derived noise suppression, AGC and VAD, usable alone; or the full AFE with a neural noise suppressor | NS alone: 27 KB internal RAM, about 1 s per 10 s of audio. AFE with nsnet2: 49–91 KB internal RAM, 820 KB PSRAM, a ~620 KB model partition | Licensed for Espressif products only, prebuilt. IDF 6.1 Kconfig fix shipped, one user report on the S3, not in Espressif's S3 CI for 6.1 | **No.** Noise suppression hurts here (section 3), internal RAM is what this board lacks, and Espressif's own speech-recognition mode leaves NS out |
| **d. SpeexDSP preprocess** | Denoise, AGC, VAD | No ESP32 figures published | BSD-3, but no maintained ESP-IDF component, and its AGC is float-only | **No** |
| **e. Others** | `esp_audio_effects` DRC/ALC (prebuilt, Espressif-only, IDF 6.1 unconfirmed). `esp-dsp` biquads (Apache-2.0: fine but unnecessary for two filters). RNNoise (48 kHz only, no port). No WebRTC APM port found | — | — | **No** |
| **f. FLAC upload** (`esphome/micro-flac`) | Lossless, smaller uploads. Measured 34% of the WAV at today's level, 63% after an exact gain, back to 34% if the gain is a whole number of bits (6 dB steps) | ~80 ms per 10 s, ~2 KB RAM | Apache-2.0. ESPHome already pins it on IDF 6.1.1. OpenAI accepts flac | **Later, maybe.** First measure how fast uploads really go: it pays off below roughly 1.5–2.5 MB/s, and little on 3–5 s clips. The 6 dB-step result came from ffmpeg's encoder; whether micro-flac does the same is unchecked |
| **f. Opus** | Measured 5–9% of the WAV at 16–24 kbps | 4–5× real time even at the lowest complexity: 2+ s per 10 s after release. 120 KB PSRAM. Needs an Ogg writer | BSD / Apache | **No** |
| **f. MP3** | Measured 13% of the WAV at 32 kbps | No S3 benchmark | LGPL, stale ports | **No** |

---

## 6. The recommended pipeline

The **[estimate]** costs are for 10 s of audio. Everything runs before `stt_start()`, so the tap build captures
exactly what is uploaded.

### Step 0: the codec and the clip's edges

- Pin the mic gain on purpose, after the speaker is opened (2.1).
- The press tone: PR #6 (2.2).
- The release click: cut the last 40–60 ms before a BOOT release (2.3).

### Step 1: while recording, in the capture task, per 5 ms chunk

- **High-pass at 100 Hz:** a 2nd-order Butterworth biquad, in place. It takes out breath and plosive rumble (2–17% of
  the energy, section 1) that carries no words.
- **Frame levels:** add up the energy of every 20 ms (4 chunks) into a PSRAM array, one number per frame. At release
  the level is already measured; nothing is read twice.
- **Cost:** about 0.3% of one core.

### Step 2: at release, before the upload

1. **Measure the speech level.**
   - Ignore the first and last 100 ms.
   - Noise is the 10th percentile of the frame levels; "top" is the 95th.
   - If top − noise < 10 dB, there is no speech: upload the clip unchanged.
   - Otherwise the speech level is the power mean of the frames above max(noise + 8 dB, top − 25 dB), with each
     frame capped at the 95th-percentile energy, so a clap cannot drag it up.
2. **Choose one gain** to bring that level to −24 dBFS, clamped to 0…+40 dB. Round it to 6 dB steps if FLAC is
   adopted.
3. **Trim the silence.**
   - Find the first and last run of at least 3 active frames.
   - Keep 250 ms before the first and 400 ms after the last: generous, because a clipped soft onset loses a word.
   - Do it without copying, by writing the WAV header just in front of the first kept sample.
4. **One pass over the kept audio:** the gain, a look-ahead peak limiter at −1 dBFS (2 ms look-ahead, 60 ms release),
   and 5 ms fades at both ends.

**Costs, all [estimate]:**
- ~60 ms of CPU after release per 10 s of speech. That adds to time-to-text; it should be logged next to the tap's
  `copied` line.
- Under 1 KB of internal RAM, 6–12 KB of PSRAM, 2–3 KB of flash.
- No new component, no licence question.

**Risks:**
- **The trim clipping a soft first or last word.** Keep the generous pads, and add a switch to turn it off.
- **Thresholds tied to the capture scale.** Pin the gain first (step 0).
- **Noise rises with the gain.** It would land at −45 to −60 dBFS. The SNR does not change, and per section 3 that
  is what matters.

---

## 7. Prototypes you can listen to now [measured]

The agent ran four chains offline, in Python, on the 10 clips. It posted the results to the listening page
(http://127.0.0.1:8765/) as 40 extra clips, 10 per variant. Each prototype's source clip id is in its `language`
field, and the variant filter shows one chain at a time.

**Common to all four:** cut the first 24 ms and last 60 ms (standing in for the tone gate and the click), a 100 Hz
high-pass, gain to −24 dBFS speech level, and a −1 dBFS limiter.

| Variant | Adds | Peak | Speech (p95) | Noise | SNR | Total length |
|---|---|---|---|---|---|---|
| baseline (the originals) | — | −21.2 | −50.6 | −84.3 | 33.8 | 39.9 s |
| `proto-norm` | level only | −1.1 | −18.5 | −53.3 | 33.0 | 39.1 s |
| `proto-norm-trim` | + silence trim (250 ms before, 400 ms after) | −1.1 | −18.0 | −52.0 | 32.1 | 36.4 s |
| `proto-comp-trim` | + a 3:1 compressor, re-levelled | −1.5 | −19.4 | −47.3 | 25.8 | 36.4 s |
| `proto-ns-trim` | + spectral noise suppression, at most 12 dB | −1.1 | −18.1 | −61.7 | 40.9 | 36.4 s |

Medians of the page's own numbers, in dBFS and dB. No variant has a clipped sample.

- **Gain applied:** 19.3–39.8 dB.
- **Limiter:** touched at most 0.04% of samples, with at most 5.3 dB of reduction.
- **Trim:** removed 0–830 ms per clip, 7% overall. The loudest frame it threw away was −70 dBFS or quieter.
- **The silent clip** was left alone: no gain, no trim.
- **What to listen for:**
  - `proto-norm-trim` is the recommended chain.
  - `proto-comp-trim` shows what a compressor does to the noise: the SNR drops 7 dB.
  - `proto-ns-trim` shows what noise suppression sounds like. Listen for watery or warbly artifacts on the speech,
    which is what hurts transcribers.

The prototype scripts are in the session scratchpad, not the repo: `audio-research/scripts/dsp.py` and `chains.py`,
with per-clip numbers in `audio-research/out/chains_report.json`.

---

## 8. Candidate work items

Each one would be built in a listening-test build (`scripts/audio-tap/build.sh --variant ...`) and compared on the
page against the same sentences dictated on the current build.

| # | Item | Size | Depends on | How we would know it worked |
|---|---|---|---|---|
| 1 | **Confirm and pin the mic gain**: read REG14/16/17 back, then set the gain on purpose after the speaker opens (0 dB explicitly, or 24 dB) | Small | — | The register log; the clips' levels match the choice |
| 2 | **Cut the BOOT release click**: drop the last 40–60 ms before a BOOT release | Small | PR #6 on the board | No click near the end of clips; no last word lost |
| 3 | **100 Hz high-pass** in the capture task | Small | — | Less energy below 100 Hz on close-talk clips; voice unchanged by ear |
| 4 | **Speech-level normalization + limiter** at release (steps 1–2, without the trim) | Medium | 1 (thresholds depend on the gain) | Speech at about −18 dBFS on every clip, peak ≤ −1, 0 clipped, SNR unchanged; pass time logged |
| 5 | **Silence trim** with generous pads | Medium | 4 (shares the frame levels) | Shorter clips, no clipped soft onsets on whispered or slow speech |
| 6 | **Switch the API to `response_format=json`** and parse `"text"`, if one real request shows `text` is refused; plus **`gpt-transcribe` as the default model** before February 2027 | Small–medium | An API key and one real request | Transcripts still come back from OpenAI and from self-hosted servers |
| 7 | **FLAC upload** | Large | 4, and an upload-throughput measurement | Smaller uploads and lower time-to-text on long clips |
| — | Not recommended: noise suppression, compression/AGC, the codec's ALC or noise gate, ESP-SR, SpeexDSP, Opus, MP3 | | | Section 3 and 5 |

**Suggested order:** 1 → 2 → 3 + 4 together → 5 → 6, with 7 only if the upload turns out to be slow.

**Verifying 4 and 5 on the board.** Dictate a fixed set: a normal sentence, a whispered one, one from 1 m away, one
spoken very close, a clap mid-sentence, a 0.5 s "yes", and a hold with nothing said. Compare the variants on the page,
listening especially for lost first and last words. Then check that `stt_ms` did not rise and that `internal_free`
moved by less than 1 KB.

---

## 9. On-device cost [measured]

3 December 2026, after PR #6 was merged. Measured against the `main` before it (`9a15e90`), on the same board in
the same room, with bring-up builds of both, flashed in the order merged code, old `main`, merged code. Running
the merged code twice, with the old one in between, shows whether anything drifted between runs. Each run:

- **Boot:** time to Ready, and Halo's `sys` for heap and stacks.
- **Idle:** `sys` again after 30 s, for CPU per task.
- **Dictation:** one by the owner, the same sentence each time ("The quick brown fox jumps over the lazy dog, and
  then it naps in the sun."), held on BOOT, to the self-hosted transcription server, timed from the device's log.

### Memory

| | Old `main` | Merged | Change |
|---|---|---|---|
| Firmware image | 2,055,892 B | 2,064,700 B | +8.8 KB (51% of the partition still free) |
| Internal RAM, static (.data + .bss) | 52,363 B | 52,411 B | +48 B |
| Internal heap free after boot | 83 KB | 82 KB (both runs) | −1 KB |
| Internal heap, largest block / lowest ever | 31 KB / 51 KB | 31 KB / 51 KB | none |
| Internal heap, lowest ever after a dictation | 39 KB | 39 KB (both runs) | none |
| PSRAM free after boot | 4244 KB | 4197 KB | −47 KB (the level stage's work buffer) |
| PSRAM free after a dictation | 4232 KB | 4173 KB | −59 KB (the transcription buffers grew from 7.5 to 18.8 KB) |

The 5 ms DMA buffers use the same internal RAM as the 15 ms ones did (18 × 5 ms instead of 6 × 15 ms).

### Stack headroom (bytes free at the high-water mark)

| Task | Old `main` | Merged (runs 1 / 3) |
|---|---|---|
| `app_sm` (runs the level stage) | 3328 | 3328 / 3328, also after the dictations |
| `audio_cap` | 3000 | 2936 / 2936 |
| `beeper` (priority 4 → 7) | 2308 | 2296 / 2296 |
| `button`, after a dictation | 2364 | 2448 / 2448 |
| `hid_type`, after a dictation | 2172 | 2160 / 2160 |
| `halo_frames` | 3996 | 3996 / 3980 |

The level stage's frame (384 bytes of limiter arrays included) sits under `app_sm`'s existing deepest path. That's
why the task's high-water mark did not move. `net_stt` cannot be measured this way: it is deleted after each upload.

### CPU, 30 s idle at Ready

| | Old `main` | Merged (runs 1 / 3) |
|---|---|---|
| `audio_cap` | 0.5–0.6% | 1.1–1.3% / 1.2% |
| Microphone reads per 5 s | 250 (20 ms) | 1000 (5 ms) |
| Core 1 load | 8% | 8% / 8% |
| Core 0 load | 2–5% | 2–5% / 4% |
| Time to Ready (Wi-Fi) | 10.2 s | 9.7 s / 10.1 s |

The 5 ms reads cost the capture task about 0.7% of a core, which doesn't show in the core load.

### A dictation

| | Old `main` (run 2) | Merged, run 1 | Merged, run 3 |
|---|---|---|---|
| Clip | 5.8 s | 5.6 s | 5.3 s |
| Starts after the press | at the press, less a 50 ms trim (the tone's tail stays in) | 108 ms | 108 ms |
| Levelling | none | 65 ms, no limiting | 137 ms, limiter on 9,415 samples (at most 1.4 dB) |
| Release to upload start | 1 ms | 69 ms | 141 ms |
| Upload start to transcript (server) | 1.63 s | 1.81 s | 1.40 s |
| **Release to transcript** | **1.63 s** | **1.88 s** | **1.55 s** |

- **The added wait.** The level stage adds 65–140 ms to a 5 s dictation. That's 12–26 ms per second of audio, 2–5×
  the 5.4 ms per second it takes with the core to itself (section 6's benchmark), because during an upload it shares
  core 1 with the screen's animation, at the same priority. The transcription server's own time varied by 0.4 s
  between runs, more than the stage adds.
- **Possible follow-up.** If the wait matters, running the stage briefly above the screen's priority would bring it
  close to the benchmark, at the cost of a frame or two of animation at release.
- **Accuracy can't be judged from three dictations.** Runs 2 and 3 dropped "it"; run 1 kept "it" but heard "A quick"
  and "taps". A fair comparison would take a fixed set of sentences on each build, scored by word error rate.

