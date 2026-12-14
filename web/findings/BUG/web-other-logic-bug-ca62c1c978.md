# [BUG] A throw anywhere in the stop path memoises a rejected promise and leaves the service registered

**File:** [`src/lib/server/stt/boot.ts`](https://github.com/khromov/vocakey/blob/main/src/lib/server/stt/boot.ts#L76-L80) (lines 76, 78, 79, 80)
**Project:** web
**Severity:** BUG  •  **Confidence:** low  •  **Slug:** `other-logic-bug`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

`stopStt()` memoises the whole shutdown in `running.stopping` (L76-81). If `running.service.stop()` rejects — it awaits `engine?.close()` (service.ts L201) and `queue.stop()` (service.ts L204, which calls `boss.stop()` then `sql.close()`) — then:

- `await running.booting` never runs, so a boot still in flight is not waited for;
- `delete slot[KEY]` never runs, so `sttService()` keeps returning a half-stopped service and `startStt()` (L54-55) keeps handing it back instead of creating a new one;
- `running.stopping` stays a rejected promise, so every later `stopStt()` call rejects immediately without retrying anything.

The caller discards it: `hooks.server.ts` registers `const stop = (): void => void stopStt()` on SIGTERM, SIGINT and `sveltekit:shutdown`. A rejected, unhandled promise in Bun terminates the process — during precisely the window the design forbids ending it, since engine.ts L218-219 notes "a process that ends in the middle of a model run takes ONNX Runtime down under it". The shutdown contract in AGENTS.md ("Nothing may end the process before `stopStt()` is done") depends on this path not throwing, but nothing enforces that.

## Recommendation

Make the stop path total: wrap each step in `try/catch` (or `await ...catch(log)`) inside the async IIFE so `delete slot[KEY]` and `await running.booting` always run, and attach a `.catch()` at the `void stopStt()` call sites in `hooks.server.ts` so a failure logs rather than taking the process down mid-model-run.

## Revalidation

**Verdict:** true-positive

Every code property claimed is exactly right. `running.stopping ??= (async () => { ... })()` (boot.ts L76-81) memoises the whole teardown, and the three statements after `await running.service.stop()` — `await running.booting`, the `slot[KEY] === running` test and `delete slot[KEY]` — are unreachable if that await rejects, leaving a half-stopped service registered that `sttService()` and `startStt()` (L41, L53-55) will keep handing out, and leaving `running.stopping` a permanently rejected promise that every later call re-throws without retrying. Nothing in `SttService.#stop()` (service.ts L191-206) is wrapped: it awaits `engine?.close()` and `queue.stop()`, and `queue.stop()` is `boss.stop({graceful:false})` then `sql.close()` (queue.ts L85-88), both third-party. The sole caller discards the promise (`void stopStt()` in hooks.server.ts L22), so a rejection surfaces as an unhandled rejection, which Bun treats as fatal — during the one window engine.ts L215-219 says the process must not end in. I could not prove a concrete trigger: `engine.close()` is well-guarded (a worker that exits mid-close still resolves the wait through `lost()` → `slot.stopped?.()`, and `#starting` is already `.catch`-ed at L203), and bun-boss is not installed in this tree (node_modules is stale) so I could not inspect `boss.stop()` or Bun's `sql.close()` for rejection paths. That leaves this a latent robustness defect rather than a demonstrated failure, which matches BUG severity and the finding's own low confidence; the 'must not throw' assumption is simply unenforced in a path the design documents as must-complete, and the fix (try/catch per step so the cleanup always runs) is trivial.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
