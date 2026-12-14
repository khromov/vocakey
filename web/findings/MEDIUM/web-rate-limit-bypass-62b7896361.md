# [MEDIUM] STT_PER_IP does not bound connections held open by drain(); refusals are free and uncounted

**File:** [`src/lib/server/stt/service.ts`](https://github.com/khromov/vocakey/blob/main/src/lib/server/stt/service.ts#L233-L452) (lines 233, 240, 249, 289, 452)
**Project:** web
**Severity:** MEDIUM  •  **Confidence:** high  •  **Slug:** `rate-limit-bypass`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

The per-address limiter (`#held`, STT_PER_IP) is the service's only per-client control, but it never covers the 60 s drain that follows an early answer.

Three paths leave a connection held while counting nothing:

1. **401 (no key / wrong key)** — `#respond()` returns at L240-243, before `#held` is ever touched. The test at tests/service.test.ts:961 asserts this on purpose ("any number of them leave the address free").
2. **429 (over share)** — L248-252 returns *before* `this.#held.set(address, held + 1)` at L253, so the 3rd+ concurrent request from an address is likewise uncounted.
3. **Every other path** — `release()` runs in `#respond()`'s `finally` (L286-291), and only then does `handle()` call `await drain(request, 60_000)` at L233. The share is given back before the connection is let go of.

`drain()` (L448-461) then keeps reading and discarding the client's body for up to `drainSeconds` (60 s in production). The module comment at L8-9 and L443-446 shows the authors bounded the *duration* of this hold precisely because a trickling client would otherwise hold a connection forever — but nothing bounds the *count*. A single address can open connections as fast as the network allows, each answered 401 instantly and then held for 60 s with an active read pump, while at most 2 are ever charged to `#held`.

At steady state that is (connection rate x 60 s) sockets from one IP, with no key needed. Since CapRover's nginx is shared across apps on the host, exhausting its worker connections degrades more than this service.

## Recommendation

Count drained connections. Either hold the address's share for the lifetime of `handle()` (move `release()` out of `#respond()`'s `finally` into `handle()`, after `drain()`), or keep a separate, cheaper per-address counter for in-flight connections that includes keyless ones, refusing new connections past a small cap. Shortening `drainSeconds` for the 401 case specifically (a device that gets 401 has already sent its body, so it needs far less than 60 s) would also cut the hold.

## Revalidation

**Verdict:** true-positive

All three mechanical claims check out against the source. `#respond()` returns at L240-243 for a bad/absent key before `#held` is ever touched; the 429 at L248-252 returns before the `this.#held.set(address, held + 1)` on L253; and `release()` fires in `#respond()`'s `finally` (L286-291), which completes before `handle()` reaches `await drain(request, this.config.drainSeconds * 1000)` on L233. `drain()` (L448-461) then keeps a reader pump running on the client's body for up to 60 s in production (`DEFAULTS.drainSeconds = 60`), and because `handle()` awaits it, the 401 response is not written until the drain ends, so the socket is held. tests/service.test.ts:961 ('any number of them leave the address free') confirms the keyless path is deliberately uncounted, and the key is public by design, so this is reachable by anyone. Concrete attack: open connections with `Content-Type: multipart/form-data; boundary=x`, `Content-Length: 1000000`, no `Authorization`, then trickle a byte per second — each is answered 401 only after 60 s, and `STT_PER_IP` never sees any of them. Two things bound the real-world damage and the finding does not mention them: the hold gives the attacker no amplification (one attacker socket buys one server socket, the same as a plain slowloris, which Bun's own `idleTimeout: 120` in vite.config.ts permits for longer against any route), and CapRover's nginx buffers request bodies by default, so in the deployed topology the trickle is absorbed by the proxy and the Bun process sees a complete body it drains instantly. I still rate it real: the project's own threat model names 'connections held open', `drainSeconds` exists precisely to bound this, and the count is genuinely unbounded and keyless, so counting drained connections (or shortening the drain for 401s, where the device has already sent its body) is a legitimate fix.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
