# Plan: the speaker amplifier off while the board sleeps

The amplifier is the NS4150B (enable on GPIO46). This file collects what is known about it, and the questions to
settle before draft PR #33 is finished and merged. The numbers are from PR #33's measurements on the owner's board,
which has all the details.

## Where it stands

- **On `main`:** the amplifier stays on while the screen is dark. It costs about 3 mA: **14 mW at the USB meter**
  (0.0847 → 0.0704 W, medians of four interleaved 240 s windows), about 15 % of what the board draws with the
  screen dark and Battery saver on (0.092 W).
- **PR #33 (draft) switches it off while the board is quiet:** Battery saver on, screen dark, no computer on USB.
  - With Battery saver off, or on a computer's cable, nothing changes.
  - The decision is in `core/audiopath.c`, with tests.
  - `CONFIG_VOCAKEY_DARK_AMP_OFF` is gone.
- **The cost is time:** the NS4150B needs about 158 ms from its enable to its first sound (120 ms typical by its
  datasheet). So a press out of the quiet hears its tone later, and the recording, which starts when the tone has
  died away (`core/tonegate.c`), starts later too:

  | From the press | Amplifier on (today) | Amplifier off (PR #33) |
  |---|---|---|
  | Press tone heard | about 25 ms | about 187 ms |
  | Recording kept from | about 113 ms | about 272 ms |

  The start-up delay is the chip's own. The driver and the codec add nothing, and it doesn't get shorter if the
  amplifier was off only briefly. PR #33 already enables it first in the wake and trims the safety wait from 180 to
  165 ms. Starting it at the BOOT interrupt would save only about 6 ms more.

## Questions to ask the owner before finishing it

1. **Is the later start acceptable?** Someone who waits for the tone loses nothing. Someone who starts talking at
   the press loses about 160 ms more of their first word than today. The listening build answers this: dictate out
   of the dark, on battery or a charger, and listen to the first words of the clips tagged with the amplifier off.
2. **If not, which of these?** None is built yet.
   - **a. Keep the audio from before the tone, and mute only the tone.** The recording starts about 33 ms after the
     press; the tone leaves a ~110 ms hole (or a join) in the first words. It changes what the clip keeps.
   - **b. No press tone when waking from the dark.** The recording starts at about 33 ms. The press is confirmed
     only by the screen lighting; the release tone stays.
   - **c. A shorter press tone.** Each millisecond off its 34 ms comes off the start. A small gain.
   - **d. Keep the amplifier on for the first few minutes of each dark spell.** A press soon after the screen went
     dark, the usual case between dictations, is as fast as today. It costs about 15 mW for those minutes. Ask how
     many minutes.
   - **e. Enable the amplifier from the BOOT interrupt.** About 6 ms; probably not worth the complexity.
3. **Did anything sound wrong?** A click or pop when the amplifier switches on or off. Nobody has listened with an
   ear at the speaker yet.
4. **On battery, is the tone whole?** Everything so far was measured on USB power. If the amplifier starts more
   slowly at battery voltage, the tone's first milliseconds would be lost (not the recording's).
5. **"Quiet" or "dark"?** PR #33 switches it off only when the chip may sleep, because on a computer's cable the
   battery isn't used. Ask whether that's right, or whether it should be off in the dark always (with Battery saver
   on).

## How to build each answer

- **Accepted as it is (1):**
  - Run a real dictation test out of the dark on battery, and a by-ear check for clicks.
  - Take PR #33 out of draft, review it, merge it.
- **a. Mute only the tone:**
  - Change `core/tonegate.c` so a clip started by a press keeps audio from the ADC's settling (about 33 ms) and
    silences only the tone's window: its length plus the 70 ms ring allowance.
  - Update `test_tonegate` and `test_cleanup`.
  - The tone must not leak into the clip: it pins the transcriber's level clamp (`DSP_REPORT.md` 2.2).
  - Check by ear that the hole doesn't confuse transcription.
- **b. No tone out of the quiet:** in `beeper.c` / `app_sm.c`, skip `BEEP_PRESS` when the press woke the board from
  the quiet. The tone gate then treats it like tones muted, and the clip starts at about 33 ms. Keep the release
  tone.
- **c. A shorter tone:** change the press tone's length in `beeper.c`'s table. Listen for whether it's still clear.
- **d. A grace period:**
  - Add a delay after the quiet begins before the amplifier goes off: a timestamp in the gate, and a check in
    `audiopath_next()`, with a test.
  - Make the delay a setting or a Kconfig option.
  - Measure the extra mW for the grace minutes.
- **e. BOOT interrupt:** enable GPIO46 in `hw_button.c`'s interrupt, and switch it off again after a bounce that
  never became a press, without racing the audio path's lock. Probably not worth it.

## How to test (the owner's meter and the tap)

- **Power:** use the protocol from PR #31 and #33. Bring-up build, `sleep saver 1`, screen dark, `sleep window 240`,
  and the meter averaged inside the window (`fnirsi_reader.py`; the `usb-power-meter` skill). Compare `sleep amp 0`
  against `1` in the same boot, interleaved.
- **Timing:** use the electrical BOOT press from PR #33's probe, in dry mode, with nothing uploaded or typed. Record
  tone heard, recording start, and buffers dropped.
- **By ear and by use:** use the listening build: the audio tap on top of the branch, each clip tagged with whether
  the amplifier was off. Use the device off the Mac's USB with Battery saver on and Always On off, and compare
  "from dark" clips against lit ones on the tap's page ("First 0.5 s only", "Lit beside dark").
