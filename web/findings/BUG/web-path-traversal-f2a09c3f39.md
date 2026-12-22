# [BUG] Capture script writes to a filename chosen by the rendered page

**File:** [`scripts/placeholder.mjs`](https://github.com/khromov/vocakey/blob/main/scripts/placeholder.mjs#L28-L60) (lines 28, 53, 55, 57, 58, 60)
**Project:** web
**Severity:** BUG  •  **Confidence:** low  •  **Slug:** `path-traversal`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

The output filename component comes from the page under capture, not from the script. Line 53 pulls `window.__placeholder` out of the page, and line 55 iterates `Object.entries(images)`; the key `pose` is interpolated straight into the write path at line 58 (`join(outDir, `${pose}.webp`)`) and written with `writeFileSync` at line 60. `path.join` resolves `../` segments, so a key such as `../../../../../somewhere/evil` escapes `src/lib/stage/placeholder/`.

The content is also page-chosen: line 57 only checks that the data URL's declared header is literally `data:image/webp;base64` — it never checks WebP magic bytes — so the decoded base64 at line 59 can be arbitrary bytes.

The source is reachable because the capture URL is `process.argv[2]` (line 28), with localhost only as a default. Pointing the script at any URL the operator does not control (a shared preview deploy, a tunnelled branch preview, a URL pasted from an issue or a PR description) hands that page the write primitive. The same page also controls `box`, which is serialized into the committed `box.json` (line 63) that the site build consumes, and the written `intro.webp` is inlined as a data URL into the home page's CSS.

Impact is bounded: the written path always ends in `.webp` (Node rejects paths containing NUL, so the suffix cannot be truncated), so this is arbitrary-location file creation/overwrite of `*.webp` rather than direct code execution. Note also that this script is the outlier in the repo's own pattern — `scripts/og.mjs` (lines 24-25) and `scripts/og-video.mjs` (lines 40-43) both take their output names from constants or argv, never from the page.

## Recommendation

Treat the page as untrusted data. Accept only the two keys the booth is defined to produce — e.g. `for (const pose of ['intro', 'rest'])`, or reject any key failing `/^[a-z]+$/` — instead of iterating whatever the page returns, and assert `basename(pose) === pose`. Optionally verify the decoded bytes begin with the WebP magic (`RIFF`....`WEBP`) rather than trusting the declared data-URL header, and refuse a non-loopback `argv[2]` unless an explicit opt-in flag is passed.

## Revalidation

**Verdict:** true-positive

The code defect is exactly as described and I confirmed every step at HEAD (c511cf6, file unmodified). Line 53 pulls `window.__placeholder` out of the captured page; line 55 iterates `Object.entries(images)` — whatever keys the page returns, not a fixed set — and line 58 interpolates the key into `join(outDir, `${pose}.webp`)` with no `basename`/allowlist check, so `path.join` will resolve `../` segments out of `src/lib/stage/placeholder/`. The content check at line 57 is a string compare on the data-URL header only; `Buffer.from(data,'base64')` at line 59 skips invalid characters, so the written bytes are page-chosen. I read the legitimate booth (`src/routes/placeholder/+page.svelte`): it sets exactly `{intro, rest}`, so the script's generic iteration is unnecessary trust, and the repo's sibling scripts (`og.mjs`, `og-video.mjs`) take their output paths from constants/argv, confirming this one is the outlier. I am downgrading MEDIUM to BUG on reachability and impact. Reachability: nothing automated runs this — I grepped every workflow, package.json script and shell script and found no invocation; it is a manual Node tool whose argv default is localhost and whose header documents `bun run dev`/`bun run preview`. The realistic 'hostile page' case (a contributor's branch preview) mostly collapses, because building or serving that branch already executes its Vite plugins and Svelte code, a far larger primitive than a file write. Impact ceiling: creation/overwrite of paths ending in `.webp` (the finding is right that Node rejects NUL, so the suffix can't be truncated), and `.webp` is never loaded as code — Vite inlines `intro.webp` by extension-derived MIME into a CSS `url('data:image/webp;...')`, which is not an execution or XSS sink; `box.json` is consumed as four numbers by `DevicePlaceholder.svelte`. So: a real unvalidated-input-to-write-path defect worth the two-line fix (iterate a fixed `['intro','rest']`, assert `basename(pose)===pose`), but not an exposure of the deployed service.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
