// The docs pages' links (docs.ts), on made-up docs: an anchor is read as a browser reads it.
//
// docs.ts takes the docs from Vite's import.meta.glob, and #lib/docs.ts, which it imports, takes SvelteKit's
// $app/paths. bun test has neither, so this stands in for both: a plugin gives docs.ts a glob of its own, and
// mock.module a $app/paths, which rendering never calls. The stand-in is there for every test file of the run, which
// is harmless: without it none of them could import $app/paths.
import { describe, expect, mock, test } from 'bun:test';
import fs from 'node:fs';
import path from 'node:path';
import { REPO } from '#lib/site.ts';
import { anchorsIn } from '#lib/server/headings.js';

mock.module('$app/paths', () => ({ resolve: (p: string) => `/${p}` }));
const { DOCS } = await import('#lib/docs.ts');

const DOCS_TS = path.resolve(import.meta.dir, '../src/lib/server/docs.ts');
const stand = globalThis as unknown as { docsGlob: (pattern: string) => Record<string, string> };
/** What the next load of docs.ts finds in docs/, by the glob's keys. */
let sources: Record<string, string> = {};
stand.docsGlob = (pattern) => (pattern.endsWith('.md') ? sources : {});
Bun.plugin({
	name: 'import.meta.glob in docs.ts',
	setup(build) {
		build.onLoad({ filter: /\/src\/lib\/server\/docs\.ts(\?.*)?$/ }, async ({ path: file }) => {
			const text = await Bun.file(file.replace(/\?.*$/, '')).text();
			return { contents: text.replace(/import\.meta\.glob/g, 'globalThis.docsGlob'), loader: 'ts' };
		});
	}
});

let loads = 0;
/** A doc, rendered from these docs, by file (any other is a bare title), with docs.ts loaded afresh: it renders once. */
async function render(slug: string, docs: Record<string, string>): Promise<string | undefined> {
	sources = Object.fromEntries(DOCS.map((d) => [`../../../../docs/${d.file}`, docs[d.file] ?? `# ${d.slug}\n`]));
	const { renderDoc }: typeof import('#lib/server/docs.ts') = await import(`${DOCS_TS}?${++loads}`);
	return renderDoc(slug)?.html;
}

/** Every byte percent-encoded, as a browser's address bar may give an anchor. */
const encode = (s: string): string =>
	[...new TextEncoder().encode(s)].map((b) => `%${b.toString(16).toUpperCase().padStart(2, '0')}`).join('');

const [A, B] = DOCS;
const README = [...anchorsIn(fs.readFileSync(path.resolve(import.meta.dir, '../../README.md'), 'utf8'))][0];

describe('an anchor in a link', () => {
	test('is percent-decoded to find its heading, and the link keeps it as written', async () => {
		const html = await render(A.slug, {
			[A.file]: [
				'# A',
				'## Stöd',
				'[here](#st%C3%B6d)',
				`[there](${B.file}#st%C3%B6d)`,
				`[readme](../README.md#${encode(README)})`,
				`[repo](..#${encode(README)})`
			].join('\n\n'),
			[B.file]: '# B\n\n## Stöd\n'
		});
		expect(html).toContain('href="#st%C3%B6d"');
		expect(html).toContain(`href="../${B.slug}/#st%C3%B6d"`);
		expect(html).toContain(`href="${REPO}/blob/main/README.md#${encode(README)}"`);
		expect(html).toContain(`href="${REPO}#${encode(README)}"`);
	});

	test('that names no heading fails the build', async () => {
		const docs = { [A.file]: '# A\n\n## Stöd\n\n[here](#st%C3%B6dd)\n' };
		await expect(render(A.slug, docs)).rejects.toThrow(`docs/${A.file}: no heading for #st%C3%B6dd`);
	});

	test('with a malformed escape fails the build, naming the link', async () => {
		const docs = { [A.file]: `# A\n\n## Stöd\n\n[here](#st%C3)\n\n[there](${B.file}#%zz)\n` };
		const error = await render(A.slug, docs).catch((e: unknown) => String(e));
		expect(error).toContain(`docs/${A.file}: #st%C3 is not a valid URL`);
		expect(error).toContain(`docs/${A.file}: ${B.file}#%zz is not a valid URL`);
	});
});
