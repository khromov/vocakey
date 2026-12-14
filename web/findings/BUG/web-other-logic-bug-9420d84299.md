# [BUG] A reused frames directory lets stale PNGs be encoded into the committed video

**File:** [`scripts/og-video.mjs`](https://github.com/khromov/vocakey/blob/main/scripts/og-video.mjs#L46-L126) (lines 46, 48, 126)
**Project:** web
**Severity:** BUG  •  **Confidence:** medium  •  **Slug:** `other-logic-bug`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

When the optional frames-dir argument is given, `frames = keep` and the directory is created with mkdirSync({recursive:true}) but never emptied (L46-L48), and the finally block deliberately skips rmSync for it (L55). capture() writes indices 0000..count-1, then encode() feeds ffmpeg `join(frames, '%04d.png')` (L126), whose image2 demuxer reads consecutive indices from the first present one until a number is missing. If a previous run into the same directory produced more frames (a different loop length, a different FPS), the leftovers at indices >= count are consecutive with the new ones and get appended, so og.mp4 ends up longer than one loop and no longer seamless — silently, since the script's own log reports `count` rather than what ffmpeg consumed. The resulting file is committed and used as the share video, with og.png as its poster and supposed first frame.

## Recommendation

Clear or recreate the directory before capturing when `keep` is given (rmSync(frames,{recursive:true,force:true}) then mkdirSync), or pass ffmpeg `-start_number 0 -frames:v ${count}` so it can never read past the frames this run wrote.

## Revalidation

**Verdict:** true-positive

Confirmed by reading the script end to end. When the optional fourth argument is given, `frames = keep` (L47) and `mkdirSync(frames, { recursive: true })` (L48) creates it if absent but never empties it, and the `finally` at L55 deliberately skips `rmSync` for that case. `captureWith()` writes exactly indices `0000`..`count-1` where `count = Math.round(loop * FPS)` and `loop` comes from the page (L90, L94), so leftovers from a previous longer run at indices >= count survive untouched — stale frames below `count` are overwritten by name, which is why only the tail matters, exactly as the finding states. `encode()` then passes ffmpeg `-i join(frames, '%04d.png')` (L126-127) with no `-start_number` and no `-frames:v`. The image2 demuxer's documented behaviour is to locate the first existing index and then read the consecutive run upward until an index is missing, so those leftovers are consecutive with the new frames and get appended: the encode runs past one loop and the result is no longer seamless. The failure is silent — L53 reports `count`, what the script captured, not what ffmpeg consumed — and the artefact is committed as the share video whose first frame is supposed to be `og.png`. The frames-dir argument is documented usage (L14, L16), and the loop length genuinely changes while iterating on the animation, so the precondition is ordinary developer workflow rather than contrived. Nothing automated runs this script (I checked every workflow and package script), and the impact is cosmetic, so BUG is the right severity; both suggested fixes (clear the directory, or pass `-start_number 0 -frames:v ${count}`) are sound.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
