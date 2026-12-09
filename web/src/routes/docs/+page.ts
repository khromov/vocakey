// The docs' index: the four docs, each with its sentence.
import { copy } from '#lib/copy.ts';
import type { PageLoad } from './$types';

export const load: PageLoad = () => {
	const t = copy.text.docs;
	return { meta: { title: t.titleSuffix, description: t.intro, path: 'docs/' } };
};
