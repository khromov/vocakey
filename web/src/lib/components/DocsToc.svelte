<!--
	"On this page": a doc's sections (its second- and third-level headings), each a jump to it. The one being read is
	marked as the docs list marks the open doc.
-->
<script lang="ts">
	import type { TocEntry } from '#lib/docs.ts';

	let { toc, active }: { toc: TocEntry[]; active?: string } = $props();
</script>

<ul class="toc-list">
	{#each toc as entry (entry.id)}
		<li class:sub={entry.depth === 3}>
			<a href="#{entry.id}" aria-current={entry.id === active ? 'location' : undefined}>{entry.text}</a>
		</li>
	{/each}
</ul>

<style>
	ul {
		display: grid;
		gap: 1px;
		border-left: 1px solid var(--rule);
	}
	a {
		display: block;
		margin-left: -1px;
		padding: 5px 0 5px 16px;
		border-left: 2px solid transparent;
		color: var(--ink-3);
		font-size: 0.875rem;
		line-height: 1.4;
		text-decoration: none;
		text-wrap: pretty;
	}
	.sub a {
		padding-left: 30px;
	}
	a:hover {
		color: var(--ink);
	}
	a[aria-current='location'] {
		color: var(--ink);
		border-left-color: var(--device-mint);
	}
</style>
