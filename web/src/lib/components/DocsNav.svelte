<!--
	The docs, as a list of links: the sidebar's on a wide screen, the menu's on a phone. The open one is marked, in ink
	with the device's emerald beside it.
-->
<script lang="ts">
	import { DOCS, docHref, type DocSlug } from '#lib/docs.ts';
	import { copy } from '#lib/copy.ts';

	let { current }: { current?: DocSlug } = $props();
</script>

<ul class="docs-list">
	{#each DOCS as { slug } (slug)}
		<li>
			<a href={docHref(slug)} aria-current={slug === current ? 'page' : undefined}>{copy.text.docs.pages[slug].label}</a>
		</li>
	{/each}
</ul>

<style>
	ul {
		display: grid;
		gap: 2px;
		border-left: 1px solid var(--rule);
	}
	a {
		display: block;
		/* Over the list's rule, so the open one's mark replaces it */
		margin-left: -1px;
		padding: 7px 0 7px 16px;
		border-left: 2px solid transparent;
		color: var(--ink-2);
		font-size: 0.9375rem;
		line-height: 1.35;
		text-decoration: none;
	}
	a:hover {
		color: var(--ink);
	}
	a[aria-current='page'] {
		color: var(--ink);
		font-weight: 550;
		border-left-color: var(--device-mint);
	}
</style>
