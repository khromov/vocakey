// The 3D stage: the device on a transparent canvas, posed by the scroll, its screen fed by the ScreenPlayer.
//
// One loop does everything per frame: read the scroll position, damp the pose towards that chapter's, add the intro
// spin, pointer parallax and idle float on top, let the player draw, then render the contact shadow and the scene.
// It runs only while the stage is on screen and the tab is visible, and allocates nothing per frame. Left off screen
// for a while, it gives its WebGL context back (sleep), and asks for it again as the story comes back near (wake).
//
// It starts only once the shaders are compiled (compileAsync): with KHR_parallel_shader_compile the browser compiles
// them in parallel, off the main thread, where the first render would otherwise compile them one by one and freeze
// the page while it did (a quarter to half a second on an M3 laptop, more on a phone). It also waits for the screen to
// be able to come on (player.ready: the frames' manifest and one still). The first frame is then the intro's first
// pose with the screen at Ready, which the page's placeholder (DevicePlaceholder.svelte) has shown meanwhile, so the 3D
// takes over from it unseen: the canvas fades in over it as it fades out (+page.svelte), while the 3D holds that pose.
import {
	CanvasTexture,
	DirectionalLight,
	Group,
	LinearMipmapLinearFilter,
	type Material,
	Mesh,
	NeutralToneMapping,
	PerspectiveCamera,
	Scene,
	SRGBColorSpace,
	type Texture,
	Vector3,
	WebGLRenderer
} from 'three';
import type { ScreenPlayer } from '#lib/screen/types.ts';
import { buildCable } from './cable.ts';
import { CASE, buildDevice } from './device.ts';
import { studioEnvironment } from './environment.ts';
import { framing, type Framing } from './framing.ts';
import { buildHalo } from './halo.ts';
import { buildLaptop, type LinkStatus } from './laptop.ts';
import { LAPTOP_AT, pairLayout, type PairLayout } from './pair.ts';
import { chapterStage, damp, dampStage, sampleStage, stageState } from './poses.ts';
import { buildRings } from './rings.ts';
import { ContactShadow } from './shadow.ts';

export interface StageOptions {
	player: ScreenPlayer;
	/** The scroll position as a chapter number (story.ts), read every frame. */
	getChapter: () => number;
	reducedMotion: boolean;
	/**
	 * Called once, when the intro spin has come to rest (straight away with reduced motion), so what sits on the hero
	 * (the price sticker) lands on a still device. Timed by the stage's own clock, which pauses with the stage.
	 */
	onSettled?: () => void;
	/** Called once, in the frame the canvas first shows a picture: the page's placeholder goes then. */
	onShown?: () => void;
	/**
	 * Called once, if the WebGL context is gone and does not come back however often it is asked for (WAKE_TRIES): the
	 * canvas shows nothing from then on, the stage stops asking, and a restore that comes later is given back. The page
	 * can put something in its place (DeviceStage.svelte's flat device).
	 */
	onLost?: () => void;
	/**
	 * Only the captures that sway the device pass this: the share video (routes/og/ with ?video, for
	 * scripts/og-video.mjs) and the promo video's end card (routes/promo/, for scripts/promo-video.mjs). A sway its
	 * owner writes and the stage adds to the pose every frame, on top of everything else.
	 */
	sway?: Sway;
	/**
	 * Only the captures pass this: the stage runs no loop of its own and renders only when draw() is called, and its
	 * clock moves only when advance() moves it. The placeholder's (routes/placeholder/, for scripts/placeholder.mjs)
	 * never does: draw() then renders the intro's first frame, or with reduced motion the hero pose at rest, and the
	 * screen shows whatever the player's canvas has. The promo video's (routes/promo/, scripts/promo-video.mjs) steps
	 * it a frame at a time.
	 */
	manual?: boolean;
	/**
	 * Where the device sits in the stage and how large, in place of the layout rule (framing.ts): only the promo
	 * video's set passes this (routes/promo/), whose composition is its own. The Bluetooth chapter still fits the device
	 * and the laptop between the layout rule's text column and the stage's right edge (pair.ts).
	 */
	framing?: Framing;
	/**
	 * The page shows the placeholder (DevicePlaceholder.svelte) until the first frame: the camera starts at
	 * INTRO_DISTANCE, where the placeholder was rendered from. Without it the camera is at the layout's distance
	 * throughout (the share image).
	 */
	placeholder?: boolean;
}

/** An offset to the pose: turn, tilt and roll in degrees, as in poses.ts, and a lift in millimetres. */
export interface Sway {
	rx: number;
	ry: number;
	rz: number;
	y: number;
}

