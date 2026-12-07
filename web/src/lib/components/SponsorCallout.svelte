<!--
	A short ask: VocaKey is free, and sponsoring its author on GitHub keeps it going. A headline, one line and a button
	like the install step's, with an emerald heart in it. The line leaves "open source" to the point just below it.
-->
<script lang="ts">
	import { SPONSORS } from '#lib/site.ts';
	import { copy, lines } from '#lib/copy.svelte.ts';

	const t = $derived(copy.text.sponsor);
	const title = $derived(lines(t.title));
</script>

<section id="sponsor" class="sponsor" aria-labelledby="sponsor-title">
	<h3 id="sponsor-title" class="display">{title[0]}{#if title[1]}{' '}<em>{title[1]}</em>{/if}</h3>

	<div class="ask">
		<p class="body">{t.body}</p>
		<p class="row">
			<a class="button" href={SPONSORS}>
				<svg class="heart" viewBox="0 0 16 16" width="16" height="16" aria-hidden="true" focusable="false">
					<path
						d="M8 14.2C3.4 11.3 1 8.7 1 5.8 1 3.6 2.7 2 4.7 2c1.4 0 2.6.7 3.3 1.9C8.7 2.7 9.9 2 11.3 2 13.3 2 15 3.6 15 5.8c0 2.9-2.4 5.5-7 8.4Z"
						fill="currentColor"
					/>
				</svg>
				{t.button}
			</a>
		</p>
	</div>
</section>

<style>
	.sponsor {
		display: grid;
		grid-template-columns: minmax(0, 1fr);
		gap: 14px;
		margin-top: clamp(96px, 15vh, 168px);
		padding-top: clamp(28px, 5vh, 48px);
		border-top: 1px solid var(--ink);
	}

	h3 {
		font-size: calc(var(--display-scale-small) * clamp(2rem, 4.4vw, 3.5rem));
		line-height: 0.95;
		/* The display face's tight leading clips descenders without a little room */
		padding-bottom: 0.04em;
	}
	/* The second half in the display face's accent (the serif's italic), like the story's headlines */
	h3 em {
		font-style: var(--display-accent);
	}

	.body {
		max-width: 26rem;
		color: var(--ink-2);
		/* Where it wraps, two even lines rather than a stray last word */
		text-wrap: balance;
	}

	.row {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		gap: 12px 16px;
		margin-top: 22px;
	}

	/* The install step's button: ink, round, lifting a little under the pointer */
	.button {
		display: inline-flex;
		align-items: center;
		gap: 10px;
		height: 52px;
		padding: 0 26px 0 22px;
		border-radius: 999px;
		background: var(--ink);
		color: var(--paper);
		font-size: 1rem;
		font-weight: 600;
		letter-spacing: -0.005em;
		text-decoration: none;
		white-space: nowrap;
		transition:
			transform 0.2s var(--ease-out),
			box-shadow 0.2s var(--ease-out);
	}
	.button:hover {
		transform: translateY(-1px);
		box-shadow: 0 8px 22px rgb(13 13 12 / 0.18);
	}
	.button:active {
		transform: translateY(0);
		box-shadow: none;
	}

	/* The device's emerald, like the arrow in the speech services' ink bubble: the page's one accent */
	.heart {
		flex: none;
		width: 1.1em;
		height: 1.1em;
		color: var(--device-mint);
	}
	.button:hover .heart {
		animation: beat 0.9s var(--ease-out);
	}
	@keyframes beat {
		20% {
			transform: scale(1.22);
		}
		40% {
			transform: scale(0.96);
		}
		60% {
			transform: scale(1.12);
		}
	}

	/* Wider: on the callouts' 7:5 split, the headline left, the ask right; both start under the rule */
	@media (min-width: 760px) {
		.sponsor {
			grid-template-columns: minmax(0, 7fr) minmax(0, 5fr);
			gap: 48px;
			align-items: start;
		}
	}

	@media (prefers-reduced-motion: reduce) {
		.button:hover {
			transform: none;
		}
		.button:hover .heart {
			animation: none;
		}
	}
</style>
