# [BUG] fileFor() can validate a link against a file outside the build directory

**File:** [`scripts/check-links.mjs`](https://github.com/khromov/vocakey/blob/main/scripts/check-links.mjs#L58-L93) (lines 58, 93)
**Project:** web
**Severity:** BUG  •  **Confidence:** medium  •  **Slug:** `path-traversal`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

fileFor() percent-decodes the pathname (`decodeURIComponent(pathname.slice(BASE.length))`, L93) and hands the result straight to onDisk(), which does `path.join(dir, rel)` with no containment check (L58). The WHATWG URL parser already collapses literal `..` and whole-segment `%2e%2e`, but it does not decode `%2f`, so a reference containing encoded slashes survives: from a page at /docs/hardware/, href="%2e%2e%2f%2e%2e%2f%2e%2e%2f%2e%2e%2f%2e%2e%2fpackage.json" yields url.pathname '/docs/hardware/%2e%2e%2f.../package.json', which decodeURIComponent turns into '../../../../../package.json' and path.join resolves to web/package.json — outside build/. existsSync() succeeds, so the checker reports the link as resolving, while the real server would 404 it. The effect is a false pass in the link check (and existence-probing of paths outside the build), not a server-side read, since only existsSync/statSync are called. Input is repo-owned build output, so this is a robustness bug in the guard rather than an attacker-reachable traversal.

## Recommendation

After resolving, assert containment: compute `const full = path.resolve(dir, rel)` and require `full === dir || full.startsWith(dir + path.sep)` before existsSync; alternatively reject any decoded rel whose normalized form starts with '..' or is absolute, as the GitHub branch already does at L150.

## Revalidation

**Verdict:** true-positive

Confirmed mechanically, and the subtle part of the reasoning holds up. I ran the WHATWG parser on both forms: `new URL('%2e%2e/%2e%2e/package.json', 'http://site/docs/hardware/')` IS collapsed to `/package.json`, because whole-segment `%2e%2e` is treated as a double-dot segment — but `new URL('%2e%2e%2f%2e%2e%2f%2e%2e%2f%2e%2e%2fpackage.json', 'http://site/docs/hardware/')` is not, because `%2f` is never decoded to a separator, so the whole thing stays one opaque segment and `url.pathname` is `/docs/hardware/%2e%2e%2f...%2fpackage.json`. `fileFor()` then does `decodeURIComponent(pathname.slice(BASE.length))` (L93), which yields `docs/hardware/../../../../package.json`, and hands it to `onDisk()` (L58), which does a bare `path.join(dir, rel)` with no containment assertion and an `existsSync`/`statSync` on the result — resolving outside `build/`. The consequence is as stated: a false pass (the real server would 404 that path, since Bun/SvelteKit do not decode `%2f` into a separator either) plus existence probing outside the build tree; only `existsSync`/`statSync` are called, so there is no read. This is a different location and a different mechanism from F2 (percent-decoding plus unguarded join in `fileFor`/`onDisk`, versus the missing host comparison in `check()`), with a different fix, so I am not treating it as a duplicate. Attacker reachability is nil today: input is repo-owned build output, and I verified `docs.ts` independently rejects the encoded form — `decodeURI` leaves `%2f` encoded, so `fromDocs()` produces the literal `docs/..%2f..%2fpackage.json`, `fs.existsSync` fails and the build errors with 'does not exist'. Correctly rated BUG: a robustness hole in a guard, not a traversal in the product.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
