# [BUG] Link anchors are matched without percent-decoding, diverging from the link checker that is meant to agree

**File:** [`src/lib/server/docs.ts`](https://github.com/khromov/vocakey/blob/main/src/lib/server/docs.ts#L132-L172) (lines 132, 156, 162, 172)
**Project:** web
**Severity:** BUG  •  **Confidence:** high  •  **Slug:** `other-logic-bug`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

splitHash() (line 132) returns the fragment exactly as written, and it is tested against the slugger's decoded anchor sets at lines 156, 162 and 172. scripts/check-links.mjs, which headings.js header documents as needing 'the same answer', percent-decodes before the identical comparison (decodeURIComponent at lines 147 and 160). A link of the form [x](hardware.md#st%C3%B6d) — exactly what GitHub produces when copying a heading link whose text is non-ASCII — therefore fails the docs build with 'no heading for hardware.md#st%C3%B6d', while the built-site checker would accept it. Note docs.ts already percent-decodes the path half (decodeURI at line 139) but not the fragment, so the inconsistency is within this function too. The failure mode is fail-closed (a broken build, not a broken page), so impact is limited to rejecting valid author input.

## Recommendation

Percent-decode the hash in a try/catch, mirroring the existing decodeURI(file) handling at lines 137-143, before the anchors.has()/anchorsOf().has() tests, while continuing to emit the original encoded form in the href.

## Revalidation

**Verdict:** true-positive

Confirmed by reading both sides. In docs.ts, `splitHash()` (line 280-283) returns `href.slice(i+1)` with no decoding, and that raw fragment is tested against decoded anchor sets at line 120 (`anchors.has(href.slice(1))`), line 156 (`anchorsOf('README.md').has(hash)`), line 162 (`other.anchors.has(hash)`) and line 172 (`anchorsOf(target).has(hash)`). The anchor sets come from headings.js `slugger()` applied to `plain(heading.tokens)`, i.e. fully decoded Unicode text, so a heading 'Stöd' yields the id `stöd`. Nothing upstream percent-decodes: marked's link tokenizer only trims and unescapes backslash punctuation, and docs.ts's `decodeEntities(written)` at line 118 handles character references, not percent-escapes. scripts/check-links.mjs, whose header in headings.js says the two must give 'the same answer', does decode: `decodeURIComponent(gh[3] ?? '')` at line 147 for REPO/blob links and `decodeURIComponent(url.hash.slice(1))` at line 160 for on-site links. So `[x](hardware.md#st%C3%B6d)` — the form a browser's address bar gives when copying a GitHub heading link with non-ASCII text — is rejected by the docs build with 'no heading for hardware.md#st%C3%B6d' while the checker would accept the emitted href. The internal inconsistency the finding notes is also real: line 139 already applies `decodeURI(file)` to the path half but nothing to the fragment. I confirmed this is currently latent — no docs/*.md contains a percent-encoded anchor (the only `%` hit is a query string in an external GitHub issue URL, which short-circuits at the `schemeOf` branch before splitHash). I am keeping BUG and noting one framing correction: because the failure is a thrown 'Broken links in the docs' at build time, the two checkers never actually disagree on a shipped artifact — the real cost is fail-closed rejection of valid author input, with no security impact. The recommended fix (decode the hash in a try/catch, mirroring lines 137-143, while emitting the original encoded form in the href) is correct.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-12)
