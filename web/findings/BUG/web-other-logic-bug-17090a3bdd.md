# [BUG] The 20 s server-start deadline cannot fire: the loop blocks in an untimed reader.read()

**File:** [`scripts/check-server.ts`](https://github.com/khromov/vocakey/blob/main/scripts/check-server.ts#L82-L88) (lines 82, 84, 88)
**Project:** web
**Severity:** BUG  •  **Confidence:** high  •  **Slug:** `other-logic-bug`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

The startup loop is `while (!origin && Date.now() < deadline) { const { value, done } = await reader.read(); ... }` (L82-L88). The deadline is only evaluated between reads, and `reader.read()` on the child's stdout has no timeout, so it stays pending for as long as the child neither writes to stdout nor exits. A child that starts and then hangs before printing 'Listening on' (a wedged import, a blocking native load, an adapter change that writes the banner to stderr instead of stdout) leaves the script blocked forever: the `deadline` never takes effect, the 'the server did not start' branch at L90 is never reached, and the finally block never runs so the child is never killed. In CI this turns a clear failure into a job that hangs until the runner's global timeout, and the same script gates publishing the image (deploy.yml runs it via `docker exec site`), so the hang happens with a container left running. Note the failure modes that *do* work — a crash closes stdout and `done` ends the loop — which is probably why this has not been noticed.

## Recommendation

Race the read against the deadline, e.g. `const next = await Promise.race([reader.read(), Bun.sleep(deadline - Date.now()).then(() => null)]); if (next === null) break;`, or wrap the whole startup block in an AbortSignal.timeout and cancel the reader when it fires. Kill the child on that path before exiting.

## Revalidation

**Verdict:** true-positive

This is a straightforward and real control-flow bug, confirmed by reading L74-95 in full. The loop is `while (!origin && Date.now() < deadline) { const { value, done } = await reader.read(); ... }`. `deadline` is evaluated only at the top of each iteration, and `reader.read()` on the child's piped stdout has no timeout, no AbortSignal and no race — it stays pending indefinitely while the child is alive and silent. So the 20 s budget bounds nothing: a child that starts and then wedges before printing the banner (a hung import, a blocking native load such as onnxruntime, or an adapter change that writes 'Listening on' to stderr — note stderr is `'inherit'`, not piped, so it would never be matched) blocks forever. The error branch at L90-94 is unreachable in that state, and crucially the whole startup block sits *outside* the `try { ... } finally { child?.kill(); }` that begins at L178, so the spawned server is never killed either. The failure modes that do terminate — a crash or a clean exit closing stdout, giving `done: true` and the `break` at L85 — are presumably why this has gone unnoticed. The path is live in CI: `.github/workflows/deploy.yml` L258 runs `bun run check:server` with no `--url` in the `site` job, so it takes the spawn branch (the in-image run at L399 passes `--url` and is unaffected), and the `assemble`/image job declares `needs: [firmware, site]`, so a hang there stalls the pipeline until the runner's global timeout rather than failing fast. Not a security issue — correctly filed as BUG — but a genuine defect with the fix the finding gives (race the read against the deadline, or an AbortSignal.timeout, and kill the child on that path).

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
