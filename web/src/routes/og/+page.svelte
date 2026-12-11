<!--
	The share image (Open Graph, Twitter): a 1200 × 630 artboard with the wordmark, the hero's headline, one line, the
	price sticker and the real 3D device, powered on and resting on its Ready screen. scripts/og.mjs photographs it into
	static/og.png as soon as the artboard has data-ready, which this page sets once the screen shows Ready.

	With ?video it is also the share video's set (static/og.mp4, scripts/og-video.mjs): the same artboard, and a hook,
	window.__ogVideo, that poses the device for any moment of the loop and renders that frame at once, so the capture
	is frame-exact however slow the renderer is. Without ?video there is no hook and no sway: the still is as it was.

	Laid out for this one size only, not responsive: it is a picture, and the page is not for visitors.
-->
<script lang="ts">
	import { onMount } from 'svelte';
	import { copy } from '#lib/copy.ts';
	import type { ScreenPlayer } from '#lib/screen/types.ts';
	import { createScreenPlayer } from '#lib/screen/player.ts';
	import { framing } from '#lib/stage/framing.ts';
	import type { Sway } from '#lib/stage/stage.ts';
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

	/** After the screen has started at rest: a frame or two to show it, and the canvas's fade-in (0.5 s, DeviceStage). */
	const SETTLE_MS = 600;

	/** The share video's loop, s: one sway each way and back. */
	const LOOP = 6;
	/**
	 * How far the device sways from the still's pose, at most: turn, tilt and roll in degrees, float in mm (the case is
	 * 45.2 mm tall). Small enough that the sticker, which stays where the still has it, keeps clear of the screen
	 * throughout: by 16 px at the closest, when the device turns to face the viewer, against 30 px in the still.
	 */
	const SWAY = { ry: 10, rx: 2, rz: 1.5, y: 0.8 } as const;

	/**
	 * The sway at time t, s. A slow turn either way (a sine, so it eases at both ends), the tilt and roll going with it
	 * as a hand's would, and a float at twice the rate that lifts it on each way out and lowers it on each way back.
	 * Every term repeats within LOOP, so the last frame flows into the first, and every term is 0 at t = 0, so the first
	 * frame is the still pose: the poster (og.png) gives way to the video without a jump.
	 */
	function swayAt(t: number, out: Sway): void {
		const a = (2 * Math.PI * t) / LOOP;
		out.ry = SWAY.ry * Math.sin(a);
		out.rx = SWAY.rx * Math.sin(a);
		out.rz = SWAY.rz * Math.sin(a);
		out.y = SWAY.y * Math.sin(2 * a);
	}

	/** What ?video puts on window for scripts/og-video.mjs. */
	interface OgVideoHook {
		/** The loop's length, s. */
		loop: number;
		/** Poses the device for time t (s, any value: the loop repeats) and renders that frame before it returns. */
		frame(t: number): void;
	}
	type OgVideoWindow = Window & { __ogVideo?: OgVideoHook };

	// The player is an outside object with getters: kept raw, never proxied
	let player = $state.raw<ScreenPlayer>();
	let ready = $state(false);
	/** The share video's capture only (?video): the sway the stage adds to the pose, written by the hook. */
	let sway = $state.raw<Sway>();
	let stage = $state.raw<ReturnType<typeof DeviceStage>>();

	onMount(() => {
		// The share video's hook: pose the device for time t and render it now, for scripts/og-video.mjs to photograph.
		// Read from the address here, not from page.url: the page is prerendered, without a query.
		const video = new URLSearchParams(location.search).has('video');
		if (video) {
			const s: Sway = { rx: 0, ry: 0, rz: 0, y: 0 };
			sway = s;
			const hook: OgVideoHook = {
				loop: LOOP,
				frame(t: number) {
					swayAt(t, s);
					stage?.draw();
				}
			};
			(window as OgVideoWindow).__ogVideo = hook;
		}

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
			if (video) delete (window as OgVideoWindow).__ogVideo;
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
				<DeviceStage bind:this={stage} {player} getChapter={() => 0} reducedMotion {sway} />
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
