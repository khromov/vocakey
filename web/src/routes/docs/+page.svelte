<!--
	The docs' index: each doc with its one sentence, as ruled rows like the install steps.
-->
<script lang="ts">
	import SiteHeader from '#lib/components/SiteHeader.svelte';
	import SiteFooter from '#lib/components/SiteFooter.svelte';
	import { DOCS, docHref } from '#lib/docs.ts';
	import { copy } from '#lib/copy.ts';

	const t = $derived(copy.text.docs);
</script>

<SiteHeader solid />

<main class="index">
	<header>
		<h1 class="display">{t.title}</h1>
		<p class="intro">{t.intro}</p>
	</header>

	<ul>
		{#each DOCS as { slug } (slug)}
			<li>
				<a href={docHref(slug)}>
					<span class="name display">{t.pages[slug].label}</span>
					<span class="about">{t.pages[slug].description}</span>
					<svg viewBox="0 0 16 16" width="20" height="20" aria-hidden="true">
						<path
							d="M3 8h10M8.5 3.5 13 8l-4.5 4.5"
							fill="none"
							stroke="currentColor"
							stroke-width="1.6"
							stroke-linecap="round"
							stroke-linejoin="round"
						/>
					</svg>
				</a>
			</li>
		{/each}
	</ul>
</main>

<SiteFooter />

<style>
	.index {
		padding: calc(var(--header-h) + clamp(48px, 10vh, 112px)) max(var(--gutter), calc((100% - var(--section-max)) / 2))
			clamp(72px, 12vh, 140px);
	}

	h1 {
		font-size: calc(var(--display-scale) * clamp(3.5rem, 12vw, 7rem));
		line-height: 0.9;
		padding-bottom: 0.04em;
	}
	.intro {
		margin-top: 18px;
		max-width: 30rem;
		color: var(--ink-2);
		font-size: 1.0625rem;
		text-wrap: pretty;
	}

	ul {
		margin-top: clamp(48px, 8vh, 88px);
		border-bottom: 1px solid var(--ink);
	}
	li {
		border-top: 1px solid var(--ink);
	}
	/* Phones: the name over its sentence, the arrow at the end of the name's line. Wider: name, sentence and arrow
	   on one row, on the install steps' proportions. */
	a {
		display: grid;
		grid-template-columns: minmax(0, 1fr) auto;
		gap: 8px 16px;
		padding: 22px 0 26px;
		text-decoration: none;
	}
	.name {
		font-size: calc(var(--display-scale-small) * clamp(1.75rem, 3.2vw, 2.5rem));
		letter-spacing: var(--display-tracking-small);
		line-height: 1;
	}
	.about {
		grid-column: 1;
		max-width: 34rem;
		color: var(--ink-2);
		text-wrap: pretty;
	}
	svg {
		grid-column: 2;
		grid-row: 1;
		align-self: center;
		color: var(--ink-2);
		transition:
			transform 0.25s var(--ease-out),
			color 0.2s ease;
	}
	a:hover svg {
		color: var(--accent-ink);
		transform: translateX(4px);
	}
	a:hover .name {
		text-decoration: underline;
		text-decoration-color: var(--device-mint);
		text-decoration-thickness: 2px;
		text-underline-offset: 0.16em;
	}

	@media (min-width: 760px) {
		a {
			grid-template-columns: minmax(0, 5fr) minmax(0, 6fr) auto;
			align-items: baseline;
			gap: 24px;
			padding: 28px 0 32px;
		}
		.about {
			grid-column: 2;
			grid-row: 1;
		}
		svg {
			grid-column: 3;
			align-self: center;
		}
	}

	@media (prefers-reduced-motion: reduce) {
		svg {
			transition: none;
		}
		a:hover svg {
			transform: none;
		}
	}
</style>
