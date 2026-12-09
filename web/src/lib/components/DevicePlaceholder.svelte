<!--
	The device as a picture, where the 3D stage will draw it, for the seconds before it does: the stage needs three.js
	(150 kB), the page's scripts and its shaders first, and on a phone that leaves the top of the first screen empty for
	a while.

	It is the stage's own first frame (scripts/placeholder.mjs renders it from the stage, the screen on Ready): the
	intro's first pose, or with reduced motion the hero pose at rest. So the page can cross-fade the canvas in for it,
	unseen (+page.svelte): `out` fades it out on the canvas's curve. Decorative, like the stage.

	The intro's picture is inlined into the page's stylesheet (vite.config.ts), which the first paint waits for anyway:
	so it is there with the first paint, on any connection. Fetched as an image, it waited for its share of the line with
	the fonts and the scripts, and on a slow one came seconds after the text. In the markup it would have gone into the
	page's scripts as well, which repeat its markup for hydration. The resting picture is only for reduced motion, and is
	fetched.

	Placed by the shared layout rule (stage/framing.ts), as DeviceStage's flat fallback is: the picture's box
	(placeholder/box.json, in device heights) is centred on the device's centre.
-->
<script lang="ts">
	import box from '#lib/stage/placeholder/box.json';

	interface Props {
		/** The 3D has shown its first frame: fade out as its canvas fades in. */
		out?: boolean;
	}
	let { out = false }: Props = $props();
</script>

<div class="frame" class:out aria-hidden="true">
	<div class="device-placeholder" style:--w={box.w} style:--h={box.h}></div>
</div>

<style>
	.frame {
		position: absolute;
		inset: 0;
		overflow: hidden;
		pointer-events: none;
		container-type: size;
		/* The canvas's fade-in, the other way (DeviceStage.svelte): change them together */
		transition: opacity 0.5s var(--ease-out, ease-out);
	}
	.frame.out {
		opacity: 0;
	}

	/* Portrait: the device's centre at 34 % of the height, the device 38 % of it tall but no wider than 58 % of the width
	   (the case is 37.6 × 45.2 mm). */
	.device-placeholder {
		position: absolute;
		--device: min(38cqh, 58cqw * 45.2 / 37.6);
		left: 50%;
		top: 34%;
		width: calc(var(--w) * var(--device));
		height: calc(var(--h) * var(--device));
		translate: -50% -50%;
		background: url('../stage/placeholder/intro.webp') center / 100% 100% no-repeat;
	}
	@media (prefers-reduced-motion: reduce) {
		.device-placeholder {
			background-image: url('../stage/placeholder/rest.webp');
		}
	}

	/* Landscape: in the story's centred box (at most --story-max wide), 68 % across it and half-way down, 58 % of the
	   height tall but no wider than half the box. */
	@container (min-width: 900px) and (min-aspect-ratio: 11 / 10) {
		.device-placeholder {
			--box: min(100cqw, var(--story-max, 1560px));
			--device: min(58cqh, 0.5 * var(--box) * 45.2 / 37.6);
			left: calc((100cqw - var(--box)) / 2 + 0.68 * var(--box));
			top: 50%;
		}
	}
</style>
