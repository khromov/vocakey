<!--
	More devices: VocaKey runs on one board today, and is coming to others. Three generic shapes on a shelf, round,
	watch-shaped and square, dark and switched off like locked items, each with "Coming soon" across its screen. They are
	drawn in CSS, not any real product, so none of them promises a particular board. A button opens a new GitHub issue
	with a short template for suggesting one.

	A slow sheen passes over the screens one after another, waking each "Coming soon" a little as it goes. With reduced motion
	they are still.
-->
<script lang="ts">
	import { REPO } from '#lib/site.ts';
	import { copy, lines } from '#lib/copy.svelte.ts';
	type Shape = 'round' | 'watch' | 'square';

	const SHAPES: { shape: Shape; label: string }[] = [
		{ shape: 'round', label: 'Round' },
		{ shape: 'watch', label: 'Watch' },
		{ shape: 'square', label: 'Square' }
	];

	/** A new issue, filled in: the title to finish, and a body with blank lines so the three answers stay apart */
	const SUGGEST = issueUrl(REPO, {
		title: 'Device suggestion: ',
		body: 'Device: \n\nLink: \n\nWhy it would suit VocaKey: \n',
		labels: 'enhancement'
	});

	/** encodeURIComponent, not URLSearchParams: spaces as %20, never "+", so the text arrives exactly as written */
	function issueUrl(repo: string, fields: Record<string, string>): string {
		const query = Object.entries(fields)
			.map(([key, value]) => `${key}=${encodeURIComponent(value)}`)
			.join('&');
		return `${repo}/issues/new?${query}`;
	}

	const t = $derived(copy.text.devices);
	const title = $derived(lines(t.title));
</script>