export interface StageHandle {
	setReducedMotion(reduced: boolean): void;
	/** Steps and renders a frame now, with no time passing, instead of waiting for the loop: a capture that has just
	 * written the sway photographs exactly that pose. */
	draw(): void;
	/**
	 * Moves the stage on by dt seconds, as the loop would between two frames, without rendering (StageOptions.manual):
	 * the intro, the pose's damping, the idle float, the BOOT key, the cable, the laptop and the rings, and the screen
	 * (player.update). Steps of the same length give the same frames on every run, so a capture that advances by its
	 * frame time and draws each frame films the story frame-exact. A long dt is taken in steps of at most MAX_STEP.
	 */
	advance(dt: number): void;
	destroy(): void;
}

const DEG = Math.PI / 180;
/**
 * Vertical field of view: long-lens product photography, so little perspective distortion. The camera stands as far
 * back as the layout needs for the device to be its size with this lens: about 400 mm in a phone's portrait layout,
 * 221 mm in landscape.
 */
const FOV = 20;
/**
 * Except for the intro's first frame, which is seen from this far on every screen (mm), with the lens set to keep the
 * device the layout's size. So that frame, and the placeholder that is a picture of it (DevicePlaceholder.svelte), is
 * the same picture everywhere but for its size and place: from another distance the device's depth foreshortens
 * differently, and the picture would not match. About a phone's own distance, so a phone barely moves from it. During
 * the spin the camera dollies to the layout's distance, the lens keeping the device's size, and the turn hides the
 * change. With reduced motion it cuts there with the pose, when the reader first leaves the hero; and outside the spin
 * with motion (switched back on after it), it dollies as the device turns away from the hero pose. Only on a page with
 * the placeholder (StageOptions.placeholder), opened at the hero: further down the story the 3D's first frame is not
 * the placeholder's picture, and the hero's camera would only misframe the laptop's chapter.
 */
const INTRO_DISTANCE = 400;
/** The camera looks down at the device this much, so the floor (and the shadow on it) can be seen. */
const ELEVATION = 7 * DEG;
/** The floor, below the device's centre: the device floats this far above it at rest. */
const FLOOR_Y = -(CASE.h / 2 + 6);

/** The intro: a spin into the hero pose, the screen on from the start. Seconds. */
const INTRO = 2.4;
/**
 * Before the spin, the intro's first pose holds this long: the placeholder's pose, while the canvas fades in over the
 * placeholder and the placeholder fades out (0.5 s: DeviceStage.svelte, DevicePlaceholder.svelte, and +page.svelte's
 * removal of the placeholder after 600 ms; change them together), so that the two show the same picture throughout.
 * Nothing moves meanwhile: the idle float's clock waits at the picture's moment, and the pointer's parallax waits
 * too. It also lets the first frames' stalls pass (the first renders the contact shadow's
 * shaders, and dt is clamped at 0.1 s), which would otherwise jerk the spin's fast start. The intro's clock (and so
 * onSettled) waits with it. Not with reduced motion, which has no intro.
 */
const INTRO_HOLD = 0.5;
/**
 * The loop starts this long after the stage is built even if the shaders have not all said they are compiled (a driver
 * that never answers) or the screen's still has not come: the first render then compiles what is left, as it would
 * without compileAsync, and the screen comes on when it can.
 */
const START_WAIT_MS = 3000;
/** When the spin has visibly settled (its turn is 99.9 % done by then): onSettled fires. */
const INTRO_SETTLED = 2.0;
/** Pose damping while the scroll scrubs it, per second. (Reduced motion cuts from pose to pose instead.) */
const FOLLOW = 5.5;
/**
 * The longest step the stage takes, s: the loop's clamp on a stalled frame, and the screen player's own (MAX_DT in
 * screen/player.ts), so the two keep the same time.
 */
const MAX_STEP = 0.1;

/** Where the cable waits, mm out of the port: hovering before the plug goes in, and far out of frame. */
const CABLE_HOVER = 16;
const CABLE_AWAY = 280;
/** BOOT goes down this long before the talk scene's press mark, so the key leads what the screen does. */
const TALK_PRESS_LEAD = 0.05;
/** How fast BOOT's glow comes up and goes, per second: softer than the key's own travel. */
const GLOW_RATE = 10;

/**
 * Off screen this long, and more than a screen's height away, the stage gives its WebGL context back: at a large
 * window's pixel ratio its buffers are hundreds of MB of GPU memory (about 440 MB at 1440 × 900 at 2×, measured in
 * Chrome). A visitor who scrolls straight back up within this time finds it as it was.
 */
