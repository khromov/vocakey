# [BUG] decodeEntities resolves named character references off Object.prototype

**File:** [`src/lib/server/headings.js`](https://github.com/khromov/vocakey/blob/main/src/lib/server/headings.js#L44-L68) (lines 44, 68)
**Project:** web
**Severity:** BUG  •  **Confidence:** high  •  **Slug:** `other-prototype-chain-lookup`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

NAMED (lines 44-58) is an object literal, so the lookup `NAMED[name] ?? ref` at line 68 finds inherited Object.prototype members. The regex group ([a-zA-Z][a-zA-Z\d]*) matches constructor, toString, valueOf, hasOwnProperty, isPrototypeOf, propertyIsEnumerable and toLocaleString, none of which are nullish, so the ?? fallback never fires and String.replace stringifies the function. I confirmed the semantics directly: NAMED['constructor'] yields 'function Object() { [native code] }'. A heading '## Escape &toString; now' therefore produces plain text 'Escape function tostring() { [native code] } now', an id of 'escape-function-tostring--native-code--now' where GitHub gives 'escape-tostring-now', and the same corrupted string in the 'On this page' list. In a link destination, [x](a&constructor;b) yields the href 'afunction Object() { [native code] }b' (which then fails the existence check and breaks the build). Not XSS — none of those strings contain a quote or angle bracket, and the slugger strips them anyway — but it is wrong output that silently breaks the GitHub anchor parity this module exists to guarantee. The defect is shared with scripts/check-links.mjs, which imports the same decodeEntities (line 17) and applies it across the built site. Currently latent: no docs/*.md contains any character reference at all, which is also why no test catches it.

## Recommendation

Guard the lookup: `if (name) return Object.hasOwn(NAMED, name) ? NAMED[name] : ref;` — or build NAMED with Object.create(null) or a Map so it has no prototype.

## Revalidation

**Verdict:** true-positive

Confirmed by inspection. NAMED (headings.js lines 44-58) is a plain object literal, so it inherits Object.prototype, and line 68 does a bare `NAMED[name] ?? ref`. The capture group is `([a-zA-Z][a-zA-Z\d]*)`, which matches constructor, toString, valueOf, hasOwnProperty, isPrototypeOf, propertyIsEnumerable and toLocaleString — all non-nullish function values, so `??` never falls back to `ref`, and String.prototype.replace stringifies whatever the callback returns. `&constructor;` therefore becomes 'function Object() { [native code] }'. (It correctly notes `__proto__` is unreachable: the regex forbids `_`.) The consequences are as described and are output-correctness, not security: decodeEntities feeds plain() (line 85) which feeds slugger() in headingIds(), so a heading containing a reference gets an id and a 'On this page' label that diverge from GitHub's — exactly the parity this module exists to guarantee — and in a link destination (docs.ts line 118) the mangled href would fail the existence check and break the build. It is not XSS: the stringified function contains no `<`, `>`, `"` or `'`, the slugger strips punctuation from ids, docs.ts's escape() is applied to hrefs/titles/alt text, and TOC text is rendered through Svelte's `{...}`. I also confirmed the defect is shared with scripts/check-links.mjs, which imports the same decodeEntities (line 17) and applies it to every attribute value in the built pages — though docs.ts escapes `&` to `&amp;` on output and replace() does not rescan past a match, so no double-decode arises there today. Currently latent: grep over docs/*.md found no character references at all, and there is no test for headings.js. The suggested fix (Object.hasOwn guard, or Object.create(null) / a Map) is correct.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-08)
