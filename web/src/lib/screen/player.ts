// The device's screen, playing the real firmware's frames (frames.ts, cut by tools/site_screens.py) as the story
// scrolls. The contract is ScreenPlayer in types.ts.
//
// Each scene's frames are painted, patch by patch, onto a 368 × 448 panel canvas, which is drawn at 2× onto the
// output canvas with a cross-fade, the touch indicator and the power-on ramp on top. update() draws only when one of
// those changed, so a scene at rest costs nothing and the stage uploads its texture only when it must.
//
// At the first chapter the screen comes on already showing its scene at rest, from that scene's still: the page's
// placeholder shows the device with that picture on it (DevicePlaceholder.svelte), and the 3D's first frame must be
// the same. Scrolled back to, the scene plays as any other does. Coming on at any other chapter (a scroll position
// restored on load), the screen powers on and plays that chapter's scene, as it always did.
//
// Files load as they are needed: every scene's still (a few kB each) first, and `ready` waits for the manifest and the
// first scene's still; once the screen is on, the frames of the chapter the scroll is at and of the one after it, and
// the rest while the browser is idle. A scene whose frames are late or failed (they are asked for again, less and less
// often) shows its still meanwhile, so the screen, and what reads it (the cable, the BOOT key, the computer card),
// always follow the chapter.
//
// A chapter whose scene the manifest does not have (its take is recorded and cut after the chapter is written) has no
// still either: it stands in with the scene of the nearest chapter before it that has one. Scrolled to, the screen so
// keeps the picture it has; arrived at directly (a scroll position restored on load), it still lights up.
import { CHAPTERS, type ScreenScene } from '#lib/story.ts';
import { atlasUrl, loadManifest, stillUrl, type Manifest, type SceneData, type Tap } from './frames.ts';
import type { ScreenPlayer, ScreenPlayerOptions } from './types.ts';

const PANEL_W = 368;
const PANEL_H = 448;
const SCALE = 2;
const OUT_W = PANEL_W * SCALE;
const OUT_H = PANEL_H * SCALE;

/** A scene that starts on a different picture from the one on screen fades into it. */
const FADE_S = 0.12;
/** With reduced motion every change is a cross-fade between resting pictures, a little slower. */
const FADE_REDUCED_S = 0.2;
/** Power-on: the panel's light comes up out of black as boot starts. */
const POWER_S = 0.5;
/** The touch indicator: a soft disc where the finger lands, on the panel's scale. */
const TOUCH_R = 28;
const TOUCH_ALPHA = 0.34;
const TOUCH_IN_S = 0.07;
const TOUCH_OUT_S = 0.23;
/** The longest step one update takes, so a tab that stalled resumes where it was instead of jumping ahead. */
const MAX_DT = 0.1;
/** A scene whose frames have not come this long after the scroll reached it shows its still until they do. */
const STILL_AFTER_S = 0.4;
/** A scene whose files failed is asked for again after this long, doubling with each failure up to RETRY_MAX_S. */
const RETRY_S = 2;
const RETRY_MAX_S = 30;
/** Without requestIdleCallback (Safari), the pause before each scene the idle loader fetches. */
const IDLE_FALLBACK_MS = 1000;

/** Scenes in the order the story reaches them, which is the order the idle loader fetches them in. */
const ORDER: ScreenScene[] = [...new Set(CHAPTERS.map((c) => c.screen))];

const smooth = (t: number) => t * t * (3 - 2 * t);

/** A touch indicator at a scene time: its opacity and radius (panel px), or null when it is not showing. */
function touchAt(tap: Tap, time: number): { a: number; r: number; moving: boolean } | null {
	const age = time - tap.t;
	if (age < 0) return null;
	const down = tap.held ? Infinity : Math.max(tap.hold, TOUCH_IN_S);
	if (age < down) {
		// lands a little large and settles, like a fingertip pressing in
		const k = smooth(Math.min(1, age / TOUCH_IN_S));
		return { a: TOUCH_ALPHA * k, r: TOUCH_R * (1.18 - 0.18 * k), moving: age < TOUCH_IN_S };
	}
	const k = (age - down) / TOUCH_OUT_S;
	if (k >= 1) return null;
	return { a: TOUCH_ALPHA * (1 - smooth(k)), r: TOUCH_R * (1 + 0.22 * smooth(k)), moving: true };
}

/** The index of the chapter nearest a scroll position. */
function chapterAt(chapter: number): number {
	const i = Number.isFinite(chapter) ? Math.round(chapter) : 0;
	return Math.max(0, Math.min(CHAPTERS.length - 1, i));
}

function makeCanvas(w: number, h: number): [HTMLCanvasElement, CanvasRenderingContext2D] {
	const c = document.createElement('canvas');
	c.width = w;
	c.height = h;
	const g = c.getContext('2d', { alpha: false });
	if (!g) throw new Error('screen: no 2D canvas');
	return [c, g];
}