<section id="devices" class="devices" aria-labelledby="devices-title">
	<header class="words">
		<h3 id="devices-title" class="display">{title[0]}{#if title[1]}{' '}<em>{title[1]}</em>{/if}</h3>
		<p class="body">{t.body}</p>
	</header>

	<ul class="shelf" aria-label="Coming soon">
		{#each SHAPES as { shape, label }, i (shape)}
			<li style:--i={i}>
				<!-- The shapes speak for themselves on screen; a screen reader gets their names -->
				<span class="visually-hidden">{label}</span>
				<div class="device {shape}" aria-hidden="true">
					{#if shape === 'watch'}
						<span class="strap"></span>
						<span class="strap bottom"></span>
					{/if}
					<div class="case">
						<div class="screen">
							<span class="soon mono">{t.comingSoon}</span>
						</div>
						{#if shape === 'watch'}
							<span class="key crown"></span>
						{:else if shape === 'square'}
							<span class="key upper"></span>
							<span class="key lower"></span>
						{/if}
					</div>
				</div>
			</li>
		{/each}
	</ul>

	<p class="ask">
		<a class="button" href={SUGGEST}>
			{t.suggest}
			<svg viewBox="0 0 16 16" width="16" height="16" aria-hidden="true" focusable="false">
				<path
					d="M5 11 11 5M6 4.5h5.5V10"
					fill="none"
					stroke="currentColor"
					stroke-width="1.8"
					stroke-linecap="round"
					stroke-linejoin="round"
				/>
			</svg>
		</a>
	</p>
</section>

<style>
	.devices {
		margin-top: clamp(96px, 15vh, 168px);
		padding-top: clamp(28px, 5vh, 48px);
		border-top: 1px solid var(--ink);
	}

	/* Phones: the headline over its line. Wider: side by side on the callouts' 7:5 split. */
	.words {
		display: grid;
		gap: 14px;
	}
	h3 {
		font-size: calc(var(--display-scale-small) * clamp(2rem, 4.4vw, 3.5rem));
		line-height: 0.95;
		text-wrap: balance;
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
		text-wrap: pretty;
	}

	/*
	 * The shelf. Every size below is in --u, one drawing unit, so the three keep their proportions and stay in a row at
	 * any width. The row is 662 units wide with its gaps: on phones it takes nearly the column's width (half a pixel
	 * a unit on a 390px phone); wider, it grows with the window to a little over a pixel a unit.
	 */
	.shelf {
		--u: min((100vw - 2 * var(--gutter)) / 700, 0.75px);
		display: flex;
		justify-content: center;
		gap: calc(64 * var(--u));
		margin-top: clamp(48px, 8vh, 88px);
	}
	/* Each drawing centred in a box as tall as the tallest (the watch with its straps), so the labels share a line */
	li {
		display: grid;
		grid-template-rows: calc(256 * var(--u));
		justify-items: center;
		align-items: center;
	}

	.device {
		position: relative;
		display: grid;
		place-items: center;
	}

	/* The case: a dull graphite, not the glossy black of the live device up the page, lit from the top left */
	.case {
		position: relative;
		background: linear-gradient(155deg, #4a4a48 0%, #2e2e2d 42%, #252524 100%);
		box-shadow:
			inset 0 1px 0 rgb(255 255 255 / 0.12),
			inset 0 0 0 1px rgb(255 255 255 / 0.04),
			0 2px 4px rgb(13 13 12 / 0.08),
			0 24px 44px -22px rgb(13 13 12 / 0.36);
	}
	/* The screen: off, so nearly black, the label the only thing on it */
	.screen {
		position: absolute;
		display: grid;
		place-items: center;
		overflow: hidden;
		background: radial-gradient(circle at 50% 42%, #161616, #0a0a0a 72%);
		box-shadow: inset 0 0 0 1px rgb(0 0 0 / 0.5);
	}

	/* A round screen in a round bezel */
	.round .case {
		width: calc(200 * var(--u));
		aspect-ratio: 1;
		border-radius: 50%;
	}
	.round .screen {
		inset: 7%;
		border-radius: 50%;
	}

	/* A rounded-rectangle face, a crown on its side, and the stubs of a strap above and below it */
	.watch {
		padding: calc(36 * var(--u)) 0;
	}
	.watch .case {
		width: calc(150 * var(--u));
		height: calc(184 * var(--u));
		border-radius: calc(40 * var(--u));
	}
	.watch .screen {
		inset: calc(9 * var(--u));
		border-radius: calc(31 * var(--u));
	}
	/* Each stub tucks under the case and ends in a soft square, darker towards its end, where it would bend away. The
	   bottom one is the top one turned over. */
	.strap {
		position: absolute;
		top: 0;
		left: 50%;
		width: calc(100 * var(--u));
		height: calc(56 * var(--u));
		translate: -50% 0;
		border-radius: calc(12 * var(--u)) calc(12 * var(--u)) 0 0;
		background: linear-gradient(90deg, #262625, #3a3a38 50%, #262625);
	}
	.strap::after {
		content: '';
		position: absolute;
		inset: 0;
		border-radius: inherit;
		background: linear-gradient(rgb(0 0 0 / 0.28), rgb(0 0 0 / 0) 70%);
	}
	.strap.bottom {
		top: auto;
		bottom: 0;
		scale: 1 -1;
	}

	/* Buttons on the right edge, like the live device's */
	.key {
		position: absolute;
		right: calc(-4 * var(--u));
		width: calc(6 * var(--u));
		border-radius: calc(3 * var(--u));
		background: linear-gradient(90deg, #1c1c1b, #3c3c3a);
		translate: 0 -50%;
	}
	.crown {
		top: 32%;
		height: calc(30 * var(--u));
	}
	.upper,
	.lower {
		height: calc(22 * var(--u));
	}
	.upper {
		top: 32%;
	}
	.lower {
		top: 52%;
	}

	/* A square screen in a square body, two buttons on its side */
	.square .case {
		width: calc(184 * var(--u));
		aspect-ratio: 1;
		border-radius: calc(26 * var(--u));
	}
	.square .screen {
		inset: calc(12 * var(--u));
		border-radius: calc(12 * var(--u));
	}

	/* What every screen says. It wraps to two lines where the screen is small. */
	.soon {
		position: relative;
		max-width: 72%;
		/* Shrinks more slowly than the drawing, so it stays legible on a phone */
		font-size: clamp(9px, 6px + 6 * var(--u), 13px);
		letter-spacing: 0.06em;
		line-height: 1.3;
		text-align: center;
		color: rgb(255 255 255 / 0.5);
	}

	/* A faint reflection across the glass, and the sheen: a soft band of light that crosses each screen in turn */
	.screen::before,
	.screen::after {
		content: '';
		position: absolute;
		inset: 0;
		pointer-events: none;
	}
	.screen::before {
		background: linear-gradient(128deg, rgb(255 255 255 / 0.07), rgb(255 255 255 / 0) 34%);
	}
	.screen::after {
		background: linear-gradient(105deg, transparent 34%, rgb(255 255 255 / 0.07) 50%, transparent 66%);
		translate: -100% 0;
	}

	/* Each device a beat after the one before it, so the light travels along the shelf */
	@media (prefers-reduced-motion: no-preference) {
		.screen::after {
			animation: sheen 8s var(--ease-in-out) calc(var(--i) * 0.45s) infinite;
		}
		.soon {
			animation: wake 8s var(--ease-in-out) calc(var(--i) * 0.45s) infinite;
		}
	}
	/* Across in the first third, then a long rest */
	@keyframes sheen {
		0% {
			translate: -100% 0;
		}
		34%,
		100% {
			translate: 100% 0;
		}
	}
	/* The label brightens while the light is over it */
	@keyframes wake {
		0%,
		34%,
		100% {
			color: rgb(255 255 255 / 0.5);
		}
		17% {
			color: rgb(255 255 255 / 0.8);
		}
	}

	/* The install step's button: ink, round, lifting a little under the pointer. The arrow says it leaves the page. */
	.ask {
		display: flex;
		flex-direction: column;
		align-items: center;
		gap: 14px;
		margin-top: clamp(40px, 7vh, 64px);
	}
	.button {
		display: inline-flex;
		align-items: center;
		gap: 10px;
		height: 52px;
		padding: 0 22px 0 26px;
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
	.button svg {
		flex: none;
		color: var(--device-mint);
		transition: transform 0.25s var(--ease-out);
	}
	.button:hover svg {
		transform: translate(2px, -2px);
	}

	@media (min-width: 760px) {
		.shelf {
			--u: min(0.052vw + 0.25px, 1.1px);
		}
		.words {
			grid-template-columns: minmax(0, 7fr) minmax(0, 5fr);
			gap: 48px;
			align-items: end;
		}
		.body {
			/* Sits on the headline's baseline, near enough */
			padding-bottom: 0.3em;
		}
	}

	@media (prefers-reduced-motion: reduce) {
		.button,
		.button svg {
			transition: none;
		}
		.button:hover,
		.button:hover svg {
			transform: none;
		}
	}
</style>
