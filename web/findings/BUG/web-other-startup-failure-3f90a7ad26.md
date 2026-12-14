# [BUG] readFirmware() guards readdir but not stat/read, so one odd directory entry stops the whole server

**File:** [`src/lib/server/front.ts`](https://github.com/khromov/vocakey/blob/main/src/lib/server/front.ts#L104-L115) (lines 104, 113, 115)
**Project:** web
**Severity:** BUG  •  **Confidence:** high  •  **Slug:** `other-startup-failure`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

Only fs.readdirSync is inside the try/catch (lines 104-108), which deliberately degrades a missing firmware folder to 'no firmware, site still serves'. fs.statSync (line 113) and fs.readFileSync (line 115) are not guarded. A dangling symlink, a file removed between the readdir and the stat, or an entry the process cannot read throws out of readFirmware(), out of front() (line 194), out of the Bun.serve wrapper installed by instrumentation.server.ts, and Bun.serve is never called — the ENTIRE site fails to boot, not just the firmware. The blast radius is strictly worse than the case the code already handles defensively, which shows the resilience was intended. Secondary note: statSync follows symlinks, so anything symlinked into the folder is hashed and served under its link name; not externally reachable, since the folder is built by CI, but worth knowing given the name allowlist is the only other gate.

## Recommendation

Wrap the per-entry body (lines 112-127) in try/catch and `continue` on failure, logging the skipped name so a bad entry is visible but not fatal. Consider fs.lstatSync to skip symlinks outright.

## Revalidation

**Verdict:** true-positive

The asymmetry and the blast radius both check out. In readFirmware() only `fs.readdirSync` sits inside the try/catch (lines 104-108), which deliberately degrades a missing firmware folder to an empty map — the FrontOptions doc at line 35 even says 'It may be missing'. The per-entry `fs.statSync(file)` (line 113) and `fs.readFileSync(file)` (line 115) are unguarded, and statSync without `throwIfNoEntry:false` throws on ENOENT, so a dangling symlink, an entry unlinked between the readdir and the stat, or an unreadable entry throws. I traced the propagation: readFirmware is called from front() at line 194, front() is invoked inline as the argument to the wrapped `serve(...)` in src/instrumentation.server.ts, and adapter-bun's bundled runtime calls `const server = Bun.serve(options)` at module top level with no try/catch (confirmed in the cached @sveltejs/adapter-bun@1.0.3 src/index.js:58). So the throw escapes module evaluation and the whole site fails to boot — strictly worse than the missing-folder case the code already defends against, which is what makes this a defect rather than a style note. The statSync-follows-symlinks remark is also accurate. Reachability is effectively nil: build/client/firmware/ is produced by tools/web_firmware.py assemble plus scripts/compress.ts inside the image build, contains only the four .bin parts and their .gz/.br copies (and the .gz/.br names are filtered out by the line-111 regex check before any stat), and the server runs as root over root-owned files. No attacker can place an entry there. Confirmed as a real robustness gap with no exploit path; the suggested per-entry try/catch with `continue` (and lstatSync to skip symlinks) is the right fix.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
