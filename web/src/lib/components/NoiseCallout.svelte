<!--
	ClearVoice: what the device does to a dictation before it is sent, as two panels side by side, the same dictation in
	both: Before ClearVoice and After ClearVoice.

	Before is the dictation as the microphone hears it: quiet, the device's press tone and release tone and BOOT's click
	standing out of it as harsh spikes, and low rumble wobbling it off its middle (the pops of a p and two b's among it).
	After is the clip as sent: the beeps and the click gone (core/tonegate.c keeps them out), the rumble gone
	(core/cleanup.c's 100 Hz high-pass), and the speech brought up by one gain for the whole clip, about +12 dB, with only
	the loudest word's peaks held under the limiter's ceiling. One gain keeps the words' own shape, so the after is the
	before's speech, taller; the two panels share one scale.

	Not there, so not drawn: noise suppression, compression or AGC. The room's quiet floor is in both and rises with the
	gain like everything else: dots in the before, short dashes in the after.

	The dictation is synthetic and drawn here, from a seeded generator, so the server and the browser draw the same one.
	It is a picture, not a measurement: the words, the spikes and the wobble are placed and sized to be seen.

	The panels sit side by side from 760 px, before on the left, and stack on phones, before on top. Each has its name
	and a small level meter over its wave.

	It waits, both panels empty and nothing drawn, until it first comes into view (its top a fifth of the way up the
	screen). Then both panels record the dictation at once, in step, a playhead running across each, and from then on it
	loops while it is on screen and the tab is visible. After's runs smoothly: an emerald wash behind it, each bar
	rising out of it with a glow, emerald, and cooling to ink, a soft emerald halo filling in around the words, and its
	meter following the voice. Before's picture moves on only in uneven jerks, its newest bars flicker, and its meter
	barely stirs for the speech and jumps for the beeps. Once the recording is done, the meters show the whole clip's level; both hold, fade, and record the
	dictation again.

	With reduced motion asked for, both are a still of the whole dictation, the meters at the clip's level. Before the
	scripts run, and without them, the same still is inline SVG rendered at build time; the canvases take its place at
	the same size, so the page never changes height when its scripts start. Already in view when they start (a page
	opened at #noise), the canvases begin on that still and fade it out into the first recording.
-->
<script lang="ts" module>
	/** Columns of data across a panel; the page merges them down to its own bar count */
	const COLS = 600;
	/** The one gain between the two, as a factor (about +12 dB) */
	const GAIN = 4;
	/** The limiter: peaks above the knee bend over to the ceiling, in the panel's half height */
	const KNEE = 0.78;
	const CEILING = 0.92;

	/** mulberry32: the same dictation on the server and in every browser */
	function random(seed: number) {
		return () => {
			seed = (seed + 0x6d2b79f5) | 0;
			let t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
			t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
			return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
		};
	}

	const smooth = (k: number) => k * k * (3 - 2 * k);
	const clamp01 = (k: number) => Math.min(1, Math.max(0, k));
	const limit = (v: number) =>
		v <= KNEE ? v : KNEE + (CEILING - KNEE) * Math.tanh((v - KNEE) / (CEILING - KNEE));

	/** Syllables: where they start and end across the panel, and their loudest, at the clear level */
	const SYLLABLES = [
		[0.075, 0.165, 0.8],
		[0.19, 0.25, 0.66],
		[0.29, 0.405, 0.9],
		[0.455, 0.512, 0.7],
		[0.52, 0.57, 0.58],
		[0.61, 0.735, 1.02],
		[0.77, 0.87, 0.84]
	] as const;
	/** The pops of the p and the two b's: where they hit the microphone */
	const POPS = [0.072, 0.287, 0.767];

	/**
	 * Both states, low and high peak per column, in the panel's half height. The clear one is centred; the quiet one is
	 * the same speech one gain down, with the device's own sounds in it and the rumble moving it all.
	 */
	const B_LO = new Float32Array(COLS);
	const B_HI = new Float32Array(COLS);
	const A_LO = new Float32Array(COLS);
	const A_HI = new Float32Array(COLS);
	/** The columns where the device's own sounds are what the before shows */
	const B_OWN = new Uint8Array(COLS);
	{
		const r = random(0x5eed1234);
		let prev = r();
		for (let c = 0; c < COLS; c++) {
			const x = (c + 0.5) / COLS;

			// The voice: each syllable comes in quickly, wavers and falls away, grainy as speech is
			let v = 0;
			for (let s = 0; s < SYLLABLES.length; s++) {
				const [from, to, peak] = SYLLABLES[s];
				if (x < from || x >= to) continue;
				const u = (x - from) / (to - from);
				const swell = Math.sin(Math.PI * u ** 0.6) ** 0.7;
				const waver = 0.8 + 0.2 * Math.cos(2 * Math.PI * (1.6 + 0.35 * s) * u + s);
				v = peak * swell * waver;
			}
			const now = r();
			const grain = 0.5 + 0.5 * (0.65 * now + 0.35 * prev);
			prev = now;
			const tilt = 0.84 + 0.16 * r();
			// The room's floor, faint in both
			const floor = 0.012 + 0.012 * r();
			const hi = Math.max(floor, v * grain);
			const lo = Math.max(floor, v * grain * tilt);
			A_HI[c] = limit(hi);
			A_LO[c] = -limit(lo);

			// As recorded: one gain down, then the device's own sounds
			let bh = hi / GAIN;
			let bl = lo / GAIN;
			const tone = (from: number, to: number, peak: number) =>
				x >= from && x < to ? peak * Math.sin((Math.PI * (x - from)) / (to - from)) ** 2 * (0.94 + 0.06 * r()) : 0;
			let ownHi = Math.max(tone(0.02, 0.05, 0.44), tone(0.952, 0.985, 0.4));
			let ownLo = ownHi;
			// BOOT's click, sharp and lopsided
			if (x >= 0.935 && x < 0.943) {
				const k = Math.exp((-4 * (x - 0.935)) / 0.008);
				ownHi = Math.max(ownHi, 0.36 * k);
				ownLo = Math.max(ownLo, 0.2 * k);
			}
			if (ownHi > bh) B_OWN[c] = 1;
			bh = Math.max(bh, ownHi);
			bl = Math.max(bl, ownLo);
			// Rumble: a slow wobble under everything, and a pop's push and pull at each plosive
			let off = 0.07 * Math.sin(2 * Math.PI * 2.3 * x + 0.6) + 0.028 * Math.sin(2 * Math.PI * 6.1 * x + 2.2);
			for (const at of POPS) {
				const u = (x - at) / 0.026;
				if (u >= 0 && u < 1) {
					off += 0.16 * (u < 0.4 ? Math.sin((Math.PI * u) / 0.4) : -0.35 * Math.sin((Math.PI * (u - 0.4)) / 0.6));
				}
			}
			B_HI[c] = off + bh;
			B_LO[c] = off - bl;
		}
	}
	/** Each column's level, for the meters: its larger swing either way, the rumble's push included */
	const B_LEVEL = B_HI.map((h, c) => Math.max(h, -B_LO[c]));
	const A_LEVEL = A_HI.map((h, c) => Math.max(h, -A_LO[c]));

	/**
	 * A state merged down to `n` columns, into lo and hi (and a column's flag, if any of its data's is set). Each
	 * column takes the same number of the data's columns, centred on it, so no column is wider than its neighbours.
	 */
	function merge(
		srcLo: Float32Array,
		srcHi: Float32Array,
		n: number,
		lo: Float32Array,
		hi: Float32Array,
		srcFlag?: Uint8Array,
		flag?: Uint8Array
	) {
		const take = Math.ceil(COLS / n);
		for (let j = 0; j < n; j++) {
			const first = Math.min(COLS - take, Math.max(0, Math.round(((j + 0.5) * COLS) / n - take / 2)));
			let l = Infinity;
			let h = -Infinity;
			let f = 0;
			for (let c = first; c < first + take; c++) {
				l = Math.min(l, srcLo[c]);
				h = Math.max(h, srcHi[c]);
				if (srcFlag) f |= srcFlag[c];
			}
			lo[j] = l;
			hi[j] = h;
			if (flag) flag[j] = f;
		}
	}

	// Colours, as rgb() strings made once: older canvases do not read the space-separated kind
	type Rgb = readonly [number, number, number];
	const INK: Rgb = [13, 13, 12]; // --ink
	const MINT: Rgb = [61, 220, 151]; // --device-mint
	const DEEP: Rgb = [10, 125, 79]; // --accent-ink
	/** The quiet speech: --ink-3 at 60 % on the paper, solid */
	const HAZE: Rgb = [161, 161, 156];
	/** The track through each panel's middle, and a meter's unlit segments: --rule */
	const RULE: Rgb = [214, 214, 207];
	const mixRgb = (a: Rgb, b: Rgb, k: number): Rgb => [0, 1, 2].map((i) => a[i] + (b[i] - a[i]) * k) as unknown as Rgb;
	const css = (c: Rgb, alpha = 1) =>
		alpha < 1 ? `rgba(${c.map(Math.round).join(', ')}, ${alpha})` : `rgb(${c.map(Math.round).join(', ')})`;
	const QUIET = css(HAZE);
	/** The device's own sounds in the before: ink, harsh against the haze */
	const OWN = css(INK);
	const CLEAR = css(INK);
	const TRACK = css(RULE);
	const EMERALD = css(MINT);
	const ACCENT = css(DEEP);
	/** After's bars by age: emerald as the playhead lays them down, through the deep emerald, to ink */
	const SHADES = 36;
	const FRESH = Array.from({ length: SHADES }, (_, i) => {
		const k = i / (SHADES - 1);
		return css(k < 0.3 ? mixRgb(MINT, DEEP, smooth(k / 0.3)) : mixRgb(DEEP, INK, smooth((k - 0.3) / 0.7)));
	});

	/** The meters: SEGMENTS ticks, 2 px wide and 4 apart, lit up to a level of METER_TOP */
	const SEGMENTS = 20;
	const METER_TOP = 0.95;
	const METER_W = SEGMENTS * 4 - 2;
	const METER_H = 10;
	/** Before's segments from here on are lit only by the device's own sounds */
	const METER_HOT = 8;
	/** The still's readings: before barely off its rest, after near the top with its peak above */
	const STILL_BEFORE = 0.2;
	const STILL_AFTER = 0.8;
	const STILL_PEAK = 0.9;
	const lit = (level: number) => Math.round((level / METER_TOP) * SEGMENTS);
	const peakAt = (level: number) => Math.min(SEGMENTS - 1, lit(level) - 1);
	/** The still meters' segment colours, for the SVG; the peak caps the lit segments or stands above them */
	const METER_STILL = {
		before: Array.from({ length: SEGMENTS }, (_, i) => (i < lit(STILL_BEFORE) ? (i < METER_HOT ? QUIET : OWN) : TRACK)),
		after: Array.from({ length: SEGMENTS }, (_, i) =>
			i === peakAt(STILL_PEAK) ? ACCENT : i < lit(STILL_AFTER) ? EMERALD : TRACK
		)
	};

	/**
	 * After's halo: the outline of its `n` bars above and below the middle, each the loudest bar near it, smoothed,
	 * so it rounds over the words instead of following every bar.
	 */
	function outline(lo: Float32Array, hi: Float32Array, n: number) {
		const up = new Float32Array(n);
		const down = new Float32Array(n);
		for (let j = 0; j < n; j++) {
			for (let i = Math.max(0, j - 5); i <= Math.min(n - 1, j + 5); i++) {
				const w = Math.cos(((i - j) / 6) * (Math.PI / 2));
				up[j] = Math.max(up[j], hi[i] * w);
				down[j] = Math.max(down[j], -lo[i] * w);
			}
		}
		for (let pass = 0; pass < 3; pass++) {
			for (const e of [up, down]) {
				let before = e[0];
				for (let j = 0; j < n; j++) {
					const here = e[j];
					e[j] = (before + 2 * here + e[Math.min(n - 1, j + 1)]) / 4;
					before = here;
				}
			}
		}
		return { up, down };
	}
	/** The halo's light, strongest at the middle and gone at the edges: offsets down a panel, and alphas */
	const HALO_STOPS = [
		[0, 0],
		[0.25, 0.035],
		[0.5, 0.14],
		[0.75, 0.035],
		[1, 0]
	] as const;

	/**
	 * Both panels as SVG paths, for the page before (or without) its scripts: `n` columns 4 units apart, 1000 units
	 * from a panel's middle to its edge.
	 */
	function still(n: number) {
		const lo = new Float32Array(n);
		const hi = new Float32Array(n);
		const own = new Uint8Array(n);
		const stroke = (x: number, l: number, h: number) => {
			// A real length even in a pause: a zero-length subpath draws nothing in Safari
			const top = Math.round(-h * 1000);
			const bottom = Math.max(top + 1, Math.round(-l * 1000));
			return `M${x} ${top}V${bottom}`;
		};
		let quiet = '';
		let loud = '';
		merge(B_LO, B_HI, n, lo, hi, B_OWN, own);
		for (let j = 0; j < n; j++) {
			if (own[j]) loud += stroke(j * 4 + 2, lo[j], hi[j]);
			else quiet += stroke(j * 4 + 2, lo[j], hi[j]);
		}
		let after = '';
		merge(A_LO, A_HI, n, lo, hi);
		for (let j = 0; j < n; j++) after += stroke(j * 4 + 2, lo[j], hi[j]);
		// The halo, a few pixels out from the bars (about as many units as the panel is tall)
		const { up, down } = outline(lo, hi, n);
		const pad = 30;
		let halo = `M0 ${Math.round(-up[0] * 1000 - pad)}`;
		for (let j = 0; j < n; j++) halo += `L${j * 4 + 2} ${Math.round(-up[j] * 1000 - pad)}`;
		halo += `L${n * 4} ${Math.round(-up[n - 1] * 1000 - pad)}V${Math.round(down[n - 1] * 1000 + pad)}`;
		for (let j = n - 1; j >= 0; j--) halo += `L${j * 4 + 2} ${Math.round(down[j] * 1000 + pad)}`;
		halo += `L0 ${Math.round(down[0] * 1000 + pad)}Z`;
		return { n, quiet, loud, after, halo };
	}
	/** A panel's bar count on a wide panel and a narrow one (under 480 px, as the canvases decide too) */
	const STILLS = [
		{ ...still(150), which: 'wide' },
		{ ...still(96), which: 'narrow' }
	];
</script>

<script lang="ts">
	import { onMount } from 'svelte';
	import { copy } from '#lib/copy.ts';

	let picture: HTMLDivElement;
	let beforeCanvas: HTMLCanvasElement;
	let afterCanvas: HTMLCanvasElement;
	let beforeMeter: HTMLCanvasElement;
	let afterMeter: HTMLCanvasElement;
	/** The canvases are drawing: until then (and without scripts) the SVG shows instead */
	let live = $state(false);

	onMount(() => {
		const bc = beforeCanvas.getContext('2d');
		const ac = afterCanvas.getContext('2d');
		const bmc = beforeMeter.getContext('2d');
		const amc = afterMeter.getContext('2d');
		// No 2D canvas: the SVG stays
		if (!bc || !ac || !bmc || !amc) return;
		live = true;

		const motion = matchMedia('(prefers-reduced-motion: reduce)');
		let reduced = motion.matches;

		// One pass, in seconds: both panels ready, the dictation recorded across them, held whole, faded out
		const LEAD = 0.4;
		const DRAW = 4.8;
		const HOLD = 2.6;
		const OUT = 0.6;
		const PASS = LEAD + DRAW + HOLD + OUT;
		/** In view as the scripts start: the first moment drawn is the whole dictation, as the SVG showed it, fading out */
		const FROM_STILL = LEAD + DRAW + HOLD;
		/** Where the screen must be before the first recording starts: its top a fifth of the way up */
		const SEEN_MARGIN = '0px 0px -20% 0px';
		/** After: a bar rises to its height over GROW once the playhead is on it, and cools from emerald over COOL */
		const GROW = 0.16;
		const COOL = 1.2;
		/** After's playhead: its wash behind it, at most this wide */
		const WASH = 150;
		/** After's newest bars glow for this long */
		const BLOOM = 0.45;
		const BLOOM_CSS = css(MINT, 0.22);

		/**
		 * Before's picture moves on only now and then: these are the moments (seconds into the recording) it catches up
		 * to, mostly a few a second, now and then after a longer hitch. It ends in step with the after.
		 */
		const TICKS: number[] = [];
		{
			const r = random(0x0b5e7d1e);
			let at = 0;
			while (at < DRAW) {
				TICKS.push(at);
				at += r() < 0.16 ? 0.3 + 0.24 * r() : 0.07 + 0.15 * r();
			}
			TICKS.push(DRAW);
		}
		/** Where before's picture has got to at `t` seconds into the recording, and which of its jerks that is */
		let tick = 0;
		function stuttered(t: number) {
			if (t <= 0) {
				tick = 0;
				return t;
			}
			if (t >= DRAW) {
				tick = TICKS.length - 1;
				return DRAW;
			}
			let k = 0;
			while (k + 1 < TICKS.length && TICKS[k + 1] <= t) k++;
			tick = k;
			return TICKS[k];
		}
		/** A number from 0 to 1 for a pair of integers, the same every time: the flicker, without allocating */
		function hash(a: number, b: number) {
			let x = Math.imul(a ^ 0x9e3779b9, 0x85ebca6b) ^ Math.imul(b + 0x632be5ab, 0xc2b2ae35);
			x ^= x >>> 15;
			x = Math.imul(x, 0x2c1b3c6d);
			x ^= x >>> 12;
			return (x >>> 0) / 4294967296;
		}

		type Lane = {
			canvas: HTMLCanvasElement;
			c: CanvasRenderingContext2D;
			/** Of the bars, as a fraction of the pitch */
			thickness: number;
			w: number;
			h: number;
			n: number;
			/** The bars' width in css px */
			bar: number;
			/** Each bar's x in css px, and when the playhead reaches it, in seconds into the recording */
			xs: Float32Array;
			at: Float32Array;
			lo: Float32Array;
			hi: Float32Array;
			own: Uint8Array;
		};
		const lane = (canvas: HTMLCanvasElement, c: CanvasRenderingContext2D, thickness: number): Lane => ({
			canvas,
			c,
			thickness,
			w: 0,
			h: 0,
			n: 0,
			bar: 1,
			xs: new Float32Array(0),
			at: new Float32Array(0),
			lo: new Float32Array(0),
			hi: new Float32Array(0),
			own: new Uint8Array(0)
		});
		// Before thin, after full
		const before = lane(beforeCanvas, bc, 0.25);
		const after = lane(afterCanvas, ac, 0.5);

		// Layout, redone only on a resize
		let dpr = 1;
		/** css px per unit of a panel's half height, the same in both */
		let scale = 1;
		/** After's playhead: its wash, drawn once into its own canvas, and its line's fade at both ends */
		const wash = document.createElement('canvas');
		let washW = 0;
		let headLine: CanvasGradient | string = EMERALD;
		/** After's halo: a soft emerald outline of the whole wave, made once per layout */
		let halo: Path2D | null = null;
		let haloFill: CanvasGradient | string = EMERALD;

		// Animation: nothing runs until it has been seen. Until then it waits at the start, both panels empty, unless it
		// is already in view now (then it starts on the still that was showing).
		const box = picture.getBoundingClientRect();
		let seen = box.top < innerHeight * 0.8 && box.bottom > 0;
		let time = seen ? FROM_STILL : 0;
		let last = 0;
		let raf = 0;
		let onScreen = false;
		/** The meters: after's level and peak, with their ballistics; before's reading, which moves only in jerks */
		let levelA = 0;
		let peakA = 0;
		let peakHeld = 0;
		let levelB = 0;
		let shownTick = -1;

		function size(L: Lane) {
			const box = L.canvas.getBoundingClientRect();
			L.w = box.width;
			L.h = box.height;
			L.canvas.width = Math.round(L.w * dpr);
			L.canvas.height = Math.round(L.h * dpr);
			// Narrow panels get finer bars, so the words still have a shape
			const pitch = L.w < 480 ? 3 : 4;
			const n = Math.max(0, Math.floor(L.w / pitch));
			L.n = n;
			// Each bar a whole number of device pixels wide, starting on a device pixel, so its edges stay sharp
			const barPx = Math.max(1, Math.round(pitch * L.thickness * dpr));
			const offset = (L.w - n * pitch) / 2;
			L.xs = new Float32Array(n);
			L.at = new Float32Array(n);
			for (let j = 0; j < n; j++) {
				const left = Math.round((offset + j * pitch + (pitch - barPx / dpr) / 2) * dpr);
				L.xs[j] = (left + barPx / 2) / dpr;
				L.at[j] = ((j + 0.5) / n) * DRAW;
			}
			L.bar = barPx / dpr;
			L.lo = new Float32Array(n);
			L.hi = new Float32Array(n);
			L.own = new Uint8Array(n);
			// Resizing a canvas resets its state
			L.c.setTransform(dpr, 0, 0, dpr, 0, 0);
			L.c.lineCap = 'round';
			L.c.lineWidth = L.bar;
		}

		function sizeMeter(canvas: HTMLCanvasElement, c: CanvasRenderingContext2D) {
			canvas.width = Math.round(METER_W * dpr);
			canvas.height = Math.round(METER_H * dpr);
			c.setTransform(dpr, 0, 0, dpr, 0, 0);
		}

		function layout() {
			dpr = Math.min(3, devicePixelRatio || 1);
			size(before);
			size(after);
			// A unit is a panel from its middle to its edge, less a pixel
			scale = after.h / 2 - 1;
			merge(B_LO, B_HI, before.n, before.lo, before.hi, B_OWN, before.own);
			merge(A_LO, A_HI, after.n, after.lo, after.hi);
			sizeMeter(beforeMeter, bmc!);
			sizeMeter(afterMeter, amc!);

			// The wash: emerald, strongest at the playhead and gone a little way behind it, soft at the top and bottom
			washW = Math.min(WASH, after.w * 0.28);
			wash.width = Math.max(1, Math.round(washW * dpr));
			wash.height = Math.max(1, Math.round(after.h * dpr));
			const g = wash.getContext('2d');
			if (g) {
				const across = g.createLinearGradient(0, 0, wash.width, 0);
				across.addColorStop(0, css(MINT, 0));
				across.addColorStop(0.55, css(MINT, 0.05));
				across.addColorStop(0.9, css(MINT, 0.16));
				across.addColorStop(1, css(MINT, 0.22));
				g.fillStyle = across;
				g.fillRect(0, 0, wash.width, wash.height);
				g.globalCompositeOperation = 'destination-in';
				const down = g.createLinearGradient(0, 0, 0, wash.height);
				down.addColorStop(0, 'rgba(0, 0, 0, 0)');
				down.addColorStop(0.5, 'rgba(0, 0, 0, 1)');
				down.addColorStop(1, 'rgba(0, 0, 0, 0)');
				g.fillStyle = down;
				g.fillRect(0, 0, wash.width, wash.height);
			}
			const line = ac!.createLinearGradient(0, 0, 0, after.h);
			line.addColorStop(0, css(MINT, 0));
			line.addColorStop(0.5, css(MINT, 0.9));
			line.addColorStop(1, css(MINT, 0));
			headLine = line;

			// The halo: the wave's outline, a few pixels out, lit most at the middle
			const L = after;
			const { up, down } = outline(L.lo, L.hi, L.n);
			const mid = L.h / 2;
			const pad = 3;
			halo = new Path2D();
			if (L.n) {
				halo.moveTo(0, mid - up[0] * scale - pad);
				for (let j = 0; j < L.n; j++) halo.lineTo(L.xs[j], mid - up[j] * scale - pad);
				halo.lineTo(L.w, mid - up[L.n - 1] * scale - pad);
				halo.lineTo(L.w, mid + down[L.n - 1] * scale + pad);
				for (let j = L.n - 1; j >= 0; j--) halo.lineTo(L.xs[j], mid + down[j] * scale + pad);
				halo.lineTo(0, mid + down[0] * scale + pad);
				halo.closePath();
			}
			const glow = ac!.createLinearGradient(0, 0, 0, L.h);
			for (const [at, alpha] of HALO_STOPS) glow.addColorStop(at, css(MINT, alpha));
			haloFill = glow;
		}

		/** One bar on the current path, from peak h down to peak l, its round caps inside them; at nothing, a dot */
		function bar(L: Lane, mid: number, x: number, l: number, h: number) {
			let top = mid - h * scale + L.bar / 2;
			let bottom = mid - l * scale - L.bar / 2;
			if (bottom - top < 0.5) {
				const centre = (top + bottom) / 2;
				top = centre - 0.25;
				bottom = centre + 0.25;
			}
			L.c.moveTo(x, top);
			L.c.lineTo(x, bottom);
		}

		/** The track through a panel's middle: a hairline on whole device pixels */
		function track(L: Lane) {
			const px = Math.max(1, Math.round(dpr));
			L.c.fillStyle = TRACK;
			L.c.fillRect(0, (Math.round((L.h / 2) * dpr) - Math.floor(px / 2)) / dpr, L.w, px / dpr);
		}

		/** A playhead's line, on whole device pixels */
		function head(L: Lane, x: number, width: number) {
			const px = Math.max(1, Math.round(width * dpr));
			L.c.fillRect((Math.round(x * dpr) - Math.floor(px / 2)) / dpr, 0, px / dpr, L.h);
		}

		/** How much of a playhead shows at `t` into the recording: it comes in while ready, leaves once done */
		const headShown = (t: number) => (t < 0 ? smooth(clamp01(1 + t / LEAD)) : 1 - smooth(clamp01((t - DRAW) / 0.45)));

		/**
		 * Before, `t` seconds into the recording: as far as its last jerk got, the speech in haze and the device's own
		 * sounds harsh, its newest bars flickering while it records.
		 */
		function drawBefore(t: number, fade: number, moving: boolean) {
			const L = before;
			const c = L.c;
			const mid = L.h / 2;
			c.clearRect(0, 0, L.w, L.h);
			c.globalAlpha = fade;
			track(L);
			const tb = moving ? stuttered(t) : DRAW;
			const recording = moving && t > 0 && t < DRAW;
			// Flicker, a dozen times a second: the newest bars' heights, from a hash of the moment and the bar
			const flick = Math.floor(time * 12);
			for (let own = 0; own < 2; own++) {
				c.strokeStyle = own ? OWN : QUIET;
				c.beginPath();
				for (let j = 0; j < L.n; j++) {
					if (L.at[j] > tb) break;
					if (L.own[j] !== own) continue;
					const k = recording && tb - L.at[j] < 0.2 ? 0.4 + 0.95 * hash(flick, j) : 1;
					bar(L, mid, L.xs[j], L.lo[j] * k, L.hi[j] * k);
				}
				c.stroke();
			}
			// Its playhead, as jerky as its picture
			const shown = moving ? headShown(t) : 0;
			if (shown > 0) {
				c.globalAlpha = fade * shown * 0.8;
				c.fillStyle = QUIET;
				head(L, Math.max(0, tb / DRAW) * L.w, 1);
			}
			c.globalAlpha = 1;
		}

		/**
		 * After, `t` seconds into the recording: the playhead's wash, then the bars it has reached, each rising and
		 * cooling from emerald to ink with its age, then the playhead's line and, on it, the voice's level now.
		 */
		function drawAfter(t: number, fade: number) {
			const L = after;
			const c = L.c;
			const mid = L.h / 2;
			c.clearRect(0, 0, L.w, L.h);
			c.globalAlpha = fade;
			track(L);
			const shown = headShown(t);
			const x = clamp01(t / DRAW) * L.w;
			if (shown > 0 && washW > 0) {
				c.globalAlpha = fade * shown;
				c.drawImage(wash, x - washW, 0, washW, L.h);
				c.globalAlpha = fade;
			}
			// The halo, as far as the playhead has got
			if (halo && t > 0) {
				c.save();
				c.beginPath();
				c.rect(0, 0, x, L.h);
				c.clip();
				c.fillStyle = haloFill;
				c.fill(halo);
				c.restore();
			}
			// The newest bars' glow, under them
			c.strokeStyle = BLOOM_CSS;
			c.lineWidth = L.bar + 5;
			c.beginPath();
			for (let j = 0; j < L.n; j++) {
				const age = t - L.at[j];
				if (age < 0) break;
				if (age >= BLOOM) continue;
				const g = age >= GROW ? 1 : smooth(age / GROW);
				bar(L, mid, L.xs[j], L.lo[j] * g, L.hi[j] * g);
			}
			c.stroke();
			c.lineWidth = L.bar;
			// The bars were reached in order, so their ages fall along the lane: each run of one shade is one stroke
			let shade = -1;
			for (let j = 0; j < L.n; j++) {
				const age = t - L.at[j];
				if (age < 0) break;
				const s = age >= COOL ? SHADES - 1 : Math.floor((age / COOL) * (SHADES - 1));
				if (s !== shade) {
					if (shade >= 0) c.stroke();
					shade = s;
					c.strokeStyle = FRESH[s];
					c.beginPath();
				}
				const g = age >= GROW ? 1 : smooth(age / GROW);
				bar(L, mid, L.xs[j], L.lo[j] * g, L.hi[j] * g);
			}
			if (shade >= 0) c.stroke();
			if (shown > 0) {
				c.globalAlpha = fade * shown;
				c.fillStyle = headLine;
				head(L, x, 1.5);
				// The voice's level now, on the line: it never quite disappears (a real length: Safari)
				const reach = Math.max(0.25, levelA * scale);
				c.strokeStyle = EMERALD;
				c.lineWidth = 3;
				c.beginPath();
				c.moveTo(x, mid - reach);
				c.lineTo(x, mid + reach);
				c.stroke();
				c.lineWidth = L.bar;
			}
			c.globalAlpha = 1;
		}

		/** A meter: `level` lit, before's top segments harsh, after's peak held in the deep emerald */
		function drawMeter(c: CanvasRenderingContext2D, level: number, peak: number, isAfter: boolean) {
			c.clearRect(0, 0, METER_W, METER_H);
			const on = Math.min(SEGMENTS, lit(level));
			const pk = isAfter && peak > 0 ? peakAt(peak) : -1;
			for (let pass = 0; pass < 3; pass++) {
				// Unlit, lit, then before's harsh top
				let from = 0;
				let to = 0;
				if (pass === 0) {
					from = on;
					to = SEGMENTS;
					c.fillStyle = TRACK;
				} else if (pass === 1) {
					to = isAfter ? on : Math.min(on, METER_HOT);
					c.fillStyle = isAfter ? EMERALD : QUIET;
				} else {
					if (isAfter) break;
					from = METER_HOT;
					to = on;
					c.fillStyle = OWN;
				}
				if (to <= from) continue;
				c.beginPath();
				for (let i = from; i < to; i++) if (i !== pk) c.rect(i * 4, 0, 2, METER_H);
				c.fill();
			}
			// The peak caps the lit segments, or stands above them
			if (pk >= 0) {
				c.fillStyle = ACCENT;
				c.fillRect(pk * 4, 0, 2, METER_H);
			}
		}

		/** The loudest of a few columns around a point across the panel */
		function levelAt(src: Float32Array, k: number) {
			const at = Math.floor(k * COLS);
			let m = 0;
			for (let c = Math.max(0, at - 3); c <= Math.min(COLS - 1, at + 3); c++) m = Math.max(m, src[c]);
			return m;
		}

		/** The meters' readings after `dt` seconds more, at `t` into the recording */
		function meter(t: number, dt: number) {
			// After: quick to rise, slow to fall, its peak held a moment and then let down
			const target = t >= 0 && t < DRAW ? levelAt(A_LEVEL, t / DRAW) : 0;
			const k = 1 - Math.exp(-dt / (target > levelA ? 0.035 : 0.22));
			levelA += (target - levelA) * k;
			if (levelA >= peakA) {
				peakA = levelA;
				peakHeld = 0;
			} else if ((peakHeld += dt) > 0.7) {
				peakA = Math.max(0, peakA - dt * 0.8);
			}
			// Before: the level at its last jerk, read only then, give or take a segment
			const tb = stuttered(t);
			if (tick !== shownTick) {
				shownTick = tick;
				levelB =
					tb > 0 && tb < DRAW ? levelAt(B_LEVEL, tb / DRAW) * (0.85 + 0.3 * hash(tick, 7)) : 0.02 * hash(tick, 3);
			}
		}

		function paint(dt: number) {
			if (!after.w || !after.h) return;
			if (reduced) {
				drawBefore(DRAW, 1, false);
				drawAfter(DRAW + LEAD + COOL, 1);
				drawMeter(bmc!, STILL_BEFORE, 0, false);
				drawMeter(amc!, STILL_AFTER, STILL_PEAK, true);
				return;
			}
			const p = time % PASS;
			const t = p - LEAD;
			const fade = t < DRAW + HOLD ? 1 : 1 - smooth(clamp01((t - DRAW - HOLD) / OUT));
			meter(t, dt);
			drawBefore(t, fade, true);
			drawAfter(t, fade);
			// Once the recording is done, the meters show the whole clip's level, as the still does, until it fades
			const settled = smooth(clamp01((t - DRAW) / 0.6)) * fade;
			drawMeter(bmc!, levelB + (STILL_BEFORE - levelB) * settled, 0, false);
			drawMeter(amc!, levelA + (STILL_AFTER - levelA) * settled, peakA + (STILL_PEAK - peakA) * settled, true);
		}

		function frame(now: number) {
			raf = requestAnimationFrame(frame);
			// A stall is not time to jump over (and a pause off screen never counts: run() restarts the clock)
			const dt = last ? Math.min(0.25, (now - last) / 1000) : 0;
			last = now;
			time += dt;
			paint(dt);
		}

		/** Animate only once it has been seen, while it can be seen, and while motion is welcome */
		function run() {
			const go = seen && onScreen && !reduced && !document.hidden;
			if (go && !raf) {
				last = 0;
				raf = requestAnimationFrame(frame);
			} else if (!go && raf) {
				cancelAnimationFrame(raf);
				raf = 0;
			}
		}

		const ro = new ResizeObserver(() => {
			layout();
			paint(0);
		});
		// The device-pixel box also reports a change of pixel ratio (a window dragged to another screen); not every
		// browser has it
		for (const c of [beforeCanvas, afterCanvas]) {
			try {
				ro.observe(c, { box: 'device-pixel-content-box' });
			} catch {
				ro.observe(c);
			}
		}

		const io = new IntersectionObserver(
			(entries) => {
				onScreen = entries[entries.length - 1].isIntersecting;
				run();
			},
			{ rootMargin: '60px 0px' }
		);
		io.observe(picture);
		// The first sight, once: from its start, so the recording is what the visitor sees first
		const firstSight = new IntersectionObserver(
			(entries) => {
				if (!entries[entries.length - 1].isIntersecting) return;
				firstSight.disconnect();
				if (!seen) {
					seen = true;
					time = 0;
				}
				run();
			},
			{ rootMargin: SEEN_MARGIN }
		);
		if (!seen) firstSight.observe(picture);

		const onVisibility = () => run();
		document.addEventListener('visibilitychange', onVisibility);
		const onMotion = (e: MediaQueryListEvent) => {
			reduced = e.matches;
			run();
			paint(0);
		};
		motion.addEventListener('change', onMotion);

		return () => {
			ro.disconnect();
			io.disconnect();
			firstSight.disconnect();
			document.removeEventListener('visibilitychange', onVisibility);
			motion.removeEventListener('change', onMotion);
			cancelAnimationFrame(raf);
			raf = 0;
			after.w = 0;
		};
	});
</script>

<section id="noise" class="noise" aria-labelledby="noise-title">
	<header class="words">
		<h3 id="noise-title" class="display">
			Crystal clear voice <span class="second">with <em>ClearVoice</em><span class="wink mono">(not trademark)</span></span>
		</h3>
		<p class="body">{copy.text.clearVoice.body}</p>
	</header>

	<!-- A picture of what the words say, so a screen reader skips it -->
	<div class="picture" aria-hidden="true" bind:this={picture}>
		<div class="panel before">
			<div class="head">
				<p class="label"><span class="mono">{copy.text.clearVoice.before}</span> <em>ClearVoice</em></p>
				<div class="meter">
					<canvas bind:this={beforeMeter}></canvas>
					{#if !live}
						<svg viewBox="0 0 {METER_W} {METER_H}">
							{#each METER_STILL.before as fill, i (i)}<rect x={i * 4} width="2" height={METER_H} {fill} />{/each}
						</svg>
					{/if}
				</div>
			</div>
			<div class="wave">
				<canvas bind:this={beforeCanvas}></canvas>
				{#if !live}
					{#each STILLS as s (s.which)}
						<svg class={s.which} viewBox="0 -1000 {s.n * 4} 2000" preserveAspectRatio="none">
							<path class="track" d="M0 0H{s.n * 4}" stroke={TRACK} />
							<path class="thin" d={s.quiet} stroke={QUIET} />
							<path class="thin" d={s.loud} stroke={OWN} />
						</svg>
					{/each}
				{/if}
			</div>
		</div>
		<div class="panel after">
			<div class="head">
				<p class="label"><span class="mono">{copy.text.clearVoice.after}</span> <em>ClearVoice</em></p>
				<div class="meter">
					<canvas bind:this={afterMeter}></canvas>
					{#if !live}
						<svg viewBox="0 0 {METER_W} {METER_H}">
							{#each METER_STILL.after as fill, i (i)}<rect x={i * 4} width="2" height={METER_H} {fill} />{/each}
						</svg>
					{/if}
				</div>
			</div>
			<div class="wave">
				<canvas bind:this={afterCanvas}></canvas>
				{#if !live}
					{#each STILLS as s (s.which)}
						<svg class={s.which} viewBox="0 -1000 {s.n * 4} 2000" preserveAspectRatio="none">
							<defs>
								<linearGradient id="noise-halo-{s.which}" gradientUnits="userSpaceOnUse" x1="0" y1="-1000" x2="0" y2="1000">
									{#each HALO_STOPS as [at, alpha] (at)}<stop offset={at} stop-color={EMERALD} stop-opacity={alpha} />{/each}
								</linearGradient>
							</defs>
							<path class="track" d="M0 0H{s.n * 4}" stroke={TRACK} />
							<path d={s.halo} fill="url(#noise-halo-{s.which})" />
							<path class="full" d={s.after} stroke={CLEAR} />
						</svg>
					{/each}
				{/if}
			</div>
		</div>
	</div>
</section>

<style>
	.noise {
		padding-top: clamp(28px, 5vh, 48px);
		border-top: 1px solid var(--ink);
	}

	/* Phones: the headline over its line. Wider: side by side on the callouts' 7:5 split. */
	.words {
		display: grid;
		gap: 14px;
	}
	h3 {
		font-size: calc(var(--display-scale-small) * clamp(2rem, 4.4vw, 3.5rem));
		line-height: 0.95;
		text-wrap: balance;
		/* The display face's tight leading clips descenders without a little room */
		padding-bottom: 0.04em;
	}
	/* "with ClearVoice" on a line of its own */
	.second {
		display: block;
	}
	/* The name in the display face's accent (the serif's italic), like the story's second lines */
	h3 em {
		font-style: var(--display-accent);
	}
	/* Where a trademark sign would sit, a quiet aside instead: small, grey, upright, the joke left to the reader */
	.wink {
		display: inline-block;
		margin-left: 0.5em;
		vertical-align: top;
		font-size: 0.6875rem;
		line-height: 1;
		color: var(--ink-3);
		/* Down from the line's top to the serif's cap height, more or less */
		transform: translateY(0.35em);
		white-space: nowrap;
	}
	.body {
		max-width: 26rem;
		color: var(--ink-2);
		text-wrap: pretty;
	}

	/* The two panels: stacked on phones, before over after; side by side from 760 px */
	.picture {
		--wave: clamp(132px, 14vw, 210px);
		display: grid;
		gap: 16px;
		margin-top: clamp(40px, 7vh, 72px);
	}
	.panel {
		padding: 16px 20px 22px;
		border: 1px solid var(--rule);
		border-radius: 16px;
		background: var(--paper-raised);
	}
	.head {
		display: flex;
		align-items: center;
		justify-content: space-between;
		gap: 16px;
		margin-bottom: 18px;
	}
	/* Small and quiet: the word in the label face, the name in the headline's italic */
	.label {
		display: flex;
		align-items: baseline;
		gap: 0.45em;
		color: var(--ink-3);
	}
	.label em {
		font-family: var(--display-family);
		font-style: var(--display-accent);
		font-size: 1.125rem;
		letter-spacing: var(--display-tracking-small);
		line-height: 1;
		color: var(--ink-2);
	}
	.after .label .mono {
		color: var(--accent-ink);
	}
	.after .label em {
		color: var(--ink);
	}
	.meter {
		position: relative;
		flex: none;
		width: 78px;
		height: 10px;
	}
	.wave {
		position: relative;
		height: var(--wave);
		/* The SVG picks its bar count by the panel's width, as the canvas does */
		container-type: inline-size;
	}
	canvas,
	.meter svg,
	.wave svg {
		position: absolute;
		inset: 0;
		width: 100%;
		height: 100%;
	}

	/* The SVG, drawn like the canvases */
	.wave svg {
		fill: none;
		stroke-linecap: round;
		overflow: visible;
	}
	.wave path {
		vector-effect: non-scaling-stroke;
	}
	.wave .track {
		stroke-width: 1px;
		stroke-linecap: butt;
	}
	.wave .thin {
		stroke-width: 1px;
	}
	.wave .full {
		stroke-width: 2px;
	}
	.wave .narrow {
		display: none;
	}
	@container (max-width: 479px) {
		.wave .wide {
			display: none;
		}
		.wave .narrow {
			display: block;
		}
		.wave .full {
			stroke-width: 1.5px;
		}
	}

	@media (min-width: 760px) {
		.words {
			grid-template-columns: minmax(0, 7fr) minmax(0, 5fr);
			gap: 48px;
			align-items: end;
		}
		.body {
			/* Sits on the headline's baseline, near enough */
			padding-bottom: 0.3em;
		}
		.picture {
			grid-template-columns: minmax(0, 1fr) minmax(0, 1fr);
			gap: clamp(16px, 2vw, 32px);
		}
	}
</style>