/**
 * Fetched and decoded off the main thread. A bitmap, not an <img>: Chromium's canvas decodes an image again on its
 * first drawImage even after decode(), which stalls the frame a scene starts on.
 */
async function loadImage(src: string): Promise<ImageBitmap> {
	const res = await fetch(src);
	if (!res.ok) throw new Error(`HTTP ${res.status}`);
	return createImageBitmap(await res.blob());
}

/** Runs fn when the browser has nothing else to do (or, without requestIdleCallback, after a pause). */
function whenIdle(fn: () => void): void {
	if (typeof window.requestIdleCallback === 'function') window.requestIdleCallback(() => fn());
	else setTimeout(fn, IDLE_FALLBACK_MS);
}

export function createScreenPlayer(opts: ScreenPlayerOptions): ScreenPlayer {
	const reduced = opts.reducedMotion;
	const [canvas, g] = makeCanvas(OUT_W, OUT_H);
	/** The current scene's picture, built up frame by frame. */
	const [panel, pg] = makeCanvas(PANEL_W, PANEL_H);
	/** What was on screen when the scene changed, faded out from. */
	const [prev, prevG] = makeCanvas(OUT_W, OUT_H);
	pg.imageSmoothingEnabled = false; // patches go on 1:1, at whole pixels
	g.imageSmoothingEnabled = true;
	g.imageSmoothingQuality = 'high';
	g.fillStyle = '#000';
	g.fillRect(0, 0, OUT_W, OUT_H);

	let manifest: Manifest | null = null;
	let marks: ScreenPlayer['marks'] = {};
	/** Decoded atlases, by index, and each scene's still (its resting picture). */
	const atlases: (ImageBitmap | undefined)[] = [];
	const stills = new Map<ScreenScene, ImageBitmap>();
	const loads = new Map<string, Promise<void>>();
	/** Scenes asked for, until they can play or (after a failure) their pause has passed; and that pause, s. */
	const asked = new Set<ScreenScene>();
	const retryIn = new Map<ScreenScene, number>();

	let disposed = false;
	let on = false;
	/** The scene the scroll is at, and for how long (s); null until the screen is on. */
	let wanted: ScreenScene | null = null;
	let wantedFor = 0;
	/** The scene on screen, and its data once one has started. */
	let scene: ScreenScene = ORDER[0];
	let data: SceneData | null = null;
	/** The scene on screen is its still, standing in until its frames have loaded. */
	let standIn = false;
	let time = 0;
	/** The last frame painted into the panel. */
	let frame = -1;
	/** Seconds into the cross-fade or the power-on ramp; -1 when there is none. */
	let fadeT = -1;
	let fadeLength = FADE_S;
	let powerT = -1;
	/** A touch indicator is in the picture. */
	let touchShown = false;
	/** Drawn but not yet reported by update(). The black we start with counts. */
	let dirty = true;

	/** Loads once and never rejects. A file that fails is reported and forgotten, so that asking again retries it. */
	function once(key: string, src: string, done: (img: ImageBitmap) => void): Promise<void> {
		let p = loads.get(key);
		if (!p) {
			p = loadImage(src).then(
				(img) => {
					if (disposed) img.close();
					else done(img);
				},
				(err: unknown) => {
					loads.delete(key);
					console.warn(`screen: could not load ${src}`, err);
				}
			);
			loads.set(key, p);
		}
		return p;
	}

	/** A scene's frames, or undefined before the manifest has loaded or for a scene it does not have (yet). */
	function sceneData(s: ScreenScene): SceneData | undefined {
		return manifest?.scenes[s];
	}

	/** What chapter `at` shows: its scene, or if that is not cut yet, the nearest one before it that is. */
	function sceneFor(at: number): ScreenScene {
		for (let i = at; i > 0; i--) if (sceneData(CHAPTERS[i].screen)) return CHAPTERS[i].screen;
		return CHAPTERS[0].screen;
	}

	function loadStill(s: ScreenScene): Promise<void> {
		if (!sceneData(s)) return Promise.resolve();
		return once(`still:${s}`, stillUrl(s), (img) => stills.set(s, img));
	}

	/** A scene's still and, unless motion is reduced, the atlases its frames are cut from. */
	function loadScene(s: ScreenScene): Promise<void> {
		const d = sceneData(s);
		if (!manifest || !d) return Promise.resolve();
		if (reduced) return loadStill(s);
		const m = manifest;
		return Promise.all([
			loadStill(s),
			...d.atlases.map((i) => once(`atlas:${i}`, atlasUrl(m.atlases[i]), (img) => (atlases[i] = img)))
		]).then(() => undefined);
	}

	function playable(s: ScreenScene): boolean {
		const d = sceneData(s);
		if (!d) return false;
		if (reduced) return stills.has(s);
		return d.atlases.every((i) => atlases[i]);
	}

	/**
	 * Loads a scene the story needs. If it still cannot play afterwards (a file failed), it can be asked for again only
	 * after a pause that doubles with each failure, since update() asks for the chapter's scene every frame.
	 */
	function request(s: ScreenScene): Promise<void> {
		// A scene the manifest lacks has nothing to ask for, now or later
		if (asked.has(s) || !sceneData(s) || playable(s)) return Promise.resolve();
		asked.add(s);
		return loadScene(s).then(() => {
			if (disposed || playable(s)) return;
			const wait = retryIn.get(s) ?? RETRY_S;
			retryIn.set(s, Math.min(wait * 2, RETRY_MAX_S));
			setTimeout(() => asked.delete(s), wait * 1000);
		});
	}

	/** Every scene not loaded yet, one at a time, when the browser has nothing else to do. */
	function loadRestWhenIdle(): void {
		const rest = ORDER.filter((s) => sceneData(s) && !playable(s));
		const next = (): void =>
			whenIdle(() => {
				const s = rest.shift();
				if (s && !disposed) void loadScene(s).then(next);
			});
		next();
	}

	const ready: Promise<void> = (async () => {
		// The first scene's still is all the screen needs to come on, and its address is known without the manifest:
		// fetched alongside it, not a round trip after it. (A scene without a still file has none to fetch.)
		let first: Promise<void> = Promise.resolve();
		try {
			const src = stillUrl(ORDER[0]);
			first = once(`still:${ORDER[0]}`, src, (img) => stills.set(ORDER[0], img));
		} catch {
			// no still for it: the manifest will not have the scene either
		}
		try {
			manifest = await loadManifest();
			marks = Object.fromEntries(Object.entries(manifest.scenes).map(([k, v]) => [k, v.marks]));
		} catch (err) {
			console.warn('screen: could not load its frames', err);
			return;
		}
		const uncut = ORDER.filter((s) => !sceneData(s));
		if (uncut.length) console.info(`screen: no frames yet for ${uncut.join(', ')} (tools/site_screens.py)`);
		// Every still now (a few kB each), so that any chapter has a picture while its frames are on their way. The first
		// scene's is all the screen needs to come on.
		for (const s of ORDER) void loadStill(s);
		await first;
		await loadStill(ORDER[0]); // again, if that first try failed
		// Frames wait until the screen is on: update() asks for them.
	})();

	/** The picture on screen, when it is a scene's first or resting one; null otherwise. */
	function shownKey(): string | null {
		if (!data || fadeT >= 0 || touchShown) return null;
		if (frame === 0) return data.head;
		if (frame === data.frames.length - 1) return data.tail;
		return null;
	}

	function paint(ops: number[]): void {
		const m = manifest!;
		const c = m.cell;
		const p = m.patches;
		for (let i = 0; i < ops.length; i += 3) {
			const at = ops[i] * 5;
			const w = p[at + 3] * c;
			const h = p[at + 4] * c;
			pg.drawImage(atlases[p[at]]!, p[at + 1] * c, p[at + 2] * c, w, h, ops[i + 1] * c, ops[i + 2] * c, w, h);
		}
	}

	/**
	 * Plays a scene from its first frame, or shows it at rest from its still (reduced motion, or frames not loaded).
	 * `wake`: the screen comes on showing it at rest, at once, and stays so (the placeholder's picture).
	 */
	function start(s: ScreenScene, still: boolean, wake = false): void {
		const next = manifest!.scenes[s];
		const fromBlack = !data;
		if (!wake && (reduced || (!fromBlack && shownKey() !== (still ? next.tail : next.head)))) {
			prevG.drawImage(canvas, 0, 0);
			fadeT = 0;
			fadeLength = reduced ? FADE_REDUCED_S : FADE_S;
		} else {
			fadeT = -1;
		}
		if (fromBlack && !reduced && !wake) powerT = 0;
		scene = s;
		data = next;
		standIn = still && !reduced && !wake;
		if (still) {
			// no playback: the resting picture, and the time at which the scene would have come to rest
			pg.drawImage(stills.get(s)!, 0, 0);
			frame = next.frames.length - 1;
			time = next.duration;
		} else {
			pg.fillStyle = '#000';
			pg.fillRect(0, 0, PANEL_W, PANEL_H);
			paint(next.frames[0]);
			frame = 0;
			time = 0;
		}
	}

	/** Paints the frames up to the current time; true if the picture changed. */
	function advance(): boolean {
		const d = data!;
		const target = Math.min(d.frames.length - 1, Math.floor(time * d.fps + 1e-6));
		let changed = false;
		for (; frame < target; ) {
			const ops = d.frames[++frame];
			if (ops.length) {
				paint(ops);
				changed = true;
			}
		}
		return changed;
	}

	/** Draws the touch indicators for the scene's time, at the opacity the new picture is drawn with. */
	function drawTouches(alpha: number): void {
		touchShown = false;
		if (reduced || !data) return;
		for (const tap of data.taps) {
			const t = touchAt(tap, time);
			if (!t) continue;
			touchShown = true;
			const x = tap.x * SCALE;
			const y = tap.y * SCALE;
			const r = t.r * SCALE;
			const a = t.a * alpha;
			const grad = g.createRadialGradient(x, y, 0, x, y, r);
			// a flat disc with a soft rim: reads as a fingertip, not a glow
			grad.addColorStop(0, `rgba(255,255,255,${a})`);
			grad.addColorStop(0.84, `rgba(255,255,255,${a})`);
			grad.addColorStop(1, 'rgba(255,255,255,0)');
			g.fillStyle = grad;
			g.beginPath();
			g.arc(x, y, r, 0, Math.PI * 2);
			g.fill();
		}
	}

	function draw(): void {
		let alpha = 1;
		if (fadeT >= 0) {
			g.globalAlpha = 1;
			g.drawImage(prev, 0, 0);
			alpha = smooth(Math.min(1, fadeT / fadeLength));
		}
		g.globalAlpha = alpha;
		g.drawImage(panel, 0, 0, OUT_W, OUT_H);
		drawTouches(alpha);
		g.globalAlpha = 1;
		if (powerT >= 0) {
			g.fillStyle = '#000';
			g.globalAlpha = 1 - smooth(Math.min(1, powerT / POWER_S));
			g.fillRect(0, 0, OUT_W, OUT_H);
			g.globalAlpha = 1;
		}
		if (fadeT >= fadeLength) fadeT = -1;
		if (powerT >= POWER_S) powerT = -1;
	}

	return {
		canvas,
		ready,
		powerOn() {
			on = true;
		},
		update(chapter, dt) {
			if (disposed) return false;
			dt = Math.min(Math.max(Number.isFinite(dt) ? dt : 0, 0), MAX_DT);
			let changed = dirty;
			dirty = false;
			if (!on || !manifest) return changed;

			const at = chapterAt(chapter);
			const want = sceneFor(at);
			void request(want);
			if (want !== wanted) {
				// The first time, the screen is on and in view: from now on the other scenes load when the browser is idle
				if (wanted === null) loadRestWhenIdle();
				wanted = want;
				wantedFor = 0;
				// and the next chapter's at once, so that scrolling on finds it ready
				if (at + 1 < CHAPTERS.length) void request(CHAPTERS[at + 1].screen);
			} else {
				wantedFor += dt;
			}

			let started = false;
			if (!data && at === 0 && sceneData(want) && stills.has(want)) {
				// At the first chapter the screen comes on already showing its scene at rest, as the placeholder does
				start(want, true, true);
				started = changed = true;
			} else if (want !== scene || !data || standIn) {
				if (playable(want)) {
					start(want, reduced);
					started = changed = true;
				} else if ((want !== scene || !data) && stills.has(want) && wantedFor >= STILL_AFTER_S) {
					// its frames are late or failed: its resting picture until they come, so the screen matches the chapter
					start(want, true);
					started = changed = true;
				}
				// otherwise the picture on screen stays a moment longer
			}
			if (!data) return changed;

			if (!started) {
				if (fadeT >= 0) fadeT += dt;
				if (powerT >= 0) powerT += dt;
				if (!reduced) time += dt;
			}
			if (!reduced && advance()) changed = true;
			if (fadeT >= 0 || powerT >= 0) changed = true;
			if (!reduced && !changed) {
				// a touch indicator coming, going or moving, over a picture that is otherwise still
				let shown = false;
				for (const tap of data.taps) {
					const t = touchAt(tap, time);
					if (t) shown = true;
					if (t?.moving) changed = true;
				}
				if (shown !== touchShown) changed = true;
			}
			if (changed) draw();
			return changed;
		},
		get scene() {
			return scene;
		},
		get time() {
			return time;
		},
		get marks() {
			return marks;
		},
		still(s) {
			// The URLs are known without the manifest; a scene with no still file at all has none to give
			try {
				return stillUrl(s);
			} catch {
				return '';
			}
		},
		dispose() {
			disposed = true;
			for (const img of [...atlases, ...stills.values()]) img?.close();
			atlases.length = 0;
			stills.clear();
			// zero-sized canvases hand their memory back at once (Safari counts canvas memory against a page limit)
			for (const c of [panel, prev, canvas]) c.width = c.height = 0;
		}
	};
}
