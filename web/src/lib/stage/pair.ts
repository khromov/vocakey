// The Bluetooth chapter's composition: the device steps aside and the laptop (laptop.ts) stands behind it on the
// right. The two are fitted together into the room the layout leaves them, which differs a lot by screen: in landscape,
// from the text column to the story box's right edge (or a little past it, where the screen is wider than the box);
// in portrait, the width of the screen, with the laptop allowed to run a little off its right edge.
import { storyBox } from '#lib/layout.ts';
import { BOX_TEXT_END, type Framing } from './framing.ts';

/**
 * The laptop's place relative to the device's centre, at full size: mm (it stands further back, so perspective makes
 * it smaller), its turn towards the device (degrees) and its size (a fraction of a 13-inch laptop's millimetres).
 */
export const LAPTOP_AT = { x: 24, y: -23, z: -60, ry: -22, scale: 0.15 } as const;
/** How far across the screen the device and the laptop reach together, at full size: mm from the device's centre. */
const SPAN = { left: -15.2, right: 43.7 } as const;
/** Kept clear of the text column and the screen's edges, mm. */
const MARGIN = 2.5;
/** Landscape, on a screen wider than the story box: how far past the box the laptop may stand, mm. */
const OVERHANG = 20;
/** Portrait: how much of the laptop the screen's right edge may crop, mm. */
const CROP = 6;
/** The smallest the two are shrunk to fit; with less room than that the laptop is cropped on the right instead. */
const MIN_FIT = 0.72;

export interface PairLayout {
	/** The device's offset from its usual place, mm. */
	deviceX: number;
	/** The scale of the whole composition (the device's size, and the laptop's size and offsets), 0..1. */
	fit: number;
}

/** `pxPerMm`: the stage's pixels per millimetre at the device's distance. */
export function pairLayout(f: Framing, width: number, pxPerMm: number): PairLayout {
	/** A screen x, px, as mm from the device's usual place. */
	const mm = (px: number): number => (px - f.cx * width) / pxPerMm;
	let left: number;
	let right: number;
	if (f.landscape) {
		const box = storyBox(width);
		left = mm(box.left + BOX_TEXT_END * box.width) + MARGIN;
		right = Math.min(mm(width) - MARGIN, mm(box.left + box.width) + OVERHANG);
	} else {
		left = mm(0) + MARGIN;
		right = mm(width) + CROP;
	}
	const room = right - left;
	const span = SPAN.right - SPAN.left;
	const fit = Math.min(1, Math.max(MIN_FIT, room / span));
	// Against the left limit, then centred in whatever room is left over.
	const spare = Math.max(0, room - fit * span);
	return { deviceX: left - fit * SPAN.left + spare / 2, fit };
}
