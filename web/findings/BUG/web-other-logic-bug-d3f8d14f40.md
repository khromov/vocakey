# [BUG] Wake path has no timeout fallback: a missed webglcontextrestored leaves the stage permanently blank

**File:** [`src/lib/stage/stage.ts`](https://github.com/khromov/vocakey/blob/main/src/lib/stage/stage.ts#L430-L607) (lines 430, 436, 437, 441, 442, 443, 444, 376, 377, 378, 607)
**Project:** web
**Severity:** BUG  •  **Confidence:** medium  •  **Slug:** `other-logic-bug`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

sleep() deliberately gives the WebGL context back (renderer.forceContextLoss()), sets asleep = true, and hides the canvas (shown = false; classList.remove('is-shown') -> CSS opacity 0). Recovery depends entirely on a single 'webglcontextrestored' event: wake() sets waking = true and calls renderer.forceContextRestore(), and only onRestored() ever clears asleep/waking and re-renders. There is no timer, retry, or fallback on that path. wake()'s own guard (`if (!asleep || waking || destroyed) return`) means that once waking is latched true, no later nearIo intersection can retry, so a single failure to receive the event is permanent for the life of the page: render() early-returns on `asleep`, the canvas stays at opacity 0, and the flat-device fallback in DeviceStage.svelte is unreachable because it is only selected when createStage() returns null or throws at startup (DeviceStage.svelte:80-89), never after a successful start. The visitor scrolling back up to the story sees empty space where the device was, with the home page's DevicePlaceholder already removed after 600 ms. This is an asymmetry with the start path, which the same file guards carefully against exactly this class of failure: START_WAIT_MS (line 129) exists as a 3 s safety net for 'a driver that never answers' on compileAsync. Context restoration is at least as driver- and browser-policy-dependent (browsers cap context restores and can defer or refuse restoration for a backgrounded or budget-exceeded page), so the wake path warrants the same net. Not a security issue: no untrusted input is involved, the impact is a blank decorative canvas.

## Recommendation

Give wake() the same safety net as startLoop(): after calling forceContextRestore(), arm a timer (e.g. 2-3 s) that, if onRestored() has not fired, clears `waking` so a later nearIo intersection can retry, and after a bounded number of failed attempts tears the stage down and signals the host component to show the flat fallback (runFallback) instead of leaving an invisible canvas. Clear that timer in onRestored() and in destroy().

## Revalidation

**Verdict:** true-positive

Every mechanical claim checks out against the current file (clean tree, on `main`, no fix applied). `sleep()` (L430-438) sets `asleep = true`, `shown = false`, strips `is-shown` (CSS `opacity: 0` in DeviceStage.svelte) and calls `renderer.forceContextLoss()`. `wake()` (L441-445) latches `waking = true` and calls `renderer.forceContextRestore()`; the guard `if (!asleep || waking || destroyed) return` means no later `nearIo` intersection can retry. The *only* code that ever clears `asleep`/`waking` is `onRestored()` (L376-385), bound solely to `webglcontextrestored`. `render()` early-returns on `asleep` (L607), so the canvas stays at opacity 0 forever, and `DeviceStage.svelte` only sets `fallback = true` when `createStage()` returns null or throws during `onMount` — never after a successful start — while `+page.svelte` destroys `DevicePlaceholder` via `setTimeout(() => (placeholderGone = true), 600)`. So the end state is exactly as described: permanent empty space where the device was. The trigger is genuinely possible, not hypothetical. In three.js 0.187 both `forceContextLoss()` and `forceContextRestore()` are no-ops when `WEBGL_lose_context` is absent, which alone would wedge the stage deterministically. More importantly, for a *synthetic* loss both Blink and WebKit explicitly refuse to retry: `MaybeRestoreContext()` retries on a 1 s timer only when `context_lost_mode_ == kRealLostContext`, and for a synthetic loss it just synthesizes `GL_INVALID_OPERATION` and gives up — so a GPU-process crash, driver TDR, GPU blocklisting or a GPU switch while the stage is asleep means no `webglcontextrestored` ever arrives and no browser-level retry either. This is the exact asymmetry the author already guarded on the start path with `START_WAIT_MS` (L129, 'a driver that never answers'); a real context loss while *awake* self-heals through the browser's own retry, so the asleep path is the one place with no net at either layer. The sleep/wake cycle is on a routine user path: the sticky 100svh stage goes more than a viewport above once the reader reaches `<InstallSection />`, `nearIo` (rootMargin `100% 0px`) reports not-near, and `SLEEP_AFTER_MS` fires after 15 s. Probability is low and the impact is a decorative canvas only (no untrusted input, no security surface), so BUG is the right severity, but it is a real unrecoverable defect, not a style preference. The recommended fix (arm a timer after `forceContextRestore()`, clear `waking` on timeout to allow a retry, clear it in `onRestored()`/`destroy()`, and fall back to `runFallback` after N failures) is sound.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-11)
