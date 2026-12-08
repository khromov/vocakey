// Every link in the built site resolves: `npm run check:links`, after `npm run build`, with the same BASE_PATH.
//
// For every page in build/: each href, src and srcset that stays on the site must name a file in build/ (a folder:
// its index.html), and an anchor must be an id on the page it names. A link into the repository on GitHub
// (REPO/blob/main/…, REPO/tree/main/…) must name a file or folder that exists in this checkout. Other sites are not
// fetched. The firmware image is CI's to add, after the build, so firmware/ is not checked.
//
// The docs' own links are checked as the docs are rendered (src/lib/server/docs.ts); this checks what came out.

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const WEB = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BUILD = path.join(WEB, 'build');
const ROOT = path.resolve(WEB, '..');
const BASE = `${process.env.BASE_PATH ?? ''}/`;
// The site's and the repository's addresses, from the one place they are kept
const siteTs = fs.readFileSync(path.join(WEB, 'src/lib/site.ts'), 'utf8');
const constant = (name) => siteTs.match(new RegExp(`export const ${name} = '([^']+)'`))?.[1] ?? '';
const SITE = constant('SITE');
const REPO = constant('REPO');
const escapeRe = (s) => s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
const IN_REPO = new RegExp(`^${escapeRe(REPO)}/(blob|tree)/main/([^#?]+)`);

if (!SITE || !REPO) {
	console.error('check-links: SITE or REPO not found in src/lib/site.ts');
	process.exit(1);
}
if (!fs.existsSync(path.join(BUILD, 'index.html'))) {
	console.error('check-links: no build/index.html; run npm run build first');
	process.exit(1);
}

/** Every file under a folder, as paths relative to it. */
function walk(dir, rel = '') {
	return fs.readdirSync(path.join(dir, rel), { withFileTypes: true }).flatMap((e) => {
		const r = path.posix.join(rel, e.name);
		return e.isDirectory() ? walk(dir, r) : [r];
	});
}

const pages = walk(BUILD).filter((f) => f.endsWith('.html'));
const html = new Map(pages.map((f) => [f, fs.readFileSync(path.join(BUILD, f), 'utf8')]));
const ids = new Map([...html].map(([f, s]) => [f, new Set([...s.matchAll(/\sid="([^"]+)"/g)].map((m) => m[1]))]));

const decode = (s) => s.replace(/&amp;/g, '&').replace(/&quot;/g, '"').replace(/&#39;/g, "'");

/** The page file a site path names, or undefined. */
function fileFor(pathname) {
	if (!pathname.startsWith(BASE)) return undefined;
	let rel = decodeURIComponent(pathname.slice(BASE.length));
	if (rel === '' || rel.endsWith('/')) rel += 'index.html';
	if (fs.existsSync(path.join(BUILD, rel)) && fs.statSync(path.join(BUILD, rel)).isFile()) return rel;
	return undefined;
}

const errors = [];
let checked = 0;
let external = 0;

for (const [page, source] of html) {
	// Where the page is served: build/docs/hardware/index.html at BASE + docs/hardware/
	const dir = page === 'index.html' ? '' : page.replace(/index\.html$/, '');
	const pageUrl = new URL(`http://site${BASE}${dir}`);
	const refs = [];
	for (const m of source.matchAll(/\s(href|src)="([^"]*)"/g)) refs.push(decode(m[2]));
	for (const m of source.matchAll(/\ssrcset="([^"]*)"/g)) {
		for (const part of decode(m[1]).split(',')) refs.push(part.trim().split(/\s+/)[0]);
	}

	for (const ref of refs) {
		if (!ref || /^(mailto|tel|data|javascript):/i.test(ref)) continue;
		checked++;
		let url;
		if (ref.startsWith(SITE)) url = new URL(`http://site${BASE}${ref.slice(SITE.length)}`);
		else if (/^[a-z][a-z\d+.-]*:/i.test(ref)) {
			external++;
			const gh = ref.match(IN_REPO);
			if (gh && !fs.existsSync(path.join(ROOT, decodeURIComponent(gh[2])))) {
				errors.push(`${page}: ${ref}: ${gh[2]} is not in the repository`);
			}
			continue;
		} else url = new URL(ref, pageUrl);

		if (url.pathname.startsWith(`${BASE}firmware/`)) continue;
		const target = fileFor(url.pathname);
		if (!target) {
			errors.push(`${page}: ${ref}: no such file (${url.pathname})`);
			continue;
		}
		const hash = decodeURIComponent(url.hash.slice(1));
		if (hash && target.endsWith('.html') && !ids.get(target)?.has(hash)) {
			errors.push(`${page}: ${ref}: no id "${hash}" on ${target}`);
		}
	}
}

if (errors.length) {
	console.error(`check-links: ${errors.length} broken of ${checked} links on ${pages.length} pages:`);
	for (const e of errors) console.error(`  ${e}`);
	process.exit(1);
}
console.log(`check-links: ${checked} links on ${pages.length} pages resolve (${external} to other sites, not fetched)`);
