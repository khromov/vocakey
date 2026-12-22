# [BUG] The shutdown handler discards the stop's promise, so any rejection in the teardown aborts the process

**File:** [`src/hooks.server.ts`](https://github.com/khromov/vocakey/blob/main/src/hooks.server.ts#L22-L25) (lines 22, 23, 24, 25)
**Project:** web
**Severity:** BUG  •  **Confidence:** medium  •  **Slug:** `other-unhandled-rejection`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

`const stop = (): void => void stopStt();` (line 22) is registered for SIGTERM, SIGINT and sveltekit:shutdown (lines 23-25). `void` attaches no rejection handler. stopStt() (boot.ts:73-83) awaits service.stop(), which awaits three externally-provided teardowns in sequence (service.ts:191-206): engine.close(), the in-flight #starting, then queue.stop() — which is boss.stop({graceful:false}) followed by sql.close() (queue.ts:84-87). Any of those rejecting produces an unhandled rejection, which Bun treats as fatal by default: the process dies with a non-zero code instead of completing the orderly stop, and boot.ts's `delete slot[KEY]` never runs. Note the ordering limits the worst case: engine.close() is awaited BEFORE queue.stop(), so a queue/SQLite rejection lands after the model threads are already down, and only an engine.close() rejection (the less likely source) would kill the process while a worker is mid-model-run — the exact situation the file's own comment says must not happen. I could not verify bun-boss's rejection behaviour: it is not present in node_modules (the tree is stale).

## Recommendation

Attach a handler: `const stop = (): void => { void stopStt().catch((error) => console.error(`stt: the stop failed: ${error}`)); };`. Separately, consider process.on rather than process.once for the signals — stopStt() is already idempotent, and with `once` a second SIGINT during a slow stop falls through to the default disposition and kills the process outright, which is the one thing the surrounding comment rules out.

## Revalidation

**Verdict:** true-positive

Accurate as stated: `const stop = (): void => void stopStt();` (hooks.server.ts L22) is registered on SIGTERM, SIGINT and sveltekit:shutdown (L23-25), and `void` attaches no rejection handler, so anything that rejects inside `stopStt()` becomes an unhandled rejection — fatal by default in Bun — instead of an orderly stop, and boot.ts's `delete slot[KEY]` is skipped. The teardown chain it awaits is real and unguarded: `SttService.#stop()` (service.ts L191-206) awaits `engine?.close()` and then `queue.stop()`, which is `boss.stop({ graceful: false })` followed by `sql.close()` (queue.ts L85-88), neither wrapped. The finding's ordering observation is also correct and is the honest framing of the worst case: `engine.close()` is awaited before `queue.stop()`, so a queue/SQLite rejection lands after the model threads are already down, and only an `engine.close()` rejection would kill the process while a worker is mid-model-run. Its one imprecision is minor — the middle await, `this.#starting?.catch(() => {})` (L203), is already caught and cannot reject, so two of the three steps are at risk, not three. I could not prove a trigger either: `engine.close()` is carefully written (a worker that exits during the stop still resolves the wait via `lost()` → `slot.stopped?.()`), and bun-boss is absent from node_modules so its rejection behaviour is unverifiable here, exactly as the finding admits. That keeps this latent, and the blast radius is confined to shutdown (at worst an ONNX teardown error and a non-zero exit while Docker is killing the container anyway) — BUG is the right level, and the one-line `.catch` is worth adding to a path the file's own comment says must not be cut short.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
