// The docs pages' Markdown, rendered at build time. The repository's docs/*.md stay the one source: they read on
// GitHub as they are, and this turns them into the pages under /docs/. Server-only, so neither the Markdown nor
// marked ever reaches the browser: a page gets the finished HTML.
//
// Headings get GitHub's ids (headings.js), so an anchor written for GitHub (getting-started.md#6-update) works on the site
// too. Links are rewritten for where the page is served:
// - to a doc listed in #lib/docs.ts: its page here, anchor and all;
// - to anything else in the repository (source, README, a folder, a doc not published here): GitHub;
// - to the site itself (SITE): relative, so a local build stays local;
// - images: the URL Vite gives the file, which must be one of IMAGES below.
// A link with an affiliate code (aff_id, the board's shop) is marked rel="sponsored", as the install step's button is.
// A link to the board's shop (BOARD, BOARD_AFFILIATE) opens in a new tab, as the install step's two do.
// Every link into the repository is checked: the file must exist and the anchor must be a heading in it. A broken one
// fails the build (and shows as an error in dev), naming the doc and the link. A link that leaves the repository must
// be http, https or mailto. Raw HTML is shown as text, never run: the page puts this HTML in with {@html}.

import fs from 'node:fs';
import path from 'node:path';
import { Marked, Renderer, type Token, type Tokens } from 'marked';
import { DOCS, isDocSlug, type DocSlug, type RenderedDoc, type TocEntry } from '#lib/docs.ts';
import { BOARD, BOARD_AFFILIATE, REPO, SITE } from '#lib/site.ts';
import { anchorsIn, decodeEntities, headingIds, lex, plain } from '#lib/server/headings.js';

/** The docs, keyed by their path from this file. In dev an edit to one reloads the page. */
const SOURCES = import.meta.glob<string>('../../../../docs/*.md', { query: '?raw', import: 'default', eager: true });

/**
 * The images a doc may show, by URL. A doc names them by their path in the repository, as GitHub does; this is the
 * list of those the site can serve. The screen stills are the website's own captures of the firmware (frames.ts). A
 * new image elsewhere goes in this glob.
 */
const IMAGES = import.meta.glob<string>('../screen/frames/still-*.webp', {
	query: '?url',
	import: 'default',
	eager: true
});

/** This file's directory, as a path in the repository: the glob keys are relative to it. */
const HERE = 'web/src/lib/server';
const toRepoPath = (key: string): string => path.posix.normalize(path.posix.join(HERE, key));

/** The repository's root on disk. The build and the dev server run in web/. */
const ROOT = path.resolve(process.cwd(), '..');

/** A screen still: the panel's size (main/ui, 368 × 448). */
const SCREEN = { width: 368, height: 448 };

/** The schemes a link may leave the repository by. Any other (javascript:, data:, …) fails the build. */
const SCHEMES = new Set(['http:', 'https:', 'mailto:']);

interface Parsed {
	tokens: Token[];
	/** Every heading's id, by its token. */
	ids: Map<Tokens.Heading, string>;
	/** The ids a link may name: every heading's but the title's, which the page shows as its own <h1>. */
	anchors: Set<string>;
	/** GitHub's id for the title, which the site does not have. */
	titleId?: string;
}

function parse(source: string): Parsed {
	const tokens = lex(source);
	const ids = headingIds(tokens);
	const anchors = new Set(ids.values());
	// The renderer takes the first first-level heading for the title
	const title = [...ids.keys()].find((h) => h.depth === 1);
	const titleId = title && ids.get(title);
	if (titleId) anchors.delete(titleId);
	return { tokens, ids, anchors, titleId };
}

/** Any Markdown file's headings, for anchors into files that are not published here (README.md#flash). */
const otherAnchors = new Map<string, Set<string>>();
function anchorsOf(repoPath: string): Set<string> {
	let set = otherAnchors.get(repoPath);
	if (!set) {
		set = anchorsIn(fs.readFileSync(path.join(ROOT, repoPath), 'utf8'));
		otherAnchors.set(repoPath, set);
	}
	return set;
}

