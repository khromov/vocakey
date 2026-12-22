# [BUG] Unknown doc slugs return 500 instead of 404 in the deployed container

**File:** [`src/routes/docs/[slug]/+page.server.ts`](https://github.com/khromov/vocakey/blob/main/src/routes/docs/[slug]/+page.server.ts#L12-L13) (lines 12, 13)
**Project:** web
**Severity:** BUG  •  **Confidence:** medium  •  **Slug:** `other-logic-bug`

## Owners

**Suggested assignee:** `stanislav.khromov+github@gmail.com` _(via last-committer)_

## Finding

`load()` calls `renderDoc(params.slug)`, and `renderDoc` (src/lib/server/docs.ts:292) runs `rendered ??= renderAll()` BEFORE it checks `isDocSlug(slug)`. `renderAll()` begins with a guard that throws unless the process is running inside a repository checkout: `const ROOT = path.resolve(process.cwd(), '..')` (docs.ts:43) followed by `if (!fs.existsSync(path.join(ROOT, 'web/package.json'))) throw new Error(...)` (docs.ts:84).

In the image the server runs as `CMD ["bun", "./build"]` with `WORKDIR /app` (Dockerfile:14,67), so `process.cwd()` is `/app`, `ROOT` is `/`, and `/web/package.json` does not exist. Known slugs are served from `build/prerendered/` and never reach this code, but any other slug falls through adapter-bun's route table into the SvelteKit handler, matches `docs/[slug]`, and throws — so `error(404, 'Not found')` on line 13 is unreachable in production and the client gets a 500 "Internal Error" page instead. Because `rendered ??=` only memoises on success, the throw repeats on every such request.

The bug is environment-dependent, which is why nothing catches it: `bun run preview`, `bun run start`, `e2e/site.ts` and `scripts/check-server.ts` all start the build from `web/`, where `ROOT` *is* the repo root and `renderAll()` succeeds and correctly 404s. `scripts/check-server.ts:239` only probes a top-level path (`/no-such-page-<ts>/`), never a `/docs/<junk>/` one, so CI's 404 assertion passes while the container misbehaves.

No information is disclosed (SvelteKit's production error body is just `{"message":"Internal Error"}`; the path only reaches the console log), so this is a correctness/observability defect rather than a security one: crawlers and link checkers hitting stale or mistyped `/docs/*` URLs get 500s instead of 404s, and real server faults become indistinguishable from typos in monitoring.

## Recommendation

Check the slug before doing any work: make `renderDoc` return `undefined` for a non-slug first, e.g. `export function renderDoc(slug: string) { if (!isDocSlug(slug)) return undefined; rendered ??= renderAll(); return rendered.get(slug); }`. That alone makes the 404 path correct everywhere. Optionally also guard the route with `if (!isDocSlug(params.slug)) error(404, 'Not found')` in `load`, and add a `/docs/<junk>/` probe to `scripts/check-server.ts` so the image is held to it (the existing probe at line 239 only covers top-level paths).

## Revalidation

**Verdict:** true-positive

Confirmed end to end. `renderDoc()` (docs.ts L292-295) runs `rendered ??= renderAll()` before `isDocSlug(slug)`, and `renderAll()`'s first statement throws unless `path.join(path.resolve(process.cwd(), '..'), 'web/package.json')` exists (L43, L84-86). The image sets `WORKDIR /app` and `CMD ["bun", "./build"]` (Dockerfile L14, L67), so `process.cwd()` is `/app`, ROOT is `/`, and `/web/package.json` is absent — the Debian image copies only package.json, bun.lock, build, three scripts and key.ts. Unknown slugs do reach this code: root `+layout.ts` sets `prerender = true`, but SvelteKit 3.4.1 only treats `prerender` specially while `state.prerendering` is set (runtime/server/page/index.js L87-98) — at run time a prerenderable page is simply SSR'd — so `/docs/junk/` misses adapter-bun's prerendered table, matches `docs/[slug]`, runs `load`, and throws a plain Error, which SvelteKit turns into a 500, never reaching `error(404, 'Not found')` on +page.server.ts L13. And because `rendered ??=` memoises only on success, every such request repeats the throw. The environment dependence explains why nothing catches it: `bun run preview`, `bun run start` and e2e/site.ts all spawn `build/index.js` with the cwd inherited from `web/` (e2e/site.ts L21-24 passes no `cwd`), where ROOT really is the repo root and `renderAll()` succeeds and 404s correctly; and scripts/check-server.ts:239 probes only `${BASE}/no-such-page-<ts>/`, a top-level path that matches no route at all. Impact is correctness and observability, not security — SvelteKit's production body is just 'Internal Error' and only the console log sees the path — so BUG is the right severity, and the suggested fix (check `isDocSlug` before `renderAll()`, plus a `/docs/<junk>/` probe in check-server.ts) addresses it.

## Recent committers (`git log`)

- Stanislav Khromov <stanislav.khromov+github@gmail.com> (2026-12-08)
