// Where the device is, chapter by chapter, and how the scroll position blends between those poses.
import { CHAPTERS } from '#lib/story.ts';

export interface Pose {
	/** Tilt, degrees. Positive tips the top edge away, so the face looks a little up at a camera above it. */
	rx: number;
	/** Turn, degrees. Negative turns the right edge (BOOT, USB-C, PWR) towards the viewer. */
	ry: number;
	/** Roll, degrees. Positive is counter-clockwise. */
	rz: number;
	/** Nudge within the frame, millimetres (the device is 45.2 mm tall). */
	x: number;
	y: number;
	/** Size relative to the layout's framing (1 = the shared layout rule). */
	s: number;
}

/** What else is on stage, 0..1 each, blended like the pose. From the story's flags. */
export interface Extras {
	boot: number;
	cable: number;
	rings: number;
	/** The computer (laptop.ts) that the Bluetooth chapter links to. */
	laptop: number;
}

export type StageState = Pose & Extras;

export const POSES: Record<string, Pose> = {
	// The hero: three-quarters, the right edge and its buttons just showing, a touch of roll for life.
	hello: { rx: 10, ry: -27, rz: 4, x: 0, y: 0, s: 1 },
	// Turned to show the right edge, where BOOT goes in under a thumb.
	talk: { rx: 6, ry: -52, rz: -5, x: 0, y: 0, s: 1.02 },
	// Nearly front-on and a little closer: the screen has to be read.
	type: { rx: 4, ry: -9, rz: 0, x: 0, y: 0, s: 1.08 },
	// The other way a little, as if the hand moved for Send.
	send: { rx: 7, ry: 12, rz: -3, x: 0, y: 0, s: 1.05 },
	// Back the other way, tipped: second thoughts.
	undo: { rx: 3, ry: -17, rz: 5, x: 0, y: 0, s: 1.05 },
	// The right edge towards the viewer so the port reads, room on the right for the cable.
	usb: { rx: 8, ry: -63, rz: 0, x: -5, y: 2, s: 1.02 },
	// Smaller and turned a little towards the laptop behind it on the right; the stage moves it aside for the laptop
	// and shrinks the two to fit by the room the layout leaves (pair.ts).
	pair: { rx: 2, ry: 10, rz: 0, x: 0, y: 0, s: 0.8 },
	// Back from the laptop to face the viewer, close and square: the Phrases list has to be read.
	phrases: { rx: 3, ry: 4, rz: 0, x: 0, y: 0, s: 1.08 }
};

const FALLBACK: Pose = POSES.hello;

/** The stage for each chapter, in story order. */
export const CHAPTER_STATES: StageState[] = CHAPTERS.map((c) => ({
	...(POSES[c.id] ?? FALLBACK),
	boot: c.bootKey ? 1 : 0,
	cable: c.cable ? 1 : 0,
	rings: c.rings ? 1 : 0,
	// Bluetooth is the chapter about the link, so it shows what the device links to.
	laptop: c.rings ? 1 : 0
}));

// Indexed loops over this, not for..of: these run every frame and must not allocate iterators.
const KEYS = [
	'rx',
	'ry',
	'rz',
	'x',
	'y',
	's',
	'boot',
	'cable',
	'rings',
	'laptop'
] as const satisfies readonly (keyof StageState)[];

/** A fresh state, for callers to keep and write into. */
export function stageState(from: StageState = CHAPTER_STATES[0]): StageState {
	return { ...from };
}

/** Fraction of each step spent holding the chapter's pose (half on each side of the integer). */
const HOLD = 0.32;

function smootherstep(t: number): number {
	return t * t * t * (t * (t * 6 - 15) + 10);
}

/**
 * The scroll position's target state: each chapter holds its pose around its integer value and eases into the next
 * between them. Writes into `out`.
 */
export function sampleStage(chapter: number, out: StageState): StageState {
	const last = CHAPTER_STATES.length - 1;
	const c = Math.min(Math.max(chapter, 0), last);
	const i = Math.min(Math.floor(c), last - 1);
	const f = c - i;
	const t = smootherstep(Math.min(Math.max((f - HOLD / 2) / (1 - HOLD), 0), 1));
	const a = CHAPTER_STATES[i];
	const b = CHAPTER_STATES[i + 1];
	for (let n = 0; n < KEYS.length; n++) out[KEYS[n]] = a[KEYS[n]] + (b[KEYS[n]] - a[KEYS[n]]) * t;
	return out;
}

/** Copies chapter `index`'s state into `out` (reduced motion: no blending by scroll). */
export function chapterStage(index: number, out: StageState): StageState {
	const s = CHAPTER_STATES[Math.min(Math.max(index, 0), CHAPTER_STATES.length - 1)];
	for (let n = 0; n < KEYS.length; n++) out[KEYS[n]] = s[KEYS[n]];
	return out;
}

/** Frame-rate independent exponential approach of `from` to `to`, `rate` per second. */
export function damp(from: number, to: number, rate: number, dt: number): number {
	return to + (from - to) * Math.exp(-rate * dt);
}

/** Moves every field of `cur` towards `target`. */
export function dampStage(cur: StageState, target: StageState, rate: number, dt: number): void {
	for (let n = 0; n < KEYS.length; n++) cur[KEYS[n]] = damp(cur[KEYS[n]], target[KEYS[n]], rate, dt);
}
