<!--
	The device, flat, in the 3D model's proportions (Waveshare's drawing): a 37.6 x 45.2 mm case with ~8.5 mm corners,
	the 28.70 x 34.94 mm screen centred in it with 3.43 mm corners, and BOOT, the USB-C port and PWR on the right edge
	at 29 %, 51 % and 73 % of the height. Whatever is passed in fills the screen (an image or a video of it).

	It fills the width of its container; the container decides the size.
-->
<script lang="ts">
	import type { Snippet } from 'svelte';

	let { children }: { children: Snippet } = $props();
</script>

<div class="case">
	<div class="glass" aria-hidden="true"></div>
	<div class="screen">{@render children()}</div>
	<div class="sheen" aria-hidden="true"></div>
	<span class="key boot" aria-hidden="true"></span>
	<span class="port" aria-hidden="true"></span>
	<span class="key pwr" aria-hidden="true"></span>
</div>

<style>
	.case {
		position: relative;
		width: 100%;
		aspect-ratio: 37.6 / 45.2;
		border-radius: 22.6% / 18.8%;
		background: linear-gradient(155deg, #2b2c2e 0%, #121213 38%, #0a0a0b 100%);
		box-shadow:
			inset 0 1px 0 rgb(255 255 255 / 0.14),
			inset 0 0 0 1px rgb(255 255 255 / 0.05),
			0 2px 4px rgb(13 13 12 / 0.12),
			0 28px 60px -18px rgb(13 13 12 / 0.45);
	}
	/* The black glass over nearly the whole face, a thin rim of case around it */
	.glass,
	.sheen {
		position: absolute;
		inset: 3.4% 2.8%;
		border-radius: 20% / 16.6%;
	}
	.glass {
		background: #000;
		box-shadow: inset 0 0 0 1px rgb(255 255 255 / 0.06);
	}
	/* The screen, in millimetres of the case: 4.45 mm in from the sides, 5.13 mm from the top */
	.screen {
		position: absolute;
		left: calc(4.45 / 37.6 * 100%);
		top: calc(5.13 / 45.2 * 100%);
		width: calc(28.7 / 37.6 * 100%);
		height: calc(34.94 / 45.2 * 100%);
		border-radius: 11.95% / 9.82%;
		overflow: hidden;
		background: #000;
	}
	.screen > :global(img),
	.screen > :global(video) {
		display: block;
		width: 100%;
		height: 100%;
		object-fit: cover;
	}
	/* A faint reflection across the glass, over the screen */
	.sheen {
		background: linear-gradient(128deg, rgb(255 255 255 / 0.09), rgb(255 255 255 / 0) 34%);
		pointer-events: none;
	}
	.key,
	.port {
		position: absolute;
		right: -1.2%;
		width: 2.4%;
		border-radius: 2px;
		transform: translateY(-50%);
	}
	.key {
		height: 11%;
		background: linear-gradient(90deg, #0b0b0c, #2a2b2d);
	}
	.boot {
		top: 29%;
	}
	.pwr {
		top: 73%;
	}
	.port {
		top: 51%;
		height: 18%;
		right: -0.4%;
		width: 1.4%;
		background: #050505;
	}
</style>
