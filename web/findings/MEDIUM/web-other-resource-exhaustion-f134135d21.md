# [MEDIUM] Admission control does not bound in-flight uploads; only the per-address limit does

**File:** [`src/lib/server/stt/service.ts`](https://github.com/khromov/vocakey/blob/main/src/lib/server/stt/service.ts#L297-L488) (lines 297, 298, 354, 377, 488)
**Project:** web
**Severity:** MEDIUM  •  **Confidence:** medium  •  **Slug:** `other-resource-exhaustion`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

`#full()` (L376-378) is the service's one global admission gate, and `#transcribe()` checks it at L297 specifically so that a refused request never has its upload read ("a queue that is full already answers at once, and the upload is not looked at"). But `#full()` counts `#jobs`, and a job is only created *after* `#take()` has buffered the whole body (L298, L318). So the gate is dead weight whenever the queue is not already full: at an idle server, every request from every address passes it and proceeds to buffer up to 4 MiB.

The only thing bounding concurrent uploads is `perAddress` (default 2), so in-flight upload memory scales with the number of distinct client addresses rather than with `slots + queueMax` (21). Each upload holds several copies at once: `chunks[]` accumulating in `readBody` (L470-487), the contiguous `new Uint8Array(size)` copy (L488-494) alive while `formData()` parses, the parsed `file` Blob, and finally `new Uint8Array(await file.arrayBuffer())` (L354) — roughly 8-12 MiB resident per 4 MiB upload.

About 45 source addresses (2 x 45 x ~12 MiB) is enough to approach 1 GB of transient heap on a 2-core container that already peaks near 0.7 GB with the model loaded. Unlike the queue, nothing refuses these before the bytes are read.

## Recommendation

Add a global counter of requests currently inside `#take()` and refuse (503) past a cap tied to the configured memory budget — e.g. `slots + queueMax` in-flight uploads — incremented before `readForm()` and released in a `finally`. Reducing the copy count would also help: parse the multipart stream incrementally, or at least avoid the extra `new Uint8Array(size)` concatenation by handing the chunk list straight to the parser.

## Revalidation

**Verdict:** true-positive

Verified: `#full()` (L376-378) counts `#jobs`, and a job is only inserted at L318, after `#take()` → `readForm()` → `readBody()` has buffered the entire upload; the pre-upload check at L297 therefore only bites when the queue is already saturated, and at an idle server every request from every address proceeds to buffer up to 4 MiB. The only thing bounding concurrent uploads is `perAddress` (2), so in-flight upload memory scales with distinct client addresses, not with `slots + queueMax`. The copy count is as described: `chunks[]` is still live while `new Uint8Array(size)` is built (L488-494), that contiguous buffer stays alive through `formData()`, and `#take()` then does `new Uint8Array(await file.arrayBuffer())` at L354 — roughly 8-16 MiB resident per 4 MiB upload. A trickling client makes it worse than the finding states: `readBody` holds its accumulated chunks for as long as the body keeps arriving, bounded only by Bun's 120 s idle timeout, so an attacker can park ~4 MiB per connection nearly indefinitely, two per address. Against a 2-core container whose model alone peaks near 0.7-1.3 GB, a few dozen source addresses is enough to matter, and nothing refuses these before the bytes are read. Mitigating context the finding omits: `maxRequestBodySize: 8 MiB` in vite.config.ts caps what Bun will read at all, and nginx's default request buffering in front absorbs trickling clients (shifting the parked bytes to the proxy), so the practical attack is a burst of complete 4 MiB uploads from many IPs rather than a cheap slow-drip. The gap is real either way — there is no global in-flight-upload counter anywhere in the service — so MEDIUM stands.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
