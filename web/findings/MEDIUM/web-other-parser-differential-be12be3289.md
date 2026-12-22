# [MEDIUM] countParts() boundary regex can disagree with Bun's MIME parser, skipping the MAX_FORM_PARTS guard

**File:** [`src/lib/server/stt/service.ts`](https://github.com/khromov/vocakey/blob/main/src/lib/server/stt/service.ts#L500-L531) (lines 500, 503, 505, 525, 531)
**Project:** web
**Severity:** MEDIUM  •  **Confidence:** medium  •  **Slug:** `other-parser-differential`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

`countParts()` (L497-507) protects `formData()` from a body packed with tiny parts — the comment at L74-78 states the reason: "4 MiB of empty ones would be some 80,000", and a part "costs the server far more than its bytes". The guard works by extracting the boundary with an ad-hoc regex and counting `--<boundary>` occurrences, then refusing at >32 (L525-527).

The same raw `content-type` string is then handed to Bun at L531 (`new Response(body, { headers: { 'content-type': type } }).formData()`), which parses it with its own (WHATWG/WebKit-derived) MIME parameter parser. The two disagree in at least two ways, and in both the guard is skipped while `formData()` still parses the body:

**(a) Quoted parameter containing `;boundary=`.** The regex at L500 is unanchored and has no notion of quoted strings, so for
`multipart/form-data; name="x;boundary=AAA"; boundary=BBB`
it finds the leftmost `;boundary=` — the one *inside* the quoted value — and yields `AAA"`. A spec parser consumes `name` as a quoted string and reports the boundary as `BBB`. The attacker builds the body with `--BBB` delimiters; `countParts` searches for `--AAA"`, finds nothing, returns `lines - 1 = -1`, and the `> 32` check passes.

**(b) Non-ASCII byte in the boundary.** `Buffer.prototype.indexOf(string)` defaults to **utf8** encoding (L505). Header values are exposed as latin1-ish code units, so a boundary byte of 0xC3 becomes U+00C3 in `line` and is searched for as the two bytes `C3 83`, which never match the single raw byte in the body. Count again falls to 0/-1.

Either way a 4 MiB body with ~80,000 parts reaches `formData()` on the request thread — the same thread that serves the website — which is exactly the cost the guard exists to prevent. Routable by anyone, since the bearer key is published by design.

## Recommendation

Do not re-derive the boundary. Let the platform parse the content-type once and use that single value for both the count and the parse — e.g. extract the boundary via a spec-compliant parameter parser (or by constructing the `Response` first and reading back its normalized type), and search with a byte needle (`Buffer.from(line, 'latin1')`) rather than a string. Fail closed: if no boundary can be extracted, reject with 400 instead of returning 0 and falling through to `formData()`.

## Revalidation

**Verdict:** true-positive

The structural defect is verifiable from the source alone: `countParts()` re-derives the boundary with `/;\s*boundary=(?:"([^"]+)"|([^;\s]+))/i` (L500), returns 0 when that regex finds nothing (L501), and `readForm()` then hands the *same unparsed* header string to Bun at L531 — so any input the regex reads differently from Bun's parser, or cannot read at all, skips the `> MAX_FORM_PARTS` check at L525 while `formData()` still parses the body. The regex is strictly stricter than any conforming MIME parameter parser, and I found an input that needs no assumption about Bun's internals to defeat it: `multipart/form-data; boundary= xyz` (one space after `=`). The alternation cannot start on whitespace and `\s*` cannot consume it because `boundary=` must follow, so the regex fails outright, `countParts` returns 0, and the guard passes — while `type.toLowerCase().startsWith('multipart/form-data')` (L515) still passes and WHATWG MIME parsing yields a usable boundary (U+0020 is a valid quoted-string token code point), as would a naive `indexOf('boundary=')` scan. The attacker controls the body, so whichever boundary Bun derives is the one they use as the delimiter, and ~76,000 parts fit in 4 MiB — the exact cost the comment at L74-78 says the guard exists to prevent, on the thread that also serves the website. Of the finding's own two examples, (b) is well supported — `Buffer.prototype.indexOf(string)` does default to utf8, and this codebase documents elsewhere (key.ts L53-55, `Buffer.from(token, 'latin1')`) that a header value arrives as bytes-one-to-a-character, so a 0xC3 byte becomes U+00C3 and is searched for as `C3 83` — but it depends on Bun re-encoding the header value back to a single byte. Example (a) is the weak one: if Bun extracts the boundary with a naive `indexOf('boundary=')` rather than a spec parser, it reads `AAA"` exactly as the regex does, there is no differential, and the request simply 400s as `missing_file`. I could not settle Bun's extraction statically (its Zig sources are not in this tree and the paths given no longer exist upstream) and I did not run it, but the thesis and the location hold regardless, and the recommendation to fail closed on an unextractable boundary is the right fix.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-14)
