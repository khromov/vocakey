// Every link in the built site resolves: `npm run check:links`, after `npm run build`, with the same BASE_PATH.
//
// For every page in build/: each href, src, srcset, poster and manifest, and each share tag's address
// (content=SITE…), that stays on the site must name a file in build/ (a folder: its index.html), and an anchor must be
// an id on the page it names. A link into the repository on GitHub (REPO/blob/main/…, REPO/tree/main/…) must name a
// file or folder that exists in this checkout, outside its submodules (GitHub shows those as links to their own
// repositories), and an anchor into a Markdown file must be one of its headings' (the docs' own ids:
// src/lib/server/headings.js). Other sites are not fetched. An empty address fails, as does a javascript: or vbscript:
// one anywhere, or a data: link. The firmware image is CI's to add, after the build, so firmware/ is not checked.
//
// The docs' own links are checked as the docs are rendered (src/lib/server/docs.ts); this checks what came out.

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { anchorsIn, decodeEntities } from '#lib/server/headings.js';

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
const IN_REPO = new RegExp(`^${escapeRe(REPO)}/(blob|tree)/main/([^#?]+)(?:\\?[^#]*)?(?:#(.*))?$`);
/** A link to the site, with or without SITE's closing slash, as a path from the site's root; else undefined. */
function onSite(ref) {
	if (ref.startsWith(SITE)) return ref.slice(SITE.length);
	const bare = SITE.slice(0, -1);
	if (ref === bare || ref.startsWith(`${bare}#`) || ref.startsWith(`${bare}?`)) return ref.slice(bare.length);
	return undefined;
}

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

/** An attribute's value as the browser reads it: its character references decoded. */
const decode = decodeEntities;

const gitmodules = path.join(ROOT, '.gitmodules');
const SUBMODULES = fs.existsSync(gitmodules)
	? [...fs.readFileSync(gitmodules, 'utf8').matchAll(/^\s*path\s*=\s*(.+?)\s*$/gm)].map((m) => m[1])
	: [];
/** A Markdown file's anchors, read once. */
const mdAnchors = new Map();
const anchorsOf = (file) => {
	if (!mdAnchors.has(file)) mdAnchors.set(file, anchorsIn(fs.readFileSync(path.join(ROOT, file), 'utf8')));
	return mdAnchors.get(file);
};

/**
 * An absolute address's scheme (`https:`), as a browser reads it, which ignores tabs, newlines and leading spaces; ''
 * for a relative one.
 */
function schemeOf(ref) {
	try {
		return new URL(ref).protocol;
	} catch {
		return '';
	}
}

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
	/** [attribute, address] */
	const refs = [];
	for (const m of source.matchAll(/\s(href|src|poster|manifest)="([^"]*)"/g)) refs.push([m[1], decode(m[2])]);
	for (const m of source.matchAll(/\ssrcset="([^"]*)"/g)) {
		for (const part of decode(m[1]).split(',')) refs.push(['srcset', part.trim().split(/\s+/)[0]]);
	}
	// The share tags' addresses (og:url, og:image, twitter:image): absolute, and on the site
	for (const m of source.matchAll(/\scontent="([^"]*)"/g)) {
		if (onSite(decode(m[1])) !== undefined) refs.push(['content', decode(m[1])]);
	}

	for (const [attr, ref] of refs) {
		const scheme = schemeOf(ref);
		// Addresses that are not pages: an email, a phone number, an image inline
		if (scheme === 'mailto:' || scheme === 'tel:' || (scheme === 'data:' && attr !== 'href')) continue;
		checked++;
		try {
			const error = check(attr, ref, scheme, pageUrl);
			if (error) errors.push(`${page}: ${error}`);
		} catch (e) {
			errors.push(`${page}: ${attr}="${ref}": ${e instanceof Error ? e.message : e}`);
		}
	}
}

/** What is wrong with one address on a page, or undefined. */
function check(attr, ref, scheme, pageUrl) {
	if (!ref.trim()) return `an empty ${attr}`;
	if (scheme === 'javascript:' || scheme === 'vbscript:' || scheme === 'data:') {
		return `${attr}="${ref.slice(0, 40)}": no ${scheme} addresses`;
	}
	let url;
	const site = onSite(ref);
	if (site !== undefined) url = new URL(`http://site${BASE}${site}`);
	else if (scheme) {
		external++;
		const gh = ref.match(IN_REPO);
		if (!gh) return undefined;
		const file = path.posix.normalize(decodeURIComponent(gh[2])).replace(/\/$/, '');
		const hash = decodeURIComponent(gh[3] ?? '');
		const sub = SUBMODULES.find((m) => file === m || file.startsWith(`${m}/`));
		if (sub) return `${ref}: ${sub} is a submodule, which GitHub does not serve from here`;
		if (file.startsWith('..') || !fs.existsSync(path.join(ROOT, file))) return `${ref}: ${file} is not in the repository`;
		if (hash && gh[1] === 'blob' && file.endsWith('.md') && !anchorsOf(file).has(hash)) {
			return `${ref}: no heading "${hash}" in ${file}`;
		}
		return undefined;
	} else url = new URL(ref, pageUrl);

	if (url.pathname.startsWith(`${BASE}firmware/`)) return undefined;
	const target = fileFor(url.pathname);
	if (!target) return `${ref}: no such file (${url.pathname})`;
	const hash = decodeURIComponent(url.hash.slice(1));
	if (hash && target.endsWith('.html') && !ids.get(target)?.has(hash)) return `${ref}: no id "${hash}" on ${target}`;
	return undefined;
}

if (errors.length) {
	console.error(`check-links: ${errors.length} broken of ${checked} links on ${pages.length} pages:`);
	for (const e of errors) console.error(`  ${e}`);
	process.exit(1);
}
console.log(`check-links: ${checked} links on ${pages.length} pages resolve (${external} to other sites, not fetched)`);
