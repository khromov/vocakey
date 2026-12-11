<!--
	The page: a scroll story over a sticky 3D stage, then the install steps.

	Layout contract with the stage (DeviceStage): the stage is a sticky, full-viewport box whose canvas covers it, and
	the chapter text scrolls over it. Landscape (at least 900px wide and 1.1:1) lays out in the story's box, centred and
	at most --story-max wide (#lib/layout.ts): text in a left column, from the gutter to 46% of the box; the device is
	centred at 68% across the box. Otherwise: the device is in the upper part of the viewport and the text sits in the
	bottom 44%.
-->
<script lang="ts">
	import { onMount } from 'svelte';
	import { CHAPTERS } from '#lib/story.ts';
	import { copy } from '#lib/copy.ts';
	import type { ScreenPlayer } from '#lib/screen/types.ts';
	import { createScreenPlayer } from '#lib/screen/player.ts';
	import { trackChapter, snapInStory, smoothstep, type ChapterTracker } from '#lib/scroll.ts';
	import DeviceStage from '#lib/components/DeviceStage.svelte';
	import DevicePlaceholder from '#lib/components/DevicePlaceholder.svelte';
	import ComputerCard from '#lib/components/ComputerCard.svelte';
	import Headline from '#lib/components/Headline.svelte';
	import InstallSection from '#lib/components/InstallSection.svelte';
	import Callouts from '#lib/components/Callouts.svelte';
	import SiteHeader from '#lib/components/SiteHeader.svelte';
	import SiteFooter from '#lib/components/SiteFooter.svelte';
	import PriceBadge, { ON_DEVICE } from '#lib/components/PriceBadge.svelte';

	// The player is an outside object with getters: kept raw, never proxied
	let player = $state.raw<ScreenPlayer>();
	let chapter = $state(0);
	/** Scripts are running: before this the server-rendered text shows as it is, every step fully visible. */
	let live = $state(false);
	let reducedMotion = $state(false);
	let headerSolid = $state(false);
	/** The device has come to rest after its intro spin: the price sticker can land on it. */
	let settled = $state(false);
	/** The stage has drawn the device (or its flat fallback): the placeholder fades out as it fades in. */
	let shown = $state(false);
	/** ... and once that cross-fade is over (0.5 s, DeviceStage.svelte), the placeholder is gone. */
	let placeholderGone = $state(false);
	function onShown(): void {
		shown = true;
		setTimeout(() => (placeholderGone = true), 600);
	}
	let story: HTMLElement;

	let tracker: ChapterTracker | undefined;
	const getChapter = () => tracker?.chapter ?? 0;

	onMount(() => {
		// Followed live: someone the motion bothers turns the setting on without reloading. The screen player keeps the
		// mode it started in (its playback is content, not decoration); the stage and the text slides follow.
		const motion = matchMedia('(prefers-reduced-motion: reduce)');
		reducedMotion = motion.matches;
		const onMotion = (e: MediaQueryListEvent) => (reducedMotion = e.matches);
		motion.addEventListener('change', onMotion);
		tracker = trackChapter(story);
		const stop = tracker.subscribe((c) => (chapter = c));
		const unsnap = snapInStory(tracker);
		// The story reads fine without the device, so a player that cannot start costs only the stage
		let screen: ScreenPlayer | undefined;
		try {
			screen = createScreenPlayer({ reducedMotion });
		} catch (err) {
			console.error('The device screen did not start', err);
		}
		player = screen;
		live = true;

		// The header takes the paper behind it once the story has scrolled out from under it
		let frame = 0;
		const header = () => {
			frame = 0;
			headerSolid = story.getBoundingClientRect().bottom < 64; // --header-h
		};
		const onScroll = () => (frame ||= requestAnimationFrame(header));
		addEventListener('scroll', onScroll, { passive: true });
		header();

		return () => {
			motion.removeEventListener('change', onMotion);
			stop();
			unsnap();
			tracker?.destroy();
			removeEventListener('scroll', onScroll);
			cancelAnimationFrame(frame);
			screen?.dispose();
		};
	});

	/**
	 * A step's text is held in place (sticky) while its chapter is within a quarter of the scroll position, and fades
	 * over the next stretch, so neighbouring steps never show together. It also slides a little: up from below as it
	 * arrives, on up as it leaves. Faded text stays in the accessibility tree (opacity only): it carries the story.
	 * The scroll comes to rest on a step's centre (the scroll snapping in the styles below), so at rest one step's text
	 * shows; the fade starts 0.14 from the step so that a scroll a little off, while it moves or where the browser rounds,
	 * still shows it whole.
	 */
	function copyStyle(i: number, c: number) {
		const d = c - i;
		const opacity = 1 - smoothstep(0.14, 0.4, Math.abs(d));
		const slide = reducedMotion ? 0 : -Math.max(-0.5, Math.min(0.5, d)) * 64;
		return { opacity, slide };
	}

	/** The price sticker is part of the first screen only: it is gone by half way to the second step. */
	function priceStyle(c: number) {
		const t = smoothstep(0.04, 0.45, c);
		return { opacity: 1 - t, lift: reducedMotion ? 0 : -t * 24 };
	}
	const price = $derived(live ? priceStyle(chapter) : undefined);
</script>

<SiteHeader solid={headerSolid} />

<main>
	<section class="story" bind:this={story} aria-label="What it does">
		<div class="stage" class:handover={!placeholderGone} aria-hidden="true">
			<!-- The 3D cross-fades in from the placeholder from the frame its canvas first shows, the same picture. A screen
			     player that cannot start leaves no stage: the picture then stays, a still device for the story. -->
			{#if !placeholderGone}<DevicePlaceholder out={shown} />{/if}
			{#if player}
				<DeviceStage
					{player}
					{getChapter}
					{reducedMotion}
					onsettled={() => (settled = true)}
					onshown={onShown}
					placeholder
				/>
				<ComputerCard {player} {getChapter} {reducedMotion} />
			{/if}
		</div>

		<div class="steps">
			{#each CHAPTERS as ch, i (ch.id)}
				{@const s = live ? copyStyle(i, chapter) : undefined}
				{@const words = copy.text.story[ch.id]}
				<article class="step" data-step={i} aria-labelledby="chapter-{ch.id}">
					<div class="rail">
						<div
							class="copy"
							class:hero={i === 0}
							style:opacity={s?.opacity}
							style:--slide={s ? `${s.slide}px` : null}
						>
							<!-- Only the first screen needs telling that the story goes on below -->
							{#if i === 0}<p class="hint mono" aria-hidden="true">{copy.text.scrollHint}</p>{/if}
							<Headline text={words.headline} level={i === 0 ? 1 : 2} id="chapter-{ch.id}" />
							<p class="lede">{words.body}</p>
						</div>
					</div>
					<!-- At the story's end, where its snapping lets go: the styles' .beyond -->
					{#if i === CHAPTERS.length - 1}<div class="beyond" aria-hidden="true"></div>{/if}
					{#if i === 0 && player}
						<!-- After the hero's text, so a screen reader hears the price after the headline. Only with the
						     device, since it is stuck on the device. It lands once the stage's intro spin (2.4 s, all but
						     still by 2, timed on the same frames) has settled, so never on a turning device. -->
						<div
							class="price"
							style:opacity={price?.opacity}
							style:visibility={price?.opacity === 0 ? 'hidden' : null}
							style:--lift={price ? `${price.lift}px` : null}
							style:--on-x={ON_DEVICE.x}
							style:--on-y={ON_DEVICE.y}
							style:--on-size={ON_DEVICE.size}
						>
							<span class="corner"><PriceBadge show={settled} /></span>
						</div>
					{/if}
				</article>
			{/each}
		</div>
	</section>

	<InstallSection />
	<Callouts />
</main>

<SiteFooter />

<!-- Development only: switches the copy between its two sets (#lib/copy.ts) -->

<style>
	/*
	 * Portrait first. The step text sits in the bottom 44% of the viewport (the device is above it), bottom-aligned.
	 * --copy-top/--copy-h: where a step's text is held while its chapter is current. --dwell: how far either side of
	 * the centred position it stays held (a quarter of a step).
	 */
	.story {
		position: relative;
		--copy-top: 56svh;
		--copy-h: 44svh;
		--dwell: 25svh;
	}

	.stage {
		position: sticky;
		top: 0;
		height: 100svh;
		overflow: clip;
		/* Its own group for the cross-fade's blend below: the canvas adds onto the placeholder, not onto the page */
		isolation: isolate;
	}

	/*
	 * The cross-fade from the placeholder to the 3D: the canvas fades in (DeviceStage.svelte) as the placeholder fades
	 * out, on the same curve, so their opacities always add up to one. Added (plus-lighter), not laid one over the other,
	 * the two then make exactly the picture both show: laid over, the paper would show through the dark device half way,
	 * and the canvas over a placeholder still there would darken the shadow twice. A page that opens further down the
	 * story starts the 3D in another pose: there it is a dissolve.
	 */
	.stage.handover > :global(.stage) {
		mix-blend-mode: plus-lighter;
	}

	.steps {
		position: relative;
		z-index: 1;
		margin-top: -100svh;
		/* The stage under the text keeps its pointer events; only the text itself takes them */
		pointer-events: none;
	}

	/*
	 * The browser's own scroll snapping ends every scroll in the story on a step's centre, where chapter is a whole
	 * number and the step's text fully shown: a fling is aimed there as the finger lifts, so it is one motion (snapInStory
	 * in #lib/scroll.ts has the rest). Mandatory, because proximity would leave the middle third between two steps
	 * unsnapped (Chrome snaps within a third of the viewport, Safari and Firefox within 0.3), and there neither step's
	 * text shows. scroll-snap-stop stays normal, so a hard fling can pass several steps. On the root scroller (html), and
	 * only on this page: the docs have no steps. snapInStory switches it off past the story's end (.unsnapped).
	 */
	:global(html:has([data-step]):not(.unsnapped)) {
		scroll-snap-type: y mandatory;
	}

	/* Centred in the snapport, the viewport: on a phone whose toolbar has slid away that is taller than the step
	   (100svh), and the step's centre is still at the viewport's centre, which is where chapter counts it whole */
	.step {
		position: relative;
		height: 100svh;
		scroll-snap-align: center;
	}

	/* The free area after the story: a snap area from the story's end (the install steps' top, where the header's
	   Install link lands) to past the end of the page. A snap area taller than the viewport is a valid rest wherever it
	   covers the viewport, so mandatory snapping lets the sections after the story scroll freely, and a fling out of
	   the story ends where its momentum does. Its start is a snap position too, the story's last stop: between the last
	   step and the install steps the scroll settles on one or the other, so a nudge down from the last step goes on to
	   the install steps rather than leaving its text half faded over them, and a nudge back up returns to it.
	   scroll-margin makes the area that tall without making the page any longer. */
	.beyond {
		position: absolute;
		top: 100%;
		left: 0;
		width: 1px;
		height: 1px;
		scroll-snap-align: start;
		scroll-margin-bottom: 100000px;
	}

	/* The sticky text's track: it spans the held position plus a dwell either side, so the text stays put for half a
	   step around the moment its step is centred. The last one has no dwell after, so it leaves with the stage. */
	.rail {
		position: absolute;
		inset-inline: 0;
		top: calc(var(--copy-top) - var(--dwell));
		height: calc(var(--copy-h) + 2 * var(--dwell));
	}
	.step:last-child .rail {
		height: calc(var(--copy-h) + var(--dwell));
	}

	.copy {
		position: sticky;
		top: var(--copy-top);
		height: var(--copy-h);
		padding: 0 var(--gutter) max(22px, 3svh, env(safe-area-inset-bottom));
		display: flex;
		flex-direction: column;
		justify-content: flex-end;
		pointer-events: auto;
		container-type: inline-size;
		transform: translateY(var(--slide, 0px));
	}

	.hint {
		color: var(--ink-3);
		margin-bottom: clamp(10px, 2svh, 22px);
	}

	/* As wide as the column allows (the theme's scale evens out the faces' widths), but never taller than the space
	   for it: the height cap may grow only a little with the scale, or the serif's tall lines would crowd the device.
	   --fit is the size as a share of the column, before the face's scale: at 24cqi the longest of the chapters' lines
	   ("Plug it in.", 3 em) about fills it. */
	.copy :global(.headline) {
		font-size: min(calc(var(--display-scale) * var(--fit, 24cqi)), calc(min(var(--display-scale), 1.1) * 10.5svh));
		text-wrap: balance;
		/* The display face's tight leading clips accents and descenders without a little room */
		padding-block: 0.04em;
	}

	.lede {
		margin-top: clamp(12px, 2.2svh, 26px);
		max-width: 24rem;
		color: var(--ink-2);
		font-size: 0.96875rem;
		line-height: 1.5;
		text-wrap: pretty;
	}

	/*
	 * The price sticker, stuck on the device's top right corner like a sticker on a product shot: over the corner of
	 * the case, never its screen. PriceBadge's ON_DEVICE (--on-x, --on-y, --on-size) gives its place and size in units
	 * of the device's height on screen, from the device's centre; --device-x, --device-y and --device here repeat the
	 * shared layout rule (stage/framing.ts) that puts the device there.
	 *
	 * In flow at the top of the first step but sticky at the top of the viewport, where the stage is, so it stays on
	 * the device while it fades instead of scrolling away. Zero height: it takes no room from the step. Its width is the
	 * stage's (100cqw: the viewport's less any scrollbar), which the device is framed by.
	 */
	.price {
		position: sticky;
		top: 0;
		height: 0;
		container-type: inline-size;
		transform: translateY(var(--lift, 0px));
		/* Portrait: across the middle, 34% of the way down, 38% of the height tall but no wider than 58% of the width
		   (the case is 37.6 x 45.2 mm) */
		--device: min(38svh, 58cqw * 45.2 / 37.6);
		--device-x: 50cqw;
		--device-y: 34svh;
	}
	.corner {
		position: absolute;
		left: calc(var(--device-x) + var(--on-x) * var(--device));
		/* Never under the header, should a short window bring the device up to it */
		top: max(
			calc(var(--device-y) + var(--on-y) * var(--device)),
			calc(var(--header-h) + var(--on-size) * var(--device) / 2 + 8px)
		);
		translate: -50% -50%;
		display: flex;
		--badge-size: calc(var(--on-size) * var(--device));
	}

	/* Landscape (the shared layout rule): a left column in the story's box, vertically centred; the device is on the
	   right. The box is centred and at most --story-max wide, so on a very wide screen the text stays near the device. */
	@media (min-width: 900px) and (min-aspect-ratio: 11/10) {
		.story {
			--copy-top: 14svh;
			--copy-h: 72svh;
		}
		.rail {
			max-width: var(--story-max);
			margin-inline: auto;
		}
		/* To 46% of the box, but never into the device. The device is 58% of the height tall, so its left edge is at
		   68% of the box less about 24% of the height (27% for its closest pose, at 1.08 times). On a screen whose box
		   is near square (2560 x 1440: the box is 1560 wide) that reaches into the 46%, and the headline, which grows
		   with the column, would touch the device. */
		.copy {
			width: min(calc(46% - var(--gutter)), calc(68% - 27svh - 32px - var(--gutter)));
			margin-left: var(--gutter);
			padding: 0;
			justify-content: center;
		}
		/* The device is in the story's box (at most --story-max wide, centred), 68% across it and half-way down, 58% of
		   the height tall but no wider than half the box */
		.price {
			--box: min(100cqw, var(--story-max));
			--device: min(58svh, 0.5 * var(--box) * 45.2 / 37.6);
			--device-x: calc(50cqw - var(--box) / 2 + 0.68 * var(--box));
			--device-y: 50svh;
		}
		.copy :global(.headline) {
			font-size: min(calc(var(--display-scale) * var(--fit, 24cqi)), calc(min(var(--display-scale), 1.1) * 16svh));
		}
		.lede {
			font-size: 1.0625rem;
			max-width: 26rem;
		}
	}

	/* The hero's second line, "voice keyboard.", is the longest by far (5.2 em in the italic): smaller, so that it fills
	   the column on one line rather than breaking in two */
	.hero {
		--fit: 14.5cqi;
	}

	/* The first screen's text comes in */
	.hero > :global(*) {
		animation: rise 1.1s var(--ease-out) both;
	}
	.hero > :global(:nth-child(2)) {
		animation-delay: 0.08s;
	}
	.hero > :global(:nth-child(3)) {
		animation-delay: 0.2s;
	}
	@keyframes rise {
		from {
			opacity: 0;
			transform: translateY(28px);
		}
	}
	@keyframes appear {
		from {
			opacity: 0;
		}
	}

	/* A landscape phone (portrait layout, little height): the header would push the sticker down the side of the case,
	   off the corner. The price is in the install steps, so here it simply stays off. */
	@media (max-height: 480px) and (max-aspect-ratio: 11/10), (max-height: 480px) and (max-width: 899px) {
		.price {
			display: none;
		}
	}

	@media (prefers-reduced-motion: reduce) {
		.hero > :global(*) {
			animation: appear 0.3s ease-out both;
		}
	}
</style>
