// A Markdown file's headings, with the ids GitHub gives them. Two places need the same answer: the docs pages
// (docs.ts), which give their headings these ids and check the anchors their links name, and the link check
// (scripts/check-links.mjs), which checks the anchors of links into the repository on GitHub. Plain JavaScript, typed
// in JSDoc, so that the link check, a Node script, can import it as it is.

import { Marked } from 'marked';

/** @import { Token, Tokens } from 'marked' */

const marked = new Marked({ gfm: true });

/**
 * Markdown, as marked's tokens.
 * @param {string} source
 * @returns {Token[]}
 */
export function lex(source) {
	return marked.lexer(source);
}

/**
 * GitHub's heading ids (github-slugger): lower case, everything but letters, digits, marks, '_', '-' and spaces
 * dropped, spaces to '-'; a repeat gets -1, -2, …
 * @returns {(text: string) => string}
 */
function slugger() {
	/** @type {Map<string, number>} */
	const seen = new Map();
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

/** The named character references a doc is likely to write; any other is left as it is. */
const NAMED = /** @type {Record<string, string>} */ ({
	amp: '&',
	lt: '<',
	gt: '>',
	quot: '"',
	apos: "'",
	nbsp: ' ',
	ndash: '–',
	mdash: '—',
	hellip: '…',
	times: '×',
	larr: '←',
	rarr: '→',
	copy: '©'
});

/**
 * Text with its character references (&amp;, &#38;, &#x26;) decoded, as a browser reads them. marked leaves them as
 * they are written in text, link destinations, titles and alt text.
 * @param {string} s
 * @returns {string}
 */
export function decodeEntities(s) {
	return s.replace(/&(?:#(\d{1,7})|#[xX]([\da-fA-F]{1,6})|([a-zA-Z][a-zA-Z\d]*));/g, (ref, dec, hex, name) => {
		// NAMED's own names only: not toString or constructor, which every object has
		if (name) return Object.hasOwn(NAMED, name) ? NAMED[name] : ref;
		const code = dec ? Number.parseInt(dec, 10) : Number.parseInt(hex, 16);
		return code === 0 || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff) ? '�' : String.fromCodePoint(code);
	});
}

/**
 * Inline tokens as the plain text a reader sees (a heading's, for its id and the contents list).
 * @param {Token[] | undefined} tokens
 * @returns {string}
 */
export function plain(tokens) {
	return (tokens ?? [])
		.map((t) => {
			if (t.type === 'html') return '';
			if ('tokens' in t && t.tokens?.length) return plain(t.tokens);
			// Only text holds references; a code span shows them as written
			if (t.type === 'text') return decodeEntities(t.text);
			return 'text' in t ? String(t.text) : '';
		})
		.join('');
}

/**
 * Every heading's id, by its token, in the order they come.
 * @param {Token[]} tokens
 * @returns {Map<Tokens.Heading, string>}
 */
export function headingIds(tokens) {
	const slug = slugger();
	/** @type {Map<Tokens.Heading, string>} */
	const ids = new Map();
	marked.walkTokens(tokens, (t) => {
		if (t.type !== 'heading') return;
		const heading = /** @type {Tokens.Heading} */ (t);
		ids.set(heading, slug(plain(heading.tokens)));
	});
	return ids;
}

/**
 * The anchors GitHub gives a Markdown file's headings.
 * @param {string} source
 * @returns {Set<string>}
 */
export function anchorsIn(source) {
	return new Set(headingIds(lex(source)).values());
}
