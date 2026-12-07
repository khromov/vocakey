<!--
	Development only (the page renders it under `dev`): a small switch, bottom left, between the site's two copy sets
	(#lib/copy.svelte.ts), so the simplified and the original text can be read against each other on the live page.
	The choice lasts for the tab's session, so a reload (or a hot update) keeps it.
-->
<script lang="ts">
	import { onMount } from 'svelte';
	import { copy, type CopySetName } from '#lib/copy.svelte.ts';

	const KEY = 'vocakey:copy-set';
	const OPTIONS: { name: CopySetName; label: string }[] = [
		{ name: 'simple', label: 'Simple' },
		{ name: 'original', label: 'Original' }
	];

	onMount(() => {
		try {
			const saved = sessionStorage.getItem(KEY);
			if (OPTIONS.some((o) => o.name === saved)) copy.set = saved as CopySetName;
		} catch {
			// No storage (a private window, blocked site data): the default set stays
		}
	});

	function choose(name: CopySetName) {
		copy.set = name;
		try {
			sessionStorage.setItem(KEY, name);
		} catch {
			// As above: it still switches, it just will not survive a reload
		}
	}
</script>

<div class="copy-toggle mono" role="group" aria-label="Copy set (development only)">
	<span class="label">Copy</span>
	{#each OPTIONS as o (o.name)}
		<button type="button" class:on={copy.set === o.name} aria-pressed={copy.set === o.name} onclick={() => choose(o.name)}>
			{o.label}
		</button>
	{/each}
</div>

<style>
	.copy-toggle {
		position: fixed;
		left: max(12px, env(safe-area-inset-left));
		bottom: max(12px, env(safe-area-inset-bottom));
		z-index: 30;
		display: flex;
		align-items: center;
		gap: 2px;
		padding: 3px;
		border: 1px solid var(--ink);
		border-radius: 999px;
		background: var(--paper-raised);
		box-shadow: 0 6px 18px -8px rgb(13 13 12 / 0.3);
		font-size: 0.6875rem;
		line-height: 1;
	}
	.label {
		padding: 0 6px 0 8px;
		color: var(--ink-3);
	}
	.label::after {
		content: ' ·';
	}
	button {
		appearance: none;
		height: 24px;
		padding: 0 10px;
		border: 0;
		border-radius: 999px;
		background: transparent;
		color: var(--ink-2);
		font: inherit;
		cursor: pointer;
	}
	button:hover {
		color: var(--ink);
	}
	button.on {
		background: var(--ink);
		color: var(--paper);
	}

	/* The portrait layout puts the chapter text at the bottom of the screen: there it would cover the words it is for,
	   so it sits just under the header instead, over the space above the device */
	@media (max-width: 899px), (max-aspect-ratio: 11/10) {
		.copy-toggle {
			bottom: auto;
			top: calc(var(--header-h) + env(safe-area-inset-top) + 4px);
		}
	}
</style>
