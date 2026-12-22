# [BUG] Firmware ETag and Last-Modified are frozen at startup while the bytes are read at send time

**File:** [`src/lib/server/front.ts`](https://github.com/khromov/vocakey/blob/main/src/lib/server/front.ts#L115-L189) (lines 115, 122, 125, 126, 187, 189)
**Project:** web
**Severity:** BUG  •  **Confidence:** high  •  **Slug:** `other-stale-cache-validator`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

readFirmware() computes the content hash once (line 115) and stores lastModified/mtime from the startup stat (lines 125-126), but Variant.file is Bun.file(path) (line 122) — a lazy path handle whose bytes are read when the response is streamed (line 189). Metadata and payload can therefore diverge: if a firmware file is replaced while the server runs, the server sends the NEW bytes under the OLD ETag and Last-Modified, and fresh() (line 187) answers 304 to any client still holding the old tag, so that client keeps the stale firmware indefinitely. Content-Length is not affected (Bun derives it from the file at send time), which makes the mismatch harder to notice. This contradicts the module's own stated contract ('as it is when the server starts', line 14) — it actually implements 'metadata as at start, bytes as at send'. For the device this is the mismatched-part hazard in the threat model: a bootloader or partition table out of step with the app can brick the board or move NVS, which holds the owner's Wi-Fi password and API key. NOT reachable in the deployed image: the firmware is baked in at Dockerfile lines 44-52 and every release is a new container. It is reachable for anyone running `bun ./build` over a firmware folder refreshed in place, which is the tools/release.sh workflow.

## Recommendation

Either read each file into memory at startup and serve the buffer, so the bytes and the validator cannot diverge (the four parts plus copies are only a few MB), or stat each file per request and compare size/mtimeMs against the snapshot, re-reading or failing on a mismatch.

## Revalidation

**Verdict:** true-positive

The mechanism is real and I verified it line by line. readFirmware() hashes the bytes once at startup with `fs.readFileSync(file)` (line 115) and snapshots `lastModified`/`mtime` from the startup `fs.statSync` (lines 125-126), but stores `Bun.file(file)` (line 122) — a lazy, path-backed handle, not the bytes. serveFirmware() passes that handle to `new Response(variant.file, {headers})` (line 189), so Bun opens and streams the file at send time, while `etag` and `last-modified` come from the frozen snapshot, and `fresh()` (line 187) answers 304 against the stale tag. That genuinely contradicts the module's own stated contract at line 14 ('as it is when the server starts'): it is metadata-at-start, bytes-at-send. Two corrections to the finding's reachability analysis, both of which narrow it further. First, its 'NOT reachable in the deployed image' caveat is right and I confirmed why: the Dockerfile bakes the parts in with `COPY build build`, runs scripts/compress.ts at image-build time, and every release is a new container, so build/client/firmware/ is immutable for the life of the process. Second, the one scenario it does claim is reachable is wrong — tools/release.sh writes into web/static/firmware/ (its own header says so), a source folder that only reaches build/client/ through a full `bun run build`, which recreates build/ and implies a server restart. So the stale-validator window only opens if someone hand-copies parts into build/client/firmware/ underneath an already-running `bun ./build`. There is no untrusted party anywhere in this path and no attack to describe; I am recording it as a confirmed correctness defect at the lowest severity, not a security issue. The suggested fix (read the four parts into memory at startup, or re-stat per request and compare against the snapshot) would make the module match its documented contract.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
