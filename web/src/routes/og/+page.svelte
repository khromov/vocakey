<!--
	The share image (Open Graph, Twitter): a 1200 × 630 artboard with the wordmark, the hero's headline, one line, the
	price sticker and the real 3D device, powered on and resting on its Ready screen. scripts/og.mjs photographs it into
	static/og.png as soon as the artboard has data-ready, which this page sets once the screen shows Ready.

	Laid out for this one size only, not responsive: it is a picture, and the page is not for visitors.
-->
<script lang="ts">
	import { onMount } from 'svelte';
	import { copy } from '#lib/copy.svelte.ts';
	import type { ScreenPlayer } from '#lib/screen/types.ts';
	import { createScreenPlayer } from '#lib/screen/player.ts';
	import { framing } from '#lib/stage/framing.ts';
	import DeviceStage from '#lib/components/DeviceStage.svelte';
	import Headline from '#lib/components/Headline.svelte';
	import PriceBadge, { ON_DEVICE } from '#lib/components/PriceBadge.svelte';

	/**
	 * Where the device goes on the artboard: the centre of its case and the case's height, px. Low enough that the
	 * sticker on its corner keeps a margin from the artboard's top edge, level with the wordmark; far enough right
	 * that the headline's long second line has the room on its left.
	 */
	const DEVICE = { x: 920, y: 318, height: 400 };

	/** The price sticker on the case's top right corner, as on the page: its centre and size, px. Whole pixels, and an
	 * even size, so that centring it lands it on whole pixels too. */
	const STICKER = {
		x: Math.round(DEVICE.x + ON_DEVICE.x * DEVICE.height),
		y: Math.round(DEVICE.y + ON_DEVICE.y * DEVICE.height),
		size: 2 * Math.round((ON_DEVICE.size * DEVICE.height) / 2)
	};

	/**
	 * The stage frames the device by the page's layout rule (stage/framing.ts), which sizes and places it by the box it
	 * is given. So give it a landscape box whose rule puts the device where DEVICE says: tall enough that the rule's
	 * height fraction comes to DEVICE.height, wide enough to be landscape, and moved so that the rule's centre lands on
	 * DEVICE's. It is larger than the artboard, which clips it. Whole pixels throughout: a canvas placed on a half pixel
	 * is resampled, and the device would come out soft.
	 */
	function stageBox(): { left: number; top: number; width: number; height: number } {
		// The rule's height fraction is the same for every landscape box; any one tells it.
		const height = Math.round(DEVICE.height / framing(1600, 900).height);
		const width = Math.max(900, Math.round(height * 1.25));
		const f = framing(width, height);
		return {
			left: Math.round(DEVICE.x - f.cx * width),
			top: Math.round(DEVICE.y - f.cy * height),
			width,
			height
		};
	}
	const box = stageBox();

	/** After the screen has started at rest: its cross-fade from black (0.2 s), and a frame or two to show it. */
	const SETTLE_MS = 600;

	// The player is an outside object with getters: kept raw, never proxied
	let player = $state.raw<ScreenPlayer>();
	let ready = $state(false);

	onMount(() => {
		// Reduced motion: the screen goes straight to each scene's resting picture, which for boot is Ready, and the
		// stage skips its intro spin and idle float, so every run photographs the same pose.
		const screen = createScreenPlayer({ reducedMotion: true });
		player = screen;

		// The player's time is 0 until a scene has started; at rest it is the scene's full length.
		let raf = 0;
		let timer = 0;
		const watch = (): void => {
			if (screen.scene === 'boot' && screen.time > 0) {
				timer = window.setTimeout(() => document.fonts.ready.then(() => (ready = true)), SETTLE_MS);
			} else {
				raf = requestAnimationFrame(watch);
			}
		};
		raf = requestAnimationFrame(watch);

		return () => {
			cancelAnimationFrame(raf);
			clearTimeout(timer);
			screen.dispose();
		};
	});
</script>

<svelte:head>
	<meta name="robots" content="noindex" />
</svelte:head>

<div class="frame">
	<div class="og" data-og data-ready={ready || null}>
		<div
			class="stage"
			style:left="{box.left}px"
			style:top="{box.top}px"
			style:width="{box.width}px"
			style:height="{box.height}px"
		>
			{#if player}
				<DeviceStage {player} getChapter={() => 0} reducedMotion />
			{/if}
		</div>

		<p class="wordmark display">VocaKey</p>

		<div class="copy">
			<Headline text={copy.text.story.hello.headline} level={1} />
			<p class="line">{copy.text.meta.shareLine}</p>
		</div>

		<div class="price" style:left="{STICKER.x}px" style:top="{STICKER.y}px">
			<PriceBadge animated={false} size="{STICKER.size}px" />
		</div>
	</div>
</div>

<style>
	/* In a browser window of any size the artboard sits in the middle; at 1200 × 630 (og.mjs) it is the window. */
	.frame {
		min-height: 100vh;
		display: grid;
		place-items: safe center;
	}

	.og {
		position: relative;
		width: 1200px;
		height: 630px;
		overflow: hidden;
		background: var(--paper);
	}

	.stage {
		position: absolute;
	}

	.wordmark {
		position: absolute;
		left: 64px;
		top: 48px;
		font-size: 46px;
		letter-spacing: var(--display-tracking-small);
		line-height: 1;
	}

	.copy {
		position: absolute;
		left: 64px;
		bottom: 58px;
	}
	/* The second line, "voice keyboard.", is 5.2 em long in the italic: at this size it ends well short of the device */
	.copy :global(.headline) {
		font-size: 124px;
		/* The face's tight leading clips accents and descenders without a little room */
		padding-block: 0.04em;
	}
	.line {
		margin-top: 22px;
		color: var(--ink-2);
		font-size: 34px;
		line-height: 1.2;
		letter-spacing: -0.01em;
	}

	/* Centred on its place (STICKER), over the case's corner like a sticker, clear of the screen */
	.price {
		position: absolute;
		translate: -50% -50%;
		display: flex;
	}
</style>
