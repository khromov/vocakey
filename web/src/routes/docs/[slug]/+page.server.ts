// A doc's page: its Markdown (docs/<file>.md), rendered and link-checked at build time. Every doc is prerendered;
// the browser gets the HTML, and on a client-side visit the same data as JSON.
import { error } from '@sveltejs/kit';
import { DOCS } from '#lib/docs.ts';
import { renderDoc } from '#lib/server/docs.ts';
import { copy } from '#lib/copy.ts';
import type { EntryGenerator, PageServerLoad } from './$types';

export const entries: EntryGenerator = () => DOCS.map(({ slug }) => ({ slug }));

export const load: PageServerLoad = ({ params }) => {
	const doc = renderDoc(params.slug);
	if (!doc) error(404, 'Not found');
	const t = copy.text.docs;
	const { label, description } = t.pages[doc.slug];
	return {
		doc,
		meta: { title: `${label} · ${t.titleSuffix}`, description, path: `docs/${doc.slug}/` }
	};
};
