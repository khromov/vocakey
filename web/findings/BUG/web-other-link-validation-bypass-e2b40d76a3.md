# [BUG] Off-site links pass the link check: resolved host is never compared, only the pathname

**File:** [`scripts/check-links.mjs`](https://github.com/khromov/vocakey/blob/main/scripts/check-links.mjs#L155-L161) (lines 155, 158, 161)
**Project:** web
**Severity:** BUG  •  **Confidence:** high  •  **Slug:** `other-link-validation-bypass`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

In check(), a reference with no parseable scheme falls to `url = new URL(ref, pageUrl)` (L155) and is then judged purely by `url.pathname` (L157-L161). The host of the resolved URL is never compared with the page's host. A protocol-relative reference such as href="//evil.com/" throws in schemeOf() (no base), so scheme is '', it is not counted as external, and `new URL('//evil.com/', 'http://site/')` resolves to `http://evil.com/` with pathname '/'. fileFor('/') maps that to build/prerendered/index.html, which exists, so check() returns undefined and the link is reported as resolving. The same holds for the backslash form href="/\evil.com" (WHATWG treats `/\` as `//` for special schemes, so it resolves to http://evil.com/) and for any off-site host whose path happens to match a built file, e.g. //evil.com/favicon.ico or //evil.com/docs/hardware/. Browsers follow both forms off-site, so the guard that is supposed to prove 'every link either stays on the site and names a real file, or is an external link' silently blesses links that do neither — and they are not even counted in the `external` tally. scripts/check-server.ts performs exactly this host check for redirects (`if (target.host !== 'site')`, L232), which shows the intended pattern; it is simply absent here.

## Recommendation

After `url = new URL(ref, pageUrl)`, reject anything whose host differs from pageUrl.host (and whose protocol differs), e.g. `if (url.host !== pageUrl.host || url.protocol !== pageUrl.protocol) return `${ref}: leaves the site (${url.origin})`;` before the fileFor() lookup. Mirror the check used in check-server.ts L232.

## Revalidation

**Verdict:** true-positive

Confirmed mechanically. I ran Node's URL parser on the exact inputs: `new URL('//evil.com/')` with no base throws, so `schemeOf()` (L82-88) returns '' and the reference is never counted as external; `new URL('//evil.com/', 'http://site/')` resolves to `http://evil.com/` with host `evil.com` and pathname `/`; the backslash form `/\evil.com` resolves to `http://evil.com/` too, exactly as claimed. In `check()` the `onSite()` test fails (SITE is `https://vocakey.dev/`), `scheme` is falsy so the external branch at L142 is skipped, and control reaches `url = new URL(ref, pageUrl)` at L155. From there only `url.pathname` is used (L157-161): `fileFor('/')` prepends BASE, maps '' to `index.html`, finds it under `build/prerendered`, and `check()` returns undefined. The host of the resolved URL is compared with nothing. So an off-site reference is reported as resolving, is excluded from the `external` tally, and the script's closing line still claims every link resolves. The same holds for `//evil.com/favicon.ico` (pathname `/favicon.ico`, which exists in `build/client`). The intended pattern is present elsewhere in the repo — `check-server.ts` L232 does `target.host !== 'site'` for redirects — and is simply missing here. On exploitability: this is a build-time guard over repo-owned HTML, and I verified the docs pipeline independently rejects such links (`docs.ts` `link()` falls through to the repo-path branch, `fromDocs('//evil.com/')` yields `/evil.com`, `path.posix.isAbsolute` is true, and the build fails with 'points outside the repository'). Nothing in the current build emits a protocol-relative reference. So this is a latent gap that would only bite hand-authored Svelte markup — a genuine defect in the guard's contract, correctly rated BUG rather than a live vulnerability.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
