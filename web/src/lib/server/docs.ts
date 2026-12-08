// The docs pages' Markdown, rendered at build time. The repository's docs/*.md stay the one source: they read on
// GitHub as they are, and this turns them into the pages under /docs/. Server-only, so neither the Markdown nor
// marked ever reaches the browser: a page gets the finished HTML.
//
// Headings get GitHub's ids, so an anchor written for GitHub (security.md#bluetooth) works on the site too. Links are
// rewritten for where the page is served:
// - to a doc listed in #lib/docs.ts: its page here, anchor and all;
// - to anything else in the repository (source, README, a folder, a doc not published here): GitHub;
// - to the site itself (SITE): relative, so a local build stays local;
// - images: the URL Vite gives the file, which must be one of IMAGES below.
// Every link into the repository is checked: the file must exist and the anchor must be a heading in it. A broken one
// fails the build (and shows as an error in dev), naming the doc and the link.

import fs from 'node:fs';
import path from 'node:path';
import { Marked, Renderer, type Token, type Tokens } from 'marked';
import { DOCS, isDocSlug, type DocSlug, type RenderedDoc, type TocEntry } from '#lib/docs.ts';
import { REPO, SITE } from '#lib/site.ts';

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

// ---------------------------------------------------------------------------------------------------------------------
// GitHub's heading ids (github-slugger): lower case, everything but letters, digits, marks, '_', '-' and spaces
// dropped, spaces to '-'; a repeat gets -1, -2, …

function slugger(): (text: string) => string {
	const seen = new Map<string, number>();
	return (text) => {
		const base = text
			.toLowerCase()
			.replace(/[^\p{L}\p{M}\p{Nd}\p{Nl}\p{Pc} -]/gu, '')
			.replace(/ /g, '-');
		let slug = base;
		let n = seen.get(base) ?? 0;
		while (seen.has(slug)) slug = `${base}-${++n}`;
		seen.set(base, n);
		seen.set(slug, 0);
		return slug;
	};
}

/** Inline tokens as the plain text a reader sees (a heading's, for its id and the contents list). */
function plain(tokens: Token[] | undefined): string {
	return (tokens ?? [])
		.map((t) => {
			if (t.type === 'html') return '';
			if ('tokens' in t && t.tokens?.length) return plain(t.tokens);
			return 'text' in t ? String(t.text) : '';
		})
		.join('');
}

// ---------------------------------------------------------------------------------------------------------------------

const marked = new Marked({ gfm: true });

interface Parsed {
	tokens: Token[];
	/** Every heading's id, by its token. */
	ids: Map<Tokens.Heading, string>;
	/** The same ids, for checking anchors. */
	anchors: Set<string>;
}

function parse(source: string): Parsed {
	const tokens = marked.lexer(source);
	const slug = slugger();
	const ids = new Map<Tokens.Heading, string>();
	marked.walkTokens(tokens, (t) => {
		if (t.type === 'heading') ids.set(t as Tokens.Heading, slug(plain((t as Tokens.Heading).tokens)));
	});
	return { tokens, ids, anchors: new Set(ids.values()) };
}

/** Any Markdown file's headings, for anchors into files that are not published here (README.md#flash). */
const otherAnchors = new Map<string, Set<string>>();
function anchorsOf(repoPath: string): Set<string> {
	let set = otherAnchors.get(repoPath);
	if (!set) {
		set = parse(fs.readFileSync(path.join(ROOT, repoPath), 'utf8')).anchors;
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

	const errors: string[] = [];
	const out = new Map<DocSlug, RenderedDoc>();

	for (const doc of DOCS) {
		const { tokens, ids, anchors } = parsed.get(doc.slug)!;
		const fail = (what: string) => errors.push(`docs/${doc.file}: ${what}`);

		/** Where a link from this doc goes on the site. Pages are all at /docs/<slug>/, so relative paths are fixed. */
		function link(href: string): string {
			if (href.startsWith('#')) {
				if (!anchors.has(href.slice(1))) fail(`no heading for ${href}`);
				return href;
			}
			if (href.startsWith(SITE)) return `../../${href.slice(SITE.length)}`;
			if (/^[a-z][a-z\d+.-]*:/i.test(href)) return href;

			const [file, hash] = splitHash(href);
			const target = path.posix.normalize(path.posix.join('docs', decodeURI(file)));
			if (target.startsWith('..') || path.posix.isAbsolute(target)) {
				fail(`${href} points outside the repository`);
				return href;
			}
			const published = DOCS.find((d) => `docs/${d.file}` === target);
			if (published) {
				if (hash && !parsed.get(published.slug)!.anchors.has(hash)) fail(`no heading for ${href}`);
				const anchor = hash ? `#${hash}` : '';
				return published.slug === doc.slug ? anchor || '#' : `../${published.slug}/${anchor}`;
			}
			const onDisk = path.join(ROOT, target);
			if (!fs.existsSync(onDisk)) {
				fail(`${href} does not exist (${target})`);
				return href;
			}
			if (fs.statSync(onDisk).isDirectory()) return `${REPO}/tree/main/${target.replace(/\/$/, '')}`;
			if (hash && target.endsWith('.md') && !anchorsOf(target).has(hash)) fail(`no heading for ${href}`);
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
				return `<h${token.depth} id="${id}">${inner}<a class="anchor" href="#${id}" aria-label="Link to this section">#</a></h${token.depth}>\n`;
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
				const title = token.title ? ` title="${escape(token.title)}"` : '';
				return `<a href="${escape(link(token.href))}"${title}>${inner}</a>`;
			},
			image(this: Renderer, token: Tokens.Image): string {
				const target = path.posix.normalize(path.posix.join('docs', decodeURI(token.href)));
				const url = images.get(target);
				if (!url) {
					fail(`image ${token.href} is not one the site serves (see IMAGES in ${HERE}/docs.ts)`);
					return '';
				}
				const alt = escape(token.text);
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