const SLEEP_AFTER_MS = 15_000;
/** How far off screen the stage counts as near: within it, it stays awake, and a sleeping one wakes. */
const NEAR_MARGIN = '100% 0px';
/**
 * A wake waits this long for its context, ms, and then asks again: the browser ignores a restore asked for before the
 * loss's event has gone out, and one can fail (the GPU process down, WebGL blocked for the page). A wait runs only while
 * the stage is near and the page can be seen, and starts afresh when they are back. After WAKE_TRIES waits in vain the
 * stage gives up (StageOptions.onLost).
 */
const WAKE_WAIT_MS = 2000;
const WAKE_TRIES = 3;

/** Where the laptop comes in from, relative to its place (pair.ts): lower, to the right, further back and turned a
 * little more. */
const LAPTOP_FROM = { x: 16, y: -12, z: -40, ry: -12 } as const;
/** Tipped towards the camera, so the deck shows. Radians. */
const LAPTOP_TILT = 9 * DEG;

/**
 * Builds the stage in two steps, the browser free between them to handle input and paint: the renderer and the
 * reflections (the longer part), then everything else. On a phone the whole was one task of several hundred ms, as the
 * page, which the placeholder makes look ready, was taking its first taps. Resolves null without WebGL 2.
 */
export async function createStage(host: HTMLElement, opts: StageOptions): Promise<StageHandle | null> {
	// Ask for the context ourselves: without WebGL 2 this returns null quietly (three.js would log errors), and the
	// component falls back to the flat device.
	const canvas = document.createElement('canvas');
	const attributes: WebGLContextAttributes = {
		alpha: true,
		antialias: true,
		stencil: true, // the USB-C port is drawn through a stencil (device.ts)
		depth: true,
		premultipliedAlpha: true,
		powerPreference: 'high-performance'
	};
	let context: WebGL2RenderingContext | null = null;
	try {
		context = canvas.getContext('webgl2', attributes);
	} catch {
		context = null;
	}
	if (!context || context.isContextLost()) return null;
	// three.js can still throw while it sets up: a context lost on the way, a driver it cannot read (a null shader
	// precision format). Give the context back and rethrow; the component then shows the flat device.
	let renderer: WebGLRenderer | undefined;
	let envMap: Texture | undefined;
	try {
		renderer = new WebGLRenderer({ canvas, context, ...attributes });
		renderer.setClearColor(0x000000, 0);
		renderer.toneMapping = NeutralToneMapping;
		renderer.toneMappingExposure = 1;
		renderer.outputColorSpace = SRGBColorSpace;
		envMap = studioEnvironment(renderer);
		await nextTask();
		return startStage(host, canvas, renderer, envMap, opts);
	} catch (err) {
		envMap?.dispose();
		renderer?.dispose();
		context.getExtension('WEBGL_lose_context')?.loseContext();
		canvas.remove();
		throw err;
	}
}

/** Resolves in a later task, so that the browser can handle input and paint first. */
function nextTask(): Promise<void> {
	return new Promise((resolve) => setTimeout(resolve, 0));
}

/**
 * Everything after the renderer and its reflections. Its own function so createStage can undo a start that fails part
 * way.
 */
