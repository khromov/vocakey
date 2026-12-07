<!--
	A chapter headline: the copy (copy.svelte.ts) breaks its lines with '\n'. Each line is its own block, so a break
	falls where the copy says rather than where the column happens to end; a later line takes the theme's accent style
	(the serif's italic).
-->
<script lang="ts">
	interface Props {
		text: string;
		level: 1 | 2;
		id?: string;
		class?: string;
	}
	let { text, level, id, class: className = '' }: Props = $props();
	const lines = $derived(text.split('\n'));
</script>

<svelte:element this={`h${level}`} {id} class="headline display {className}">
	{#each lines as line, i (i)}
		<!-- The trailing space keeps the words apart for screen readers and copy-paste -->
		<span class="line" class:accent={i > 0}>{line}{' '}</span>
	{/each}
</svelte:element>

<style>
	.line {
		display: block;
	}
	.accent {
		font-style: var(--display-accent);
	}
</style>
