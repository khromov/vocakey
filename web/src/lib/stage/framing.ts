// The shared layout rule: where the device sits in the sticky, full-viewport stage, so the page's text and the device
// never collide. The page's CSS follows the same rule (DeviceStage.svelte's fallback and DevicePlaceholder.svelte
// mirror these numbers too).
import { storyBox } from '#lib/layout.ts';

export interface Framing {
	landscape: boolean;
	/** The device's centre, as fractions of the stage's width and height. */
	cx: number;
	cy: number;
	/** The device's height, as a fraction of the stage's height ... */
	height: number;
	/** ... unless that would make it wider than this fraction of the stage's width. */
	maxWidth: number;
}

/** Landscape: at least 900 px wide and 1.1 times wider than tall. Text on the left, the device on the right. */
export function isLandscape(w: number, h: number): boolean {
	return w >= 900 && w / h >= 1.1;
}

/** Landscape: where the text column ends, and the device's centre and widest extent, as fractions of the story box
 * (layout.ts). The page's CSS lays the text out by the same numbers. */
export const BOX_TEXT_END = 0.46;
const BOX_CX = 0.68;
const BOX_MAX_WIDTH = 0.5;

export function framing(w: number, h: number): Framing {
	if (!isLandscape(w, h)) return { landscape: false, cx: 0.5, cy: 0.34, height: 0.38, maxWidth: 0.58 };
	// The story's text and the device share a centred box, so on a very wide screen the device stays beside the text
	// instead of drifting off to the far right.
	const box = storyBox(w);
	return {
		landscape: true,
		cx: (box.left + BOX_CX * box.width) / w,
		cy: 0.5,
		height: 0.58,
		maxWidth: (BOX_MAX_WIDTH * box.width) / w
	};
}