function renderAll(): Map<DocSlug, RenderedDoc> {
	if (!fs.existsSync(path.join(ROOT, 'web/package.json'))) {
		throw new Error(`docs: expected to run in web/, but ${ROOT} is not the repository's root`);
	}
	const parsed = new Map<DocSlug, Parsed>();
	for (const doc of DOCS) {
		const source = SOURCES[`../../../../docs/${doc.file}`];
		if (source === undefined) throw new Error(`docs: docs/${doc.file} is listed in #lib/docs.ts but does not exist`);
		parsed.set(doc.slug, parse(source));
	}
	const images = new Map(Object.entries(IMAGES).map(([key, url]) => [toRepoPath(key), url]));
	// GitHub shows a submodule as a link to its own repository, never its files under this one's
	const gitmodules = path.join(ROOT, '.gitmodules');
	const submodules = fs.existsSync(gitmodules)
		? [...fs.readFileSync(gitmodules, 'utf8').matchAll(/^\s*path\s*=\s*(.+?)\s*$/gm)].map((m) => m[1])
		: [];

	const errors: string[] = [];
	const out = new Map<DocSlug, RenderedDoc>();

	for (const doc of DOCS) {
		const { tokens, ids, anchors } = parsed.get(doc.slug)!;
		const fail = (what: string) => errors.push(`docs/${doc.file}: ${what}`);
		/** An anchor that is no heading of `of`; GitHub's id for its title, which the page has not, named as such. */
		const noHeading = (href: string, hash: string, of: Parsed) => {
			const title = hash === of.titleId ? ' (the title is no anchor on the site: link to the page)' : '';
			fail(`no heading for ${href}${title}`);
		};
		/**
		 * The id a link's anchor names: percent-decoded, as a browser reads it (#st%C3%B6d is the heading Stöd's). The
		 * link keeps the anchor as written. Undefined, and a failed build, for a malformed escape.
		 */
		const idOf = (href: string, hash: string): string | undefined => {
			try {
				return decodeURIComponent(hash);
			} catch {
				fail(`${href} is not a valid URL`);
				return undefined;
			}
		};

		/**
		 * Where a link from this doc goes on the site. Pages are all at /docs/<slug>/, so relative paths are fixed.
		 * `written` is the destination as the Markdown has it; a refused one comes back as '#' (the build fails anyway).
		 */
		function link(written: string): string {
			// As a browser would read it: marked leaves character references (&amp;) in a destination as they are
			const href = decodeEntities(written);
			if (href.startsWith('#')) {
				const id = idOf(href, href.slice(1));
				if (id === undefined) return '#';
				if (!anchors.has(id)) noHeading(href, id, parsed.get(doc.slug)!);
				return href;
			}
			const site = siteRelative(href);
			if (site !== undefined) return `../../${site}`;
			const scheme = schemeOf(href);
			if (scheme) {
				if (SCHEMES.has(scheme)) return href;
				fail(`${href}: a link may leave the repository by http, https or mailto only`);
				return '#';
			}

			const [file, hash] = splitHash(href);
			if (!file) {
				fail(`an empty link (${JSON.stringify(written)})`);
				return '#';
			}
			let decoded: string;
			try {
				decoded = decodeURI(file);
			} catch {
				fail(`${href} is not a valid URL`);
				return '#';
			}
			const id = idOf(href, hash);
			if (id === undefined) return '#';
			const target = fromDocs(decoded);
			if (target.startsWith('..') || path.posix.isAbsolute(target)) {
				fail(`${href} points outside the repository`);
				return '#';
			}
			const submodule = submodules.find((m) => target === m || target.startsWith(`${m}/`));
			if (submodule) {
				fail(`${href} is in the submodule ${submodule}, which GitHub does not show here: link to its repository`);
				return '#';
			}
			// The repository itself (.. from docs/): its front page, which shows the README
			if (target === '.') {
				if (id && !anchorsOf('README.md').has(id)) fail(`no heading for ${href} (in README.md)`);
				return `${REPO}${hash ? `#${hash}` : ''}`;
			}
			const published = DOCS.find((d) => `docs/${d.file}` === target);
			if (published) {
				const other = parsed.get(published.slug)!;
				if (id && !other.anchors.has(id)) noHeading(href, id, other);
				const anchor = hash ? `#${hash}` : '';
				return published.slug === doc.slug ? anchor || '#' : `../${published.slug}/${anchor}`;
			}
			const onDisk = path.join(ROOT, target);
			if (!fs.existsSync(onDisk)) {
				fail(`${href} does not exist (${target})`);
				return '#';
			}
			if (fs.statSync(onDisk).isDirectory()) return `${REPO}/tree/main/${target}`;
			if (id && target.endsWith('.md') && !anchorsOf(target).has(id)) fail(`no heading for ${href}`);
			return `${REPO}/blob/main/${target}${hash ? `#${hash}` : ''}`;
		}

		const toc: TocEntry[] = [];
		let title = '';

		const renderer = {
			heading(this: Renderer, token: Tokens.Heading): string {
				const text = plain(token.tokens);
				if (token.depth === 1 && !title) {
					title = text;
					return '';
				}
				const id = ids.get(token)!;
				if (token.depth === 2 || token.depth === 3) toc.push({ id, text, depth: token.depth });
				const inner = this.parser.parseInline(token.tokens);
				return `<h${token.depth} id="${id}">${inner}<a class="anchor" href="#${id}" aria-hidden="true" tabindex="-1">#</a></h${token.depth}>\n`;
			},
			// Wide tables scroll sideways in their own box, not the page. A path or URL in a cell may break after a
			// slash (a phone's narrow table wraps it there, prose.css), never inside a name.
			table(this: Renderer, token: Tokens.Table): string {
				const html = Renderer.prototype.table
					.call(this, token)
					.replace(/<code>([^<]*)<\/code>/g, (_: string, code: string) => `<code>${code.replace(/\/(?!\/)/g, '/<wbr>')}</code>`);
				return `<div class="table-scroll">${html}</div>\n`;
			},
			link(this: Renderer, token: Tokens.Link): string {
				const inner = this.parser.parseInline(token.tokens);
				const title = token.title ? ` title="${escape(decodeEntities(token.title))}"` : '';
				const href = link(token.href);
				const sponsored = /^https?:[^#]*[?&]aff_id=/.test(href);
				const shop = href === BOARD || href === BOARD_AFFILIATE;
				const rel = [sponsored && 'sponsored', shop && 'noopener'].filter(Boolean).join(' ');
				const attrs = `${shop ? ' target="_blank"' : ''}${rel ? ` rel="${rel}"` : ''}`;
				return `<a href="${escape(href)}"${title}${attrs}>${inner}</a>`;
			},
			// Raw HTML, which GitHub would sanitise and this would not: a comment goes, anything else shows as text
			html(token: Tokens.HTML | Tokens.Tag): string {
				const text = escape(token.text.replace(/<!--[\s\S]*?-->/g, '')).trim();
				return text && 'block' in token && token.block ? `<p>${text}</p>\n` : text;
			},
			image(this: Renderer, token: Tokens.Image): string {
				const href = decodeEntities(token.href);
				let target = '';
				try {
					target = fromDocs(decodeURI(href));
				} catch {
					// not a valid URL: no image the site serves, as below
				}
				const url = images.get(target);
				if (!url) {
					fail(`image ${href} is not one the site serves (see IMAGES in ${HERE}/docs.ts)`);
					return '';
				}
				const alt = escape(decodeEntities(token.text));
				// A screen still has its twice-as-sharp copy beside it (frames.ts), for the page's high-density screens
				const sharp = images.get(target.replace(/\.webp$/, '@2x.webp'));
				const screen = target.includes('/screen/frames/still-');
				const attrs = [
					`src="${url}"`,
					sharp ? `srcset="${url} 1x, ${sharp} 2x"` : '',
					`alt="${alt}"`,
					screen ? `width="${SCREEN.width}" height="${SCREEN.height}" class="screen"` : '',
					'loading="lazy" decoding="async"'
				];
				return `<img ${attrs.filter(Boolean).join(' ')}>`;
			}
		};

		const html = new Marked({ gfm: true, renderer }).parser(tokens);
		if (!title) fail('has no first-level heading for its title');
		out.set(doc.slug, { slug: doc.slug, title, html, toc });
	}

	if (errors.length) throw new Error(`Broken links in the docs:\n  ${errors.join('\n  ')}`);
	return out;
}

/**
 * A path a doc names (decoded), as a path in the repository: from docs/, or, as on GitHub, from the repository's root
 * for one that starts with /. No closing slash; '.' is the root.
 */
function fromDocs(written: string): string {
	const joined = written.startsWith('/') ? written.slice(1) : path.posix.join('docs', written);
	return path.posix.normalize(joined || '.').replace(/(.)\/$/, '$1');
}

/** A link to the site itself (SITE, with or without its closing slash), as a path from the site's root. */
function siteRelative(href: string): string | undefined {
	if (href.startsWith(SITE)) return href.slice(SITE.length);
	const bare = SITE.slice(0, -1);
	if (href === bare || href.startsWith(`${bare}#`) || href.startsWith(`${bare}?`)) return href.slice(bare.length);
	return undefined;
}

/**
 * An absolute URL's scheme (`https:`), as a browser reads it, which ignores tabs, newlines and leading spaces; '' for a
 * relative one.
 */
function schemeOf(href: string): string {
	try {
		return new URL(href).protocol;
	} catch {
		return '';
	}
}

function splitHash(href: string): [string, string] {
	const i = href.indexOf('#');
	return i < 0 ? [href, ''] : [href.slice(0, i), href.slice(i + 1)];
}

function escape(s: string): string {
	return s.replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
}

let rendered: Map<DocSlug, RenderedDoc> | undefined;

/** A doc, rendered; undefined for a slug that is not one. All of them are rendered, and checked, on the first call. */
export function renderDoc(slug: string): RenderedDoc | undefined {
	rendered ??= renderAll();
	return isDocSlug(slug) ? rendered.get(slug) : undefined;
}
