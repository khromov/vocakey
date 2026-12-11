<!--
	The device placeholder's photo booth (DevicePlaceholder.svelte shows what it takes). scripts/placeholder.mjs opens it
	and reads window.__placeholder once the page has data-ready.

	It renders the real 3D stage twice, at the size and framing of a phone's portrait stage scaled up, with the screen on
	and at rest on Ready, as the stage's first frame has it: the intro's first frame, which is the stage's first frame,
	and the hero pose at rest, which is its first frame with reduced motion. It crops both to one box centred on the
	device's centre, the place the layout rule puts the device, measured in device heights, and encodes them as WebP
	with alpha.
-->
<script lang="ts">
	import { onMount } from 'svelte';
	import { createScreenPlayer } from '#lib/screen/player.ts';
	import type { ScreenPlayer } from '#lib/screen/types.ts';
	import { CASE } from '#lib/stage/device.ts';
	import { framing } from '#lib/stage/framing.ts';
	import { createStage } from '#lib/stage/stage.ts';

	/** A phone's portrait stage (390 × 844) at 3×, so the device comes out about 816 px tall. */
	const W = 1170;
	const H = 2532;
	/**
	 * The device's height in the images, px. The intro's picture goes inline into the page's stylesheet, so it has to
	 * be small: this is about as sharp as the 3D device on a phone, whose canvas renders at 1.75× (some 480 to 530 px
	 * for the device), and soft on a large screen at 2×, for the moment before the 3D takes over there.
	 */
	const SIZE = 600;
	/** WebP quality. Much of the size is the alpha (the shadow's), which the encoder keeps lossless whatever this is. */
	const QUALITY = 0.8;
	/** Room left round the device and its shadow, in device heights. */
	const MARGIN = 0.02;

	/** What window.__placeholder holds for the script. */
	interface Capture {
		/** The images' box, in device heights (the device's centre is at its centre), and their size in px. */
		box: { w: number; h: number; width: number; height: number };
		/** Each pose, as a WebP data URL. */
		images: Record<'intro' | 'rest', string>;
	}
	type CaptureWindow = Window & { __placeholder?: Capture; __placeholderError?: string };

	let host: HTMLDivElement;
	let ready = $state(false);

	/** Copies the stage's canvas now, while its drawing buffer still holds the frame just rendered. */
	function grab(src: HTMLCanvasElement): HTMLCanvasElement {
		const c = document.createElement('canvas');
		c.width = src.width;
		c.height = src.height;
		c.getContext('2d')!.drawImage(src, 0, 0);
		return c;
	}

	/** The smallest rectangle holding every pixel that is not fully transparent. */
	function opaqueBounds(c: HTMLCanvasElement): { x0: number; y0: number; x1: number; y1: number } {
		const { data } = c.getContext('2d')!.getImageData(0, 0, c.width, c.height);
		let x0 = c.width;
		let y0 = c.height;
		let x1 = 0;
		let y1 = 0;
		for (let y = 0; y < c.height; y++) {
			for (let x = 0; x < c.width; x++) {
				if (data[(y * c.width + x) * 4 + 3] === 0) continue;
				if (x < x0) x0 = x;
				if (x >= x1) x1 = x + 1;
				if (y < y0) y0 = y;
				if (y >= y1) y1 = y + 1;
			}
		}
		return { x0, y0, x1, y1 };
	}

	function encode(src: HTMLCanvasElement, sx: number, sy: number, sw: number, sh: number, w: number, h: number) {
		const c = document.createElement('canvas');
		c.width = w;
		c.height = h;
		const g = c.getContext('2d')!;
		g.imageSmoothingQuality = 'high';
		g.drawImage(src, sx, sy, sw, sh, 0, 0, w, h);
		return c.toDataURL('image/webp', QUALITY);
	}

	onMount(() => {
		// The screen as the stage's first frame shows it: on, at rest on the first scene (boot's Ready). Reduced motion
		// loads only the stills, and comes to the same picture.
		const screen = createScreenPlayer({ reducedMotion: true });
		let gone = false;
		screen.ready.then(() => {
			if (gone) return;
			screen.powerOn();
			screen.update(0, 0);
			if (screen.scene !== 'boot' || screen.time === 0) {
				(window as CaptureWindow).__placeholderError = "the screen's still did not load";
				return;
			}
			capture(screen, () => gone).catch((err: unknown) => {
				(window as CaptureWindow).__placeholderError = `the stage did not start: ${String(err)}`;
			});
		});
		return () => {
			gone = true;
			screen.dispose();
		};
	});

	async function capture(screen: ScreenPlayer, gone: () => boolean): Promise<void> {
		const stage = await createStage(host, {
			player: screen,
			getChapter: () => 0,
			reducedMotion: false,
			manual: true,
			placeholder: true
		});
		// The page went while the stage was being built
		if (gone()) {
			stage?.destroy();
			return;
		}
		if (!stage) {
			(window as CaptureWindow).__placeholderError = 'no WebGL 2';
			return;
		}
		const canvas = host.querySelector('canvas')!;
		// The stage's canvas is sized by its host at a pixel ratio of 1 (scripts/placeholder.mjs): one canvas pixel per
		// CSS pixel, so the layout rule's numbers apply to it directly.
		if (canvas.width !== W || canvas.height !== H) {
			(window as CaptureWindow).__placeholderError = `canvas is ${canvas.width} × ${canvas.height}, not ${W} × ${H}`;
			stage.destroy();
			return;
		}

		stage.draw();
		const intro = grab(canvas);
		stage.setReducedMotion(true);
		stage.draw();
		const rest = grab(canvas);
		stage.destroy();

		// The device's centre and height in the stage, by the layout rule the stage frames it with (framing.ts)
		const f = framing(W, H);
		const cx = f.cx * W;
		const cy = f.cy * H;
		const device = Math.min(f.height * H, (f.maxWidth * W * CASE.h) / CASE.w);

		// One box for both, centred on the device's centre, so that the page can place either the same way
		let hx = 0;
		let hy = 0;
		for (const shot of [intro, rest]) {
			const b = opaqueBounds(shot);
			// Nothing drawn (a renderer that failed quietly) would make an empty box, and blank pictures
			if (b.x1 <= b.x0 || b.y1 <= b.y0) {
				(window as CaptureWindow).__placeholderError = 'the stage drew nothing';
				return;
			}
			hx = Math.max(hx, cx - b.x0, b.x1 - cx);
			hy = Math.max(hy, cy - b.y0, b.y1 - cy);
		}
		// In whole hundredths of a device height, and whole even pixels at SIZE, so the images' pixels and the page's
		// box agree exactly
		const up = (x: number) => Math.ceil(x * 50) / 50;
		const w = up((2 * hx) / device + 2 * MARGIN);
		const h = up((2 * hy) / device + 2 * MARGIN);
		const width = Math.round(w * SIZE);
		const height = Math.round(h * SIZE);
		// The source rectangle, centred on the device's centre
		const sw = w * device;
		const sh = h * device;
		const images = {
			intro: encode(intro, cx - sw / 2, cy - sh / 2, sw, sh, width, height),
			rest: encode(rest, cx - sw / 2, cy - sh / 2, sw, sh, width, height)
		};
		(window as CaptureWindow).__placeholder = { box: { w, h, width, height }, images };
		ready = true;
	}
</script>

<svelte:head>
	<meta name="robots" content="noindex" />
</svelte:head>

<div class="booth" data-placeholder data-ready={ready || null}>
	<div class="stage" bind:this={host} style:width="{W}px" style:height="{H}px"></div>
</div>

<style>
	.booth {
		background: var(--paper);
	}

	.stage {
		position: relative;
	}

	.stage :global(canvas) {
		display: block;
		width: 100%;
		height: 100%;
	}
</style>
