// The device's screen as captured from the real firmware: what tools/site_screens.py writes into ./frames/, and the
// URLs Vite gives those files (hashed, and relative to wherever the site is served from).
//
// Frames are stored as changes. A scene's first frame is painted over black, each later frame over the one before;
// a frame is a list of patches (rectangles on a 16 px grid) cut out of the atlases. Positions and sizes are in cells.
import type { ScreenScene } from '#lib/story.ts';

export interface Tap {
	/** Seconds from the scene's start when the finger lands. */
	t: number;
	/** Where, on the 368 × 448 panel. */
	x: number;
	y: number;
	/** Seconds it stays down (0: a short tap). */
	hold: number;
	/** Still down when the scene comes to rest (talk rests on Listening, with the button held). */
	held?: boolean;
}

export interface SceneData {
	fps: number;
	/** Seconds; the last frame is the resting one. */
	duration: number;
	/** Indexes into Manifest.atlases: all of them must be loaded before the scene can play. */
	atlases: number[];
	/** Per frame: [patch, x, y, patch, x, y, …], painted over the frame before (the first over black). [] when unchanged. */
	frames: number[][];
	/** Short hashes of the first and last pictures: when one scene starts on the picture another rests on, no fade. */
	head: string;
	tail: string;
	/** Named moments, seconds from the start (types.ts, ScreenPlayer.marks). */
	marks: Record<string, number>;
	taps: Tap[];
}

export interface Manifest {
	/** The panel, px: [368, 448]. */
	size: [number, number];
	/** The grid, px. */
	cell: number;
	/** File names in ./frames/. */
	atlases: string[];
	/** Flat, five numbers a patch: atlas, x, y, width, height (cells). */
	patches: number[];
	scenes: Record<ScreenScene, SceneData>;
}

const urls = import.meta.glob<string>('./frames/*.webp', {
	query: '?url',
	import: 'default',
	eager: true
});

function url(file: string): string {
	const u = urls[`./frames/${file}`];
	if (!u) throw new Error(`screen: no frames/${file} (run tools/site_screens.py)`);
	return u;
}

/** The manifest, as its own chunk: it is ~57 kB of numbers that only the screen needs. */
export async function loadManifest(): Promise<Manifest> {
	return (await import('./frames/manifest.json')).default as unknown as Manifest;
}

export function atlasUrl(file: string): string {
	return url(file);
}

/** A scene's resting picture, 368 × 448. */
export function stillUrl(scene: ScreenScene): string {
	return url(`still-${scene}.webp`);
}

/** The setup screen with its QR code at 736 × 896, for the install section. */
export const SETUP_STILL_2X = url('still-setup@2x.webp');
