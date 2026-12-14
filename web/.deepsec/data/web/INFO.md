# web

## What this codebase does

One Bun server (SvelteKit 3 + adapter-bun, Svelte 5 runes) published at https://vocakey.dev/. Three jobs in one process:

- the marketing and docs site, fully prerendered at build time (three.js device stage; docs pages rendered from the repo's `docs/*.md` by `src/lib/server/docs.ts`);
- the browser firmware installer: ESP Web Tools over Web Serial, with firmware parts served from `build/client/firmware/` and `static/manifest.json` pointing at their flash offsets;
- a free, OpenAI-compatible transcription API (`POST /v1/audio/transcriptions`, plus `GET /v1/health` and `GET /v1/whoami`) that runs Cohere Transcribe 2.0 Nano (ONNX, 4-bit) on the CPU in worker threads.

Request path: `src/routes/v1/**` → `SttService` (`src/lib/server/stt/service.ts`) → a bun-boss queue on in-memory SQLite (`queue.ts`) → engine slots, one worker thread each (`engine.ts`, `slot.ts`, `worker.ts`). `src/instrumentation.server.ts` wraps `Bun.serve` with `src/lib/server/front.ts` to add cache/charset headers and to serve the firmware folder. Deployed as a Debian/Bun image (`Dockerfile`) behind CapRover's nginx. No database, no accounts, no cookies; nothing persisted but the downloaded model under `/data/model`.

## Auth shape

- `src/lib/server/stt/key.ts`: one shared bearer key that every VocaKey firmware carries, stored base64 (`VOCAKEY_KEY_B64`), replaceable by the `VOCAKEY_KEYS` env list. `Keys.accepts()` compares SHA-256 digests with `timingSafeEqual`; it is checked first in `#respond()`, before queueing or per-address accounting.
- No session, login, cookie or role exists anywhere. SvelteKit's CSRF origin check is deliberately disabled (`csrf.trustedOrigins: ['*']` in `vite.config.ts`).
- Abuse control stands in for authorization: `perAddress` in-flight requests (`STT_PER_IP`, default 2), `#full()` admission against `slots + queueMax`, 4 MiB body, 120 s of audio, 32 form parts, 60 s drain cap.
- The client address comes from `clientAddress()` (`address.ts`) over adapter-bun's `ADDRESS_HEADER=X-Forwarded-For` with `XFF_DEPTH=1`; a missing header buckets all such clients as `unknown`.
- `/v1/health` and `/v1/whoami` are intentionally keyless and tell nothing about other clients.

## Threat model

- Anonymous internet traffic. The bearer key is public by design, so assume every request can present it; the real risk is resource abuse of a free CPU-bound service — queue starvation, slot pinning, memory growth, connections held open.
- Untrusted binary input parsed in-process: multipart bodies and WAV headers (`service.ts`, `wav.ts`) run on the same thread that serves the website; full decoding belongs on the engine thread only.
- Proxy-header trust: anything that makes `ADDRESS_HEADER`/`XFF_DEPTH` wrong collapses per-address limits into one bucket, or lets a client choose its own bucket.
- Firmware integrity and freshness: a cached or mis-served firmware part, or a changed manifest offset, can brick a device or blank its NVS (which holds the owner's Wi-Fi password and API key).
- Supply chain and runtime: the model is fetched at run time from huggingface.co pinned by repo, commit and SHA-256; `onnxruntime-node`'s postinstall must stay unrun; the container runs as root on port 80 with a persistent `/data` mount.
- Privacy promise: a recording lives in memory only for the life of its job; no address, header, recording or transcript may reach the log, and there is no per-request log line.

## Project-specific patterns to flag

- Heavy work moved onto the request thread in `service.ts` (notably calling `decodeWav()` there), or removal of `drain()` / its `drainSeconds` cap on early answers.
- Admission and counting drifting apart: an `await` inserted between `#full()` and `this.#jobs.set(...)`, or a `release()` / `#held` path that can leak an address's share.
- New logging that names an address, an `Authorization` header, a recording or a transcript, or any per-request line beyond the five-minute `summarise()` summary.
- New routes or form handling that assume SvelteKit's CSRF check (it is off), or responses that set their own `Cache-Control` and so bypass `front.ts`'s `no-cache` on pages, `manifest.json` and firmware.
- Escaping or link-scheme changes in `src/lib/server/docs.ts` (its output is injected with `{@html}`), and path handling in `front.ts`'s firmware serving (the name regex, `decodeURIComponent`) that could reach outside the firmware folder.

## Known false-positives

- `VOCAKEY_KEY_B64` in `key.ts` is a deliberately published shared key, not a leaked secret; keeping it base64-only is the stated convention.
- `csrf: { trustedOrigins: ['*'] }` is intentional: no cookies, no login, no form actions, and devices send no `Origin`.
- `/v1/whoami` echoing `X-Forwarded-For` only tells a caller about its own request; it is the post-deploy check for `XFF_DEPTH`.
- `sql.unsafe('PRAGMA database_list')` in `queue.ts` is a constant string, not injection.
- Docs pages use `{@html}` on HTML built at build time from repo-owned Markdown, with raw HTML escaped and every link checked and scheme-restricted.
- Running as root, binding port 80 and the `/data/model` mount in `Dockerfile` are CapRover's deployment shape, not privilege creep.
- `fetch()` to huggingface.co in `model.ts` is the pinned model download (size and SHA-256 verified, written to a temp name then renamed).
- The unbounded wait in the queue is a deliberate owner decision: the server sets no deadline, and the device gives up after 60 s.
