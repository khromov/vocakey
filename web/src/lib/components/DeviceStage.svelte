<!--
	The 3D device for the scroll story. Fills its positioned parent (the sticky, full-viewport stage) with a transparent
	canvas; the device sits where the shared layout rule says (stage/framing.ts). Without WebGL, or once the stage's
	context is gone for good, it falls back to a flat CSS device at the same place, with the player's canvas as its
	screen. Decorative: hidden from assistive tech.

	The stage, and three.js with it (~150 kB gzipped), is not one of the page's own modules but loaded on its own, so
	the page hydrates without waiting for it: on a slow connection it was the last thing the page waited for, by more
	than a second. Its download starts as soon as this module runs in a browser, before the page hydrates, so the 3D
	comes no later. Until it is in, the home page shows its placeholder.
-->
<script lang="ts" module>
	import { browser } from '$app/env';

	/** The stage's module, asked for at once in a browser. Never in the prerender, which has no use for three.js. */
	const stageModule = browser ? import('#lib/stage/stage.ts') : undefined;
	// A failed load is handled where the stage starts (onMount, below): not an unhandled rejection meanwhile
	stageModule?.catch(() => {});
</script>

<script lang="ts">
	import { onMount, tick } from 'svelte';
	import type { ScreenPlayer } from '#lib/screen/types.ts';
	import type { StageHandle, Sway } from '#lib/stage/stage.ts';
	import { runFallback } from '#lib/stage/fallback.ts';

	interface Props {
		player: ScreenPlayer;
		/** The scroll position as a chapter number (story.ts), read every frame. */
		getChapter: () => number;
		reducedMotion: boolean;
		/** Once the device has come to rest after its intro (at once for the flat fallback, which has none). */
		onsettled?: () => void;
		/** Once the device is drawn: the 3D's first frame, or the flat fallback. */
		onshown?: () => void;
		/** The share video's sway (routes/og/ only; StageOptions.sway). */
		sway?: Sway;
		/** The page shows DevicePlaceholder until the first frame (StageOptions.placeholder). */
		placeholder?: boolean;
	}
	let { player, getChapter, reducedMotion, onsettled, onshown, sway, placeholder }: Props = $props();

	let host: HTMLDivElement;
	let screenSlot: HTMLDivElement | undefined = $state();
	let fallback = $state(false);
	/**
	 * State, so that the effect below runs again once the stage has started (asynchronously, after its first run) and
	 * follows reducedMotion from then on. A plain variable read null there, never read the prop, and so never re-ran.
	 */
	let stage = $state.raw<StageHandle | null>(null);

	onMount(() => {
		let gone = false;
		let stop: (() => void) | undefined;

		/** The flat device, in place of a stage that did not start or whose context did not come back. */
		async function flat(): Promise<void> {
			fallback = true;
			onsettled?.();
			onshown?.();
			await tick();
			if (!gone && screenSlot) stop = runFallback(screenSlot, player, getChapter);
		}

		void (async () => {
			// A stage that fails to load or to start (createStage has given its context back) costs only the 3D: the
			// flat device stands in. Thrown out of here, the error would only be logged as unhandled.
			let started: StageHandle | null = null;
			try {
				const { createStage } = await stageModule!;
				// A task of its own for three.js's evaluation, before the stage's build
				await new Promise((resolve) => setTimeout(resolve, 0));
				if (gone) return;
				started = await createStage(host, {
					player,
					getChapter,
					reducedMotion,
					onSettled: () => onsettled?.(),
					onShown: () => onshown?.(),
					// Its context is gone for good: the flat device stands in for the rest of the visit
					onLost: () => {
						stage?.destroy();
						stage = null;
						void flat();
					},
					sway,
					placeholder
				});
			} catch (err) {
				console.error('The 3D stage did not start', err);
			}
			if (gone) {
				started?.destroy();
				return;
			}
			if (started) {
				stage = started;
				return;
			}
			await flat();
		})();

		return () => {
			gone = true;
			stage?.destroy();
			stage = null;
			stop?.();
		};
	});

	$effect(() => {
		stage?.setReducedMotion(reducedMotion);
	});

	/** Renders a frame now (StageHandle.draw), for the share video's capture; nothing without the 3D stage. */
	export function draw(): void {
		stage?.draw();
	}
</script>

<div class="stage" bind:this={host} aria-hidden="true">
	{#if fallback}
		<div class="flat-device">
			<div class="flat-glass"></div>
			<div class="flat-screen" bind:this={screenSlot}></div>
		</div>
	{/if}
</div>

<style>
	.stage {
		position: absolute;
		inset: 0;
		overflow: hidden;
		pointer-events: none;
		container-type: size;
	}

	/* Fades in as the home page's placeholder fades out on the same curve (DevicePlaceholder.svelte; +page.svelte removes
	   it after 600 ms), while the 3D holds its first pose (INTRO_HOLD, stage.ts): change them together. */
	.stage :global(.stage-canvas) {
		display: block;
		width: 100%;
		height: 100%;
		opacity: 0;
		transition: opacity 0.5s var(--ease-out, ease-out);
	}
	.stage :global(.stage-canvas.is-shown) {
		opacity: 1;
	}

	/*
	 * The fallback, framed by the same rule as the 3D device (stage/framing.ts): portrait, centred at 34 % of the height
	 * and 38 % of it tall, no wider than 58 % of the width; landscape, in the story's centred box (at most --story-max
	 * wide), at 68 % across it and half-way down, 58 % of the height tall and no wider than half the box.
	 * 37.6 × 45.2 mm case, a 28.70 × 34.94 mm display centred in it.
	 */
	.flat-device {
		position: absolute;
		left: 50%;
		top: 34%;
		/* In as the canvas would come in, over the placeholder going out */
		animation: flat-in 0.5s var(--ease-out, ease-out) both;
		height: min(38cqh, 58cqw * 45.2 / 37.6);
		aspect-ratio: 37.6 / 45.2;
		translate: -50% -50%;
		border-radius: 22.6% / 18.8%;
		background: linear-gradient(160deg, #2a2a2d 0%, #121214 38%, #0b0b0c 100%);
		box-shadow:
			inset 0 1px 0 rgb(255 255 255 / 0.12),
			0 2.2cqh 3cqh -1.6cqh rgb(0 0 0 / 0.45);
	}
	@container (min-width: 900px) and (min-aspect-ratio: 11 / 10) {
		.flat-device {
			--box: min(100cqw, var(--story-max, 1560px));
			left: calc((100cqw - var(--box)) / 2 + 0.68 * var(--box));
			top: 50%;
			height: min(58cqh, 0.5 * var(--box) * 45.2 / 37.6);
		}
	}
	@keyframes flat-in {
		from {
			opacity: 0;
		}
	}
	.flat-glass {
		position: absolute;
		inset: 4.98% 5.98%;
		border-radius: 18.9% / 15.4%;
		background: linear-gradient(150deg, #1b1b1e 0%, #050506 45%);
	}
	.flat-screen {
		position: absolute;
		left: 50%;
		top: 50%;
		width: 76.33%;
		height: 77.3%;
		translate: -50% -50%;
		border-radius: 11.95% / 9.82%;
		overflow: hidden;
		background: #000;
	}
	.flat-screen :global(canvas) {
		display: block;
		width: 100%;
		height: 100%;
	}
</style>