function startStage(
	host: HTMLElement,
	canvas: HTMLCanvasElement,
	renderer: WebGLRenderer,
	initialEnvMap: Texture,
	opts: StageOptions
): StageHandle {
	const { player, getChapter, sway } = opts;
	let reduced = opts.reducedMotion;

	canvas.setAttribute('aria-hidden', 'true');
	canvas.className = 'stage-canvas';
	host.appendChild(canvas);

	// ---- Scene
	const scene = new Scene();
	let envMap = initialEnvMap;
	scene.environment = envMap;

	const key = new DirectionalLight(0xffffff, 0.8);
	key.position.set(-60, 90, 80);
	scene.add(key);

	const screenTexture = new CanvasTexture(player.canvas);
	screenTexture.colorSpace = SRGBColorSpace;
	screenTexture.minFilter = LinearMipmapLinearFilter;
	screenTexture.anisotropy = Math.min(8, renderer.capabilities.getMaxAnisotropy());

	const device = buildDevice(screenTexture, envMap);
	const cable = buildCable();
	device.port.add(cable.group);
	cable.setOut(CABLE_AWAY);

	const rings = buildRings();
	rings.mesh.position.z = -6;

	const halo = buildHalo();
	device.bootAnchor.add(halo.mesh);

	const laptop = buildLaptop(renderer.capabilities.getMaxAnisotropy());
	/** The Bluetooth chapter's composition for this screen (resize). */
	let pair: PairLayout = { deviceX: 0, fit: 1 };
	/** The layout's camera (resize): its distance, mm, and the device's scale there, px per mm. */
	let layoutDistance = INTRO_DISTANCE;
	let pxPerMm = 1;
	let viewHeight = 1;
	/** The camera's distance now, mm; and whether it is still the hero's (INTRO_DISTANCE, or dollying from it). */
	let cameraDistance = 0;
	let heroCamera = false;

	const shadow = new ContactShadow({
		size: 110,
		height: 24,
		resolution: 512,
		blur: 2.6,
		darkness: 1.2,
		opacity: 0.32
	});
	for (const m of device.casters) shadow.cast(m);
	for (const m of cable.meshes) shadow.cast(m);

	// rig: the framing nudge and scale (the rings come along); lift: the intro's rise and the idle float. The shadow
	// follows the rig by hand (ContactShadow.setScale says why).
	const rig = new Group();
	const lift = new Group();
	device.root.rotation.order = 'YXZ'; // turn about the vertical last, so tilt and roll stay the device's own
	lift.add(device.root);
	rig.add(lift, rings.mesh);
	scene.add(rig, shadow.group, laptop.group);

	const camera = new PerspectiveCamera(FOV, 1, 10, 4000);

	// ---- State, all allocated once
	const target = stageState();
	const cur = stageState();
	const first = getChapter();
	sampleStage(Number.isFinite(first) ? first : 0, cur);
	heroCamera = !!opts.placeholder && Math.round(Number.isFinite(first) ? first : 0) === 0;
	let introT = reduced ? INTRO : 0;
	let hold = reduced ? 0 : INTRO_HOLD;
	let settled = false;
	let poweredOn = false;
	let ready = false;
	let clock = 0;
	let press = 0;
	let glow = 0;
	let seat = 0;
	let px = 0;
	let py = 0;
	let pointerX = 0;
	let pointerY = 0;
	let raf = 0;
	let last = 0;
	let inView = true;
	let pageVisible = !document.hidden;
	let shown = false;
	let destroyed = false;
	/** The shaders have compiled and the screen can come on (or START_WAIT_MS has passed): the loop may run. */
	let startable = false;
	/** The canvas has shown a picture once: onShown has been called (a wake shows it again, without it). */
	let everShown = false;
	/** Within NEAR_MARGIN of the screen. */
	let near = true;
	let sleepTimer = 0;
	/**
	 * The context was given back (sleep), or lost (onContextLost), and has not been restored yet: nothing renders, and
	 * the loop does not run.
	 */
	let asleep = false;
	/** Its restore has been asked for (or, after a loss the stage did not cause, is the browser's to make). */
	let waking = false;
	/** The waits for it that went unanswered, since it was last there. */
	let wakeTries = 0;
	/** The wait under way: only while near and in a page that can be seen. */
	let wakeTimer = 0;
	/** WAKE_TRIES waits went by in vain (StageOptions.onLost): for good, whatever comes after. */
	let gaveUp = false;
	/**
	 * Taken while the context is live, and again after every restore: a lost one answers getExtension with null, and
	 * WebKit hands out a new object after a restore, the old one no longer working. Without it the stage never sleeps.
	 */
	let loseContext = renderer.getContext().getExtension('WEBGL_lose_context');
	/** The devicePixelRatio the canvas was last sized for. */
	let ratio = 0;
	const aim = new Vector3();

	player.ready.then(
		() => (ready = true),
		() => (ready = true) // a failed load still gets a dark screen switched "on"; the player decides what it shows
	);

	// ---- Size and framing
	const resize = (): void => {
		const width = Math.max(1, host.clientWidth);
		const height = Math.max(1, host.clientHeight);
		const coarse = matchMedia('(pointer: coarse)').matches || width < 700;
		ratio = window.devicePixelRatio || 1;
		renderer.setPixelRatio(Math.min(ratio, coarse ? 1.75 : 2));
		renderer.setSize(width, height, false);

		const f = opts.framing ?? framing(width, height);
		const aspect = width / height;
		const tanHalf = Math.tan((FOV * DEG) / 2);
		// Far enough that the device is f.height of the stage tall, and no wider than f.maxWidth of it.
		layoutDistance = Math.max(CASE.h / (2 * f.height * tanHalf), CASE.w / (2 * f.maxWidth * tanHalf * aspect));
		pxPerMm = height / (2 * layoutDistance * tanHalf);
		viewHeight = height;
		camera.aspect = aspect;
		// Shift the image, not the camera, so the device is seen straight on wherever it sits in the frame.
		camera.setViewOffset(width, height, width * (0.5 - f.cx), height * (0.5 - f.cy), width, height);
		placeCamera(heroCamera ? cameraDistance || INTRO_DISTANCE : layoutDistance, true);
		pair = pairLayout(f, width, pxPerMm);
		// setSize cleared the canvas, and the observer runs after this frame's render and before paint: draw again now,
		// or the cleared canvas is what gets shown (a blank frame per resize, a flicker while a window is dragged).
		if (shown) render();
	};
	/**
	 * Stands the camera `distance` mm from the device, looking down at it by ELEVATION, with the lens that keeps the
	 * device the size the layout gives it (pxPerMm).
	 */
	function placeCamera(distance: number, force = false): void {
		if (distance === cameraDistance && !force) return;
		cameraDistance = distance;
		camera.position.set(0, Math.sin(ELEVATION) * distance, Math.cos(ELEVATION) * distance);
		camera.lookAt(0, 0, 0);
		camera.fov = (2 * Math.atan(viewHeight / (2 * distance * pxPerMm))) / DEG;
		camera.near = distance / 8;
		camera.far = distance * 6;
		camera.updateProjectionMatrix();
	}

	resize();
	const ro = new ResizeObserver(resize);
	ro.observe(host);

	// ---- A lost context, restored: three.js rebuilds its own state (its listener was added first, so it has by now),
	// but the reflections are a render target baked once, which it never uploads again. Bake them again.
	const onRestored = (): void => {
		if (destroyed) return;
		loseContext = renderer.getContext().getExtension('WEBGL_lose_context') ?? loseContext;
		// Given up, and the page may have put something else in its place: a restore that comes late is given back
		if (gaveUp) {
			loseContext?.loseContext();
			return;
		}
		asleep = false;
		waking = false;
		wakeTries = 0;
		clearTimeout(wakeTimer);
		wakeTimer = 0;
		envMap = studioEnvironment(renderer);
		scene.environment = envMap;
		device.setEnvironment(envMap);
		// Restored after the stage went far again (its wait stops there, its restore may still come): it sleeps in time
		if (!near && !sleepTimer) sleepTimer = window.setTimeout(sleep, SLEEP_AFTER_MS);
		// A frame now, while the stage may still be off screen: the shaders compile and the textures upload here, not in
		// the first frame the visitor sees. It also shows the canvas again (render), fading in as it did at first. Only
		// once it has shown one: before that, the device has not been posed, and the loop's first frame does it.
		if (everShown) render();
		schedule();
	};
	canvas.addEventListener('webglcontextrestored', onRestored);
	// ---- A loss the stage did not cause (the GPU process restarted, the driver reset, the system took the memory back
	// from a page in the background). three.js has asked to have it back (its listener calls preventDefault), and the
	// browser restores it when it can: until then the stage is asleep, with a wake under way and the wake's net.
	const onContextLost = (): void => {
		if (asleep || destroyed) return; // its own sleep
		asleep = true;
		waking = true;
		shown = false;
		canvas.classList.remove('is-shown');
		schedule();
		wake();
	};
	canvas.addEventListener('webglcontextlost', onContextLost);

	// ---- Pointer parallax, fine pointers only
	const fine = matchMedia('(pointer: fine)');
	const onPointer = (e: PointerEvent): void => {
		if (e.pointerType !== 'mouse' && e.pointerType !== 'pen') return;
		pointerX = (e.clientX / window.innerWidth) * 2 - 1;
		pointerY = (e.clientY / window.innerHeight) * 2 - 1;
	};
	window.addEventListener('pointermove', onPointer, { passive: true });

	// ---- Run only when it can be seen
	// -1px: an edge that only touches the viewport (the story's bottom at y=0 after a jump to #install) is not seen
	const io = new IntersectionObserver(
		(entries) => {
			inView = entries[entries.length - 1].isIntersecting;
			schedule();
		},
		{ rootMargin: '-1px 0px' }
	);
	io.observe(host);
	const onVisibility = (): void => {
		pageVisible = !document.hidden;
		schedule();
		// A browser may freeze a hidden page's timers: the wait stops there, and starts afresh when the page is seen
		if (pageVisible) wake();
		else pauseWake();
	};
	document.addEventListener('visibilitychange', onVisibility);

	// ---- Sleep while far off screen for a while, wake on the way back
	const nearIo = new IntersectionObserver(
		(entries) => {
			near = entries[entries.length - 1].isIntersecting;
			if (near) {
				clearTimeout(sleepTimer);
				sleepTimer = 0;
				wake();
			} else {
				pauseWake();
				if (!asleep && !sleepTimer) sleepTimer = window.setTimeout(sleep, SLEEP_AFTER_MS);
			}
		},
		{ rootMargin: NEAR_MARGIN }
	);
	nearIo.observe(host);

	/** Gives the context back. three.js keeps everything it needs to build its state again on restore. */
	function sleep(): void {
		sleepTimer = 0;
		if (destroyed || near || asleep || !loseContext) return;
		asleep = true;
		// Hidden until the first frame after waking, which fades it back in
		shown = false;
		canvas.classList.remove('is-shown');
		loseContext.loseContext();
	}

	/**
	 * Near and in a page that can be seen: asks for the context back, unless that is under way, and waits for it.
	 * onRestored picks up from there.
	 */
	function wake(): void {
		if (!asleep || destroyed || gaveUp || !near || !pageVisible) return;
		if (!waking) {
			waking = true;
			loseContext?.restoreContext();
		}
		if (!wakeTimer) wakeTimer = window.setTimeout(wakeTimedOut, WAKE_WAIT_MS);
	}

	/** Off screen, or the page hidden: the wait stops, and does not count. A restore asked for may still come. */
	function pauseWake(): void {
		clearTimeout(wakeTimer);
		wakeTimer = 0;
	}

	/** The context has not come back within WAKE_WAIT_MS: ask again, or give up after WAKE_TRIES. */
	function wakeTimedOut(): void {
		wakeTimer = 0;
		waking = false;
		if (destroyed || gaveUp || !asleep) return;
		if (++wakeTries >= WAKE_TRIES) {
			gaveUp = true;
			opts.onLost?.();
			return;
		}
		wake();
	}

	function schedule(): void {
		if (destroyed || opts.manual) return;
		const run = startable && inView && pageVisible && !asleep;
		if (run && !raf) {
			last = performance.now();
			raf = requestAnimationFrame(frame);
		} else if (!run && raf) {
			cancelAnimationFrame(raf);
			raf = 0;
		}
	}

	function frame(now: number): void {
		raf = requestAnimationFrame(frame);
		// Clamped, so a stall (or a resumed tab) does not jump the animation.
		const dt = Math.min(Math.max((now - last) / 1000, 0), MAX_STEP);
		last = now;
		// A window moved to a display with another pixel ratio keeps its CSS size, so the observer never hears of it.
		if ((window.devicePixelRatio || 1) !== ratio) resize();
		step(dt);
		render();
	}

	function step(dt: number): void {
		// The intro's first pose is holding (INTRO_HOLD): the clock waits, so the idle float stays at the picture's
		const holding = hold > 0;
		if (!holding) clock += dt;
		let chapter = getChapter();
		if (!Number.isFinite(chapter)) chapter = 0;

		// The pose: scrubbed by the scroll, or (reduced motion) the nearest chapter's, cut to at the chapter boundary
		// (where neither chapter's text shows) without turning on the way. The cable and the rings cut with it.
		if (reduced) chapterStage(Math.round(chapter), cur);
		else {
			sampleStage(chapter, target);
			dampStage(cur, target, FOLLOW, dt);
		}

		let rx = cur.rx;
		let ry = cur.ry;
		let rz = cur.rz;
		let y = 0;
		/** The camera's way from INTRO_DISTANCE to the layout's, 0..1: the spin's, so the turn hides it (-1: no spin). */
		let dolly = -1;
		// The Bluetooth chapter's composition is fitted to the screen (pair.ts): the device's part of it.
		let s = cur.s * (1 + (pair.fit - 1) * cur.laptop);

		// The intro, on top of the scroll pose: whatever the scroll does meanwhile, the spin settles onto it. It holds its
		// first pose for a moment first.
		if (introT < INTRO) {
			if (hold > 0) hold = Math.max(0, hold - dt);
			else introT = Math.min(INTRO, introT + dt);
			const k = introT / INTRO;
			const spin = 1 - Math.pow(1 - k, 4);
			const settle = 1 - Math.pow(1 - Math.min(1, k / 0.8), 3);
			ry -= 360 * (1 - spin);
			rx += 14 * (1 - settle);
			y -= 9 * (1 - settle);
			s *= 0.84 + 0.16 * settle;
			dolly = spin;
		}
		// The camera: the hero's distance until the spin has taken it to the layout's, then the layout's for good.
		// Outside the spin, until the reader leaves the hero: with reduced motion it cuts there with the pose; with
		// motion (switched back on after the spin) it dollies as the device turns away from the hero pose.
		if (heroCamera) {
			if (dolly < 0) dolly = reduced ? (Math.round(chapter) === 0 ? 0 : 1) : smoothstep(0.2, 0.5, chapter);
			if (dolly >= 1) heroCamera = false;
		}
		placeCamera(heroCamera ? INTRO_DISTANCE + (layoutDistance - INTRO_DISTANCE) * dolly : layoutDistance);
		if (!settled && introT >= INTRO_SETTLED) {
			settled = true;
			opts.onSettled?.();
		}
		if (!poweredOn && ready) {
			poweredOn = true;
			player.powerOn();
		}

		// Parallax and the idle float: small, and none at all with reduced motion.
		const live = !reduced;
		// Not in a capture (manual), which a pointer over its page must not move
		const follow = live && !holding && fine.matches && !opts.manual;
		px = damp(px, follow ? pointerX : 0, 3, dt);
		py = damp(py, follow ? pointerY : 0, 3, dt);
		// Turn a little towards the pointer.
		ry += px * 4;
		rx -= py * 3;
		if (live) {
			y += Math.sin(clock * 0.9) * 0.6;
			rz += Math.sin(clock * 0.55 + 1) * 0.5;
			rx += Math.sin(clock * 0.7) * 0.4;
		}
		if (sway) {
			rx += sway.rx;
			ry += sway.ry;
			rz += sway.rz;
			y += sway.y;
		}

		// The device makes room for the laptop as it comes in.
		const rigX = cur.x + pair.deviceX * cur.laptop;
		const rigY = cur.y;
		rig.position.set(rigX, rigY, 0);
		rig.scale.setScalar(s);
		shadow.group.position.set(rigX, rigY + FLOOR_Y * s, 0);
		shadow.setScale(s);
		lift.position.y = y;
		// Positive rx in the poses means "face looks up", which is a negative turn about x.
		device.root.rotation.set(-rx * DEG, ry * DEG, rz * DEG);
		// The streak in the glass slides with the turn and tilt, and fades as the device faces the viewer.
		device.setStreak(0.35 + (ry + 27) / 70 - (rx - 10) / 90, 0.012 + 0.04 * Math.min(1, Math.abs(ry) / 40));

		// BOOT: pressed while the talk scene is listening (from just before its press mark), released when it moves on.
		const pressAt = (player.marks.talk?.press ?? 0.4) - TALK_PRESS_LEAD;
		const listening = player.scene === 'talk' && (reduced || player.time >= pressAt);
		press = damp(press, listening ? cur.boot : 0, 28, dt);
		device.setBoot(press);
		// ... and lights up while it is held, with a halo round it (still, with reduced motion).
		glow = damp(glow, listening ? cur.boot : 0, GLOW_RATE, dt);
		device.setBootGlow(glow);
		halo.update(clock, glow, reduced);

		// The cable: comes into frame with the usb chapter, waits by the port, and goes in as the screen says so.
		let seatTarget = cur.cable < 0.02 ? 0 : seat;
		if (player.scene === 'usb') {
			const plugged = player.marks.usb?.plugged ?? 1;
			seatTarget = reduced ? 1 : smoothstep(plugged - 0.55, plugged - 0.04, player.time);
		}
		seat = reduced ? seatTarget : damp(seat, seatTarget, 16, dt);
		const away = 1 - cur.cable;
		cable.setOut(CABLE_HOVER * (1 - seat) + CABLE_AWAY * away * away);

		// The laptop: rises in from behind on the right as the Bluetooth chapter arrives (reduced motion: it is there
		// or it is not, cut with the pose), and says Connected when the device's screen does.
		const inK = cur.laptop;
		const from = 1 - inK * inK * (3 - 2 * inK);
		laptop.group.position.set(
			pair.deviceX + pair.fit * (LAPTOP_AT.x + LAPTOP_FROM.x * from),
			pair.fit * (LAPTOP_AT.y + LAPTOP_FROM.y * from),
			LAPTOP_AT.z + LAPTOP_FROM.z * from
		);
		laptop.group.rotation.set(LAPTOP_TILT, (LAPTOP_AT.ry + LAPTOP_FROM.ry * from) * DEG, 0);
		laptop.group.scale.setScalar(pair.fit * LAPTOP_AT.scale);
		laptop.setPresence(smoothstep(0.15, 0.85, inK));
		const connectedAt = player.marks.pair?.connected ?? 1.7;
		const link: LinkStatus = player.scene !== 'pair' ? 'off' : player.time >= connectedAt ? 'connected' : 'ready';
		laptop.setStatus(link);

		rings.update(clock, cur.rings, reduced);
		if (cur.rings > 0.002) {
			// Aimed at the laptop's screen, in the rings' own plane (the rig's, so undo its place and scale).
			laptop.screenCentre.getWorldPosition(aim);
			rings.setAim((aim.x - rigX) / s, (aim.y - rigY) / s, 1);
		}

		if (player.update(chapter, dt)) screenTexture.needsUpdate = true;
	}

	function render(): void {
		// Asleep, waking but not restored yet, or lost: there is no context to draw with, and nothing has been shown (the
		// placeholder stays until there is)
		if (asleep || renderer.getContext().isContextLost()) return;
		shadow.render(renderer, scene);
		renderer.render(scene, camera);
		if (!shown) {
			shown = true;
			canvas.classList.add('is-shown');
			if (!everShown) {
				everShown = true;
				opts.onShown?.();
			}
		}
	}

	// Before the first frame: compile every material in the scene, the ones that come in later in the story included
	// (the laptop's, the rings'), and let the screen's still load. Without KHR_parallel_shader_compile the compile
	// resolves at once, and the first render compiles them, as before.
	let startTimer = 0;
	let waiting = 2;
	const startLoop = (): void => {
		if (startable) return;
		startable = true;
		clearTimeout(startTimer);
		schedule();
	};
	const done = (): void => {
		if (--waiting === 0) startLoop();
	};
	startTimer = window.setTimeout(startLoop, START_WAIT_MS);
	// Called from the chain, so that a throw (a context lost on the way: three.js compiles with no guard for it) is
	// caught there: thrown here, it would leave this half-started stage's observers and timer running
	Promise.resolve()
		.then(() => renderer.compileAsync(scene, camera))
		.then(done, (err: unknown) => {
			console.warn('The 3D stage could not compile ahead', err);
			done();
		});
	player.ready.then(done, done);
	// Lost while createStage waited a task: its event may have gone out before this stage listened, and three.js has
	// asked to have it back. The stage takes it as any loss it did not cause.
	if (renderer.getContext().isContextLost()) onContextLost();

	return {
		setReducedMotion(r: boolean) {
			if (r === reduced) return;
			reduced = r;
			if (r) {
				introT = INTRO;
				hold = 0;
			}
		},
		draw() {
			if (destroyed) return;
			step(0);
			render();
		},
		advance(dt: number) {
			if (destroyed || !(dt > 0)) return;
			for (let left = dt; left > 1e-9; left -= MAX_STEP) step(Math.min(left, MAX_STEP));
		},
		destroy() {
			destroyed = true;
			clearTimeout(startTimer);
			if (raf) cancelAnimationFrame(raf);
			raf = 0;
			ro.disconnect();
			io.disconnect();
			nearIo.disconnect();
			clearTimeout(sleepTimer);
			clearTimeout(wakeTimer);
			window.removeEventListener('pointermove', onPointer);
			document.removeEventListener('visibilitychange', onVisibility);
			canvas.removeEventListener('webglcontextrestored', onRestored);
			canvas.removeEventListener('webglcontextlost', onContextLost);
			const materials = new Set<Material>();
			const textures = new Set<Texture>([screenTexture, envMap]);
			scene.traverse((o) => {
				if (!(o instanceof Mesh)) return;
				o.geometry.dispose();
				for (const m of Array.isArray(o.material) ? o.material : [o.material]) materials.add(m);
			});
			for (const m of materials) m.dispose();
			for (const t of textures) t.dispose();
			laptop.dispose();
			shadow.dispose();
			renderer.dispose();
			// Browsers cap live contexts: give this one back now, not at GC. One that is lost may still be restored (a
			// restore asked for, or the browser's own), so it is given back then too: with three.js's listener gone, that
			// loss is not prevented, and the browser restores it no more.
			const gl = renderer.getContext();
			const giveBack = (): void => {
				if (!gl.isContextLost()) gl.getExtension('WEBGL_lose_context')?.loseContext();
			};
			canvas.addEventListener('webglcontextrestored', giveBack);
			giveBack();
			canvas.remove();
		}
	};
}

function smoothstep(a: number, b: number, x: number): number {
	const t = Math.min(Math.max((x - a) / (b - a), 0), 1);
	return t * t * (3 - 2 * t);
}
