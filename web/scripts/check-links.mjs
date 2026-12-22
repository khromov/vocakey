// Every link in the built site resolves: `bun run check:links`, after `bun run build`, with the same BASE_PATH.
//
// The Bun server's build has the pages in build/prerendered/ and everything else it serves as a file in build/client/
// (adapter-bun), each with its .br and .gz copies, which are not files of the site. For every page: each href, src,
// srcset, poster and manifest, and each share tag's address (content=SITE…), that stays on the site must name a file
// in one of the two (a folder: its index.html), and an anchor must be an id on the page it names. A path the built
// server answers 404 names none: one with an encoded slash (%2f) or an empty segment (//), or a page's own name
// (docs/hardware/index.html: a page is served at its folder's path alone). A link into the repository on GitHub
// (REPO/blob/main/…, REPO/tree/main/…) must name a file or folder that exists in this checkout, outside its
// submodules (GitHub shows those as links to their own repositories), and an anchor into a Markdown file must be one
// of its headings' (the docs' own ids: src/lib/server/headings.js). Other sites are not fetched, and a link to one
// starts with its scheme: one with none that starts with // (or /\, \\, \/) fails, whatever its host. An empty
// address fails, as does a javascript: or vbscript: one anywhere, or a data: link. The firmware is CI's to add, after
// the build, so a link into firmware/ is not looked for, but must have a name the server would serve there.
//
// The docs' own links are checked as the docs are rendered (src/lib/server/docs.ts); this checks what came out.

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { anchorsIn, decodeEntities } from '#lib/server/headings.js';

const WEB = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BUILD = path.join(WEB, 'build');
/** Where a path on the site may be a file: a page, or an asset. */
const SERVED = [path.join(BUILD, 'prerendered'), path.join(BUILD, 'client')];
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
if (!fs.existsSync(path.join(SERVED[0], 'index.html'))) {
	console.error('check-links: no build/prerendered/index.html; run bun run build first');
	process.exit(1);
}

/** Every file under a folder, as paths relative to it. */
function walk(dir, rel = '') {
	return fs.readdirSync(path.join(dir, rel), { withFileTypes: true }).flatMap((e) => {
		const r = path.posix.join(rel, e.name);
		return e.isDirectory() ? walk(dir, r) : [r];
	});
}

/** The file on disk for a path from the site's root, or undefined. Never one outside the two folders. */
function onDisk(rel) {
	for (const dir of SERVED) {
		const file = path.join(dir, rel);
		// A backstop, which matters only where \ is a path separator (a %5c decoded): elsewhere no path from fileFor()
		// gets out, as the URL parser removes the dot segments, and %2f names no file
		if (file.startsWith(`${dir}${path.sep}`) && fs.existsSync(file) && fs.statSync(file).isFile()) return file;
	}
	return undefined;
}

const pages = [...new Set(SERVED.flatMap((dir) => walk(dir)))].filter((f) => f.endsWith('.html'));
const html = new Map(pages.map((f) => [f, fs.readFileSync(onDisk(f), 'utf8')]));
const ids = new Map([...html].map(([f, s]) => [f, new Set([...s.matchAll(/\sid="([^"]+)"/g)].map((m) => m[1]))]));

/**
 * The names src/lib/server/front.ts serves from firmware/ (none of the .gz and .br copies): its FIRMWARE_NAME, copied
 * because front.ts is TypeScript and this imports plain JavaScript only. tests/check-links.test.ts holds the two equal.
 */
const FIRMWARE_NAME = /^[\w+-][\w.+-]*$/;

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

/**
 * Whether an address with no scheme starts with a host (//host/…), as the URL parser reads it: past the C0 controls and
 * spaces it strips from the start, without the tabs and newlines it drops anywhere, and with \ for either slash.
 */
function hostFirst(ref) {
	return /^[/\\]{2}/.test(ref.replace(/^[\u0000-\u0020]+/, '').replace(/[\t\n\r]/g, ''));
}

/** The page file a site path names, or undefined for one the built server answers 404. */
function fileFor(pathname) {
	if (!pathname.startsWith(BASE)) return undefined;
	const written = pathname.slice(BASE.length);
	// An encoded slash, which the server never takes for a folder's end (and no name has a slash), and an empty
	// segment (docs//hardware/)
	if (/%2f/i.test(written) || pathname.includes('//')) return undefined;
	const named = decodeURIComponent(written);
	const folder = named === '' || named.endsWith('/');
	const rel = folder ? `${named}index.html` : named;
	// The compressed copies are how a file is sent, not files to link to
	if (/\.(br|gz)$/.test(rel)) return undefined;
	const file = onDisk(rel);
	// A page is served at its folder's path alone (adapter-bun): docs/hardware/index.html is no address of it
	if (!file || (!folder && rel.endsWith('.html') && file.startsWith(`${SERVED[0]}${path.sep}`))) return undefined;
	return rel;
}

const errors = [];
let checked = 0;
let external = 0;

for (const [page, source] of html) {
	// Where the page is served: build/prerendered/docs/hardware/index.html at BASE + docs/hardware/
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
	} else {
		// A browser takes //host/… (/\host/…) for a link to that host, whatever it is: another site, or this one's name
		if (hostFirst(ref)) {
			return `${ref}: no link may start with // and no scheme; one to another site starts with https://`;
		}
		url = new URL(ref, pageUrl);
	}

	const firmware = `${BASE}firmware/`;
	if (url.pathname.startsWith(firmware)) {
		// CI adds the firmware after the build, so it is not looked for, but front.ts must be able to serve its name:
		// decoded (or as written, if it cannot be), a plain one
		let name = url.pathname.slice(firmware.length);
		try {
			name = decodeURIComponent(name);
		} catch {
			// as written, as front.ts looks it up
		}
		if (FIRMWARE_NAME.test(name) && !/\.(br|gz)$/.test(name)) return undefined;
		return `${ref}: not a name the server serves from firmware/ (${url.pathname})`;
	}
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
