<!--
	ClearVoice: a picture of what the device does to a dictation before it is sent, as one idea, a before and an after.

	Before is the dictation as the microphone hears it: quiet, the device's press tone and release tone and BOOT's click
	standing out of it as spikes, and low rumble wobbling it off its middle (the pops of a p and two b's among it). After
	is the clip as sent: the beeps and the click gone (core/tonegate.c keeps them out), the rumble gone (core/cleanup.c's
	100 Hz high-pass), and the speech brought up by one gain for the whole clip, about +12 dB, with only the loudest
	word's peaks held under the limiter's ceiling. One gain keeps the words' own shape, so the after is the before's
	speech, taller.

	Not there, so not drawn: noise suppression of any kind. The room's quiet floor is in both, and rises with the gain
	like everything else; it is a faint dotted line in either.

	The dictation is synthetic and drawn here, from a seeded generator, so the server and the browser draw the same one.
	It is a picture, not a measurement: the words, the spikes and the wobble are placed and sized to be seen.

	While it is on screen and the tab is visible, the quiet wave rests, then a sweep runs across it and turns it, bar by
	bar, into the clear one; the bars it has just turned glow emerald and cool to ink. The clear wave holds, fades, and
	the quiet one comes back for the next pass. A pair of names over the lane says which wave it shows.

	With reduced motion asked for, the two are a still, stacked: before over after. CSS picks the layout, from the same
	media query, so the page never changes height when its scripts start. Before they run, the one lane shows the quiet
	wave as inline SVG, rendered at build time: the sweep's first moment. Without scripts a noscript style stacks the
	still, in SVG too.
-->
<script lang="ts" module>
	/** Columns of data across the picture; the page merges them down to its own bar count */
	const COLS = 600;
	/** The one gain between the two, as a factor (about +12 dB) */
	const GAIN = 4;
	/** The limiter: peaks above the knee bend over to the ceiling, in the clear lane's half height */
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

	/** Syllables: where they start and end across the picture, and their loudest, at the clear level */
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
	 * Both states, low and high peak per column, in the clear lane's half height. The clear one is centred; the quiet
	 * one is the same speech one gain down, with the device's own sounds in it and the rumble moving it all.
	 */
	const B_LO = new Float32Array(COLS);
	const B_HI = new Float32Array(COLS);
	const A_LO = new Float32Array(COLS);
	const A_HI = new Float32Array(COLS);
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
			const floor = 0.006 + 0.004 * r();
			const hi = Math.max(floor, v * grain);
			const lo = Math.max(floor, v * grain * tilt);
			A_HI[c] = limit(hi);
			A_LO[c] = -limit(lo);

			// As recorded: one gain down, then the device's own sounds
			let bh = hi / GAIN;
			let bl = lo / GAIN;
			const tone = (from: number, to: number, peak: number) =>
				x >= from && x < to ? peak * Math.sin((Math.PI * (x - from)) / (to - from)) ** 2 * (0.94 + 0.06 * r()) : 0;
			const beep = Math.max(tone(0.02, 0.05, 0.44), tone(0.952, 0.985, 0.4));
			bh = Math.max(bh, beep);
			bl = Math.max(bl, beep);
			// BOOT's click, sharp and lopsided
			if (x >= 0.935 && x < 0.943) {
				const k = Math.exp((-4 * (x - 0.935)) / 0.008);
				bh = Math.max(bh, 0.36 * k);
				bl = Math.max(bl, 0.2 * k);
			}
			// Rumble: a slow wobble under everything, and a pop's push and pull at each plosive
			let off = 0.06 * Math.sin(2 * Math.PI * 2.3 * x + 0.6) + 0.025 * Math.sin(2 * Math.PI * 6.1 * x + 2.2);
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
	/** The quiet lane, at the same scale, is only as tall as it needs, when the two are stacked */
	const RATIO = Math.max(...B_HI.map(Math.abs), ...B_LO.map(Math.abs)) * 1.12;

	/**
	 * A state merged down to `n` columns, into lo and hi. Each column takes the same number of the data's columns,
	 * centred on it, so no column is wider than its neighbours.
	 */
	function merge(srcLo: Float32Array, srcHi: Float32Array, n: number, lo: Float32Array, hi: Float32Array) {
		const take = Math.ceil(COLS / n);
		for (let j = 0; j < n; j++) {
			const first = Math.min(COLS - take, Math.max(0, Math.round(((j + 0.5) * COLS) / n - take / 2)));
			let l = Infinity;
			let h = -Infinity;
			for (let c = first; c < first + take; c++) {
				l = Math.min(l, srcLo[c]);
				h = Math.max(h, srcHi[c]);
			}
			lo[j] = l;
			hi[j] = h;
		}
	}

	// Colours, as rgb() strings made once: older canvases do not read the space-separated kind
	type Rgb = readonly [number, number, number];
	const INK: Rgb = [13, 13, 12]; // --ink
	const MINT: Rgb = [61, 220, 151]; // --device-mint
	/** The quiet wave: --ink-3 at 60 % on the paper, solid */
	const HAZE: Rgb = [161, 161, 156];
	const mixRgb = (a: Rgb, b: Rgb, k: number): Rgb => [0, 1, 2].map((i) => a[i] + (b[i] - a[i]) * k) as unknown as Rgb;
	const css = (c: Rgb) => `rgb(${c.map(Math.round).join(', ')})`;
	const QUIET = css(HAZE);
	const CLEAR = css(INK);

	/**
	 * The sweep, in widths of the picture: a bar turns over EDGE once the front reaches it, glows emerald as it turns,
	 * and cools to ink over TRAIL. Its colour depends only on how far the front is past it, so the colours are made
	 * once, SHADES of them from the front back to where the glow is gone.
	 */
	const EDGE = 0.1;
	const TRAIL = 0.22;
	const REACH = EDGE / 2 + TRAIL;
	const SHADES = 40;
	const turned = (d: number) => smooth(clamp01(d / EDGE));
	const SHADE = Array.from({ length: SHADES }, (_, i) => {
		const d = (i / (SHADES - 1)) * REACH;
		const glow = smooth(clamp01(d / (EDGE / 2))) * (1 - smooth(clamp01((d - EDGE / 2) / TRAIL)));
		return css(mixRgb(mixRgb(HAZE, INK, turned(d)), MINT, glow * 0.95));
	});

	/**
	 * Both states as SVG paths, for the page before (or without) its scripts: `n` columns 4 units apart. The clear lane's
	 * box is 1000 units from its middle to its edge, the quiet one's as many units as the scale gives it.
	 */
	function still(n: number) {
		const lo = new Float32Array(n);
		const hi = new Float32Array(n);
		const stroke = (x: number, l: number, h: number) => {
			// A real length even in a pause: a zero-length subpath draws nothing in Safari
			const top = Math.round(-h * 1000);
			const bottom = Math.max(top + 1, Math.round(-l * 1000));
			return `M${x} ${top}V${bottom}`;
		};
		let before = '';
		merge(B_LO, B_HI, n, lo, hi);
		for (let j = 0; j < n; j++) before += stroke(j * 4 + 2, lo[j], hi[j]);
		let after = '';
		merge(A_LO, A_HI, n, lo, hi);
		for (let j = 0; j < n; j++) after += stroke(j * 4 + 2, lo[j], hi[j]);
		return { n, before, after, top: Math.round(RATIO * 1000) };
	}
	const STILLS = [
		{ ...still(300), which: 'wide' },
		{ ...still(110), which: 'narrow' }
	];
</script>

<script lang="ts">
	import { onMount } from 'svelte';

	let beforeCanvas: HTMLCanvasElement;
	let afterCanvas: HTMLCanvasElement;
	/** The canvases are drawing: until then (and without scripts) the SVG shows instead */
	let live = $state(false);
	/** In the one lane: the clear wave is the one showing */
	let clear = $state(false);

	onMount(() => {
		const bc = beforeCanvas.getContext('2d');
		const ac = afterCanvas.getContext('2d');
		// No 2D canvas: the SVG stays, showing the clear wave
		if (!bc || !ac) {
			clear = true;
			return;
		}
		live = true;

		// The layout follows the same query in CSS: one lane, or the two stacked
		const motion = matchMedia('(prefers-reduced-motion: reduce)');
		let reduced = motion.matches;

		// One pass, in seconds: the quiet wave rests, the sweep turns it into the clear one, which holds, then fades, and
		// the quiet one fades back in
		const REST = 1.5;
		const SWEEP = 2.2;
		const HOLD = 2.8;
		const OUT = 0.6;
		const IN = 0.6;
		const PASS = REST + SWEEP + HOLD + OUT + IN;

		// Layout, redone only on a resize
		let w = 0;
		let hA = 0;
		let hB = 0;
		let dpr = 1;
		let n = 0;
		let barWidth = 2;
		/** css px per unit of the clear lane's half height, the same in both lanes */
		let scale = 1;
		/** Each bar's x in css px, and across the picture from 0 to 1 */
		let xs = new Float32Array(0);
		let across = new Float32Array(0);
		let bLo = new Float32Array(0);
		let bHi = new Float32Array(0);
		let aLo = new Float32Array(0);
		let aHi = new Float32Array(0);

		// Animation
		let time = 0;
		let last = 0;
		let raf = 0;
		let onScreen = false;

		function layout() {
			const ab = afterCanvas.getBoundingClientRect();
			const bb = beforeCanvas.getBoundingClientRect();
			w = ab.width;
			hA = ab.height;
			hB = bb.height;
			dpr = Math.min(3, devicePixelRatio || 1);
			afterCanvas.width = Math.round(w * dpr);
			afterCanvas.height = Math.round(hA * dpr);
			beforeCanvas.width = Math.round(bb.width * dpr);
			beforeCanvas.height = Math.round(hB * dpr);

			// Phones get finer bars, so the words still have a shape
			const pitch = w < 560 ? 3 : 4;
			n = Math.max(0, Math.floor(w / pitch));
			xs = new Float32Array(n);
			across = new Float32Array(n);
			// Each bar a whole number of device pixels wide, starting on a device pixel, so its edges stay sharp
			const barPx = Math.max(1, Math.round((pitch / 2) * dpr));
			const offset = (w - n * pitch) / 2;
			for (let j = 0; j < n; j++) {
				const left = Math.round((offset + j * pitch + pitch / 4) * dpr);
				xs[j] = (left + barPx / 2) / dpr;
				across[j] = (j + 0.5) / n;
			}
			barWidth = barPx / dpr;
			// A unit is the clear lane from its middle to its edge, less a pixel
			scale = hA / 2 - 1;

			bLo = new Float32Array(n);
			bHi = new Float32Array(n);
			aLo = new Float32Array(n);
			aHi = new Float32Array(n);
			merge(B_LO, B_HI, n, bLo, bHi);
			merge(A_LO, A_HI, n, aLo, aHi);

			// Resizing a canvas resets its state
			for (const c of [bc!, ac!]) {
				c.setTransform(dpr, 0, 0, dpr, 0, 0);
				c.lineCap = 'round';
				c.lineWidth = barWidth;
			}
		}

		/** One bar on the current path, from peak h down to peak l, its round caps inside them; at nothing, a dot */
		function bar(c: CanvasRenderingContext2D, mid: number, x: number, l: number, h: number) {
			let top = mid - h * scale + barWidth / 2;
			let bottom = mid - l * scale - barWidth / 2;
			if (bottom - top < 0.5) {
				const centre = (top + bottom) / 2;
				top = centre - 0.25;
				bottom = centre + 0.25;
			}
			c.moveTo(x, top);
			c.lineTo(x, bottom);
		}

		/** A whole wave in one colour */
		function wave(c: CanvasRenderingContext2D, mid: number, lo: Float32Array, hi: Float32Array, colour: string, alpha = 1) {
			c.globalAlpha = alpha;
			c.strokeStyle = colour;
			c.beginPath();
			for (let j = 0; j < n; j++) bar(c, mid, xs[j], lo[j], hi[j]);
			c.stroke();
			c.globalAlpha = 1;
		}

		/**
		 * The sweep with its front at `front` (0 at the left edge, 1 at the right): behind it the bars have turned, or are
		 * turning, into the clear wave. The front moves left to right, so the shades run in order along the bars, and
		 * each run of one shade is one stroke.
		 */
		function sweep(front: number) {
			const c = ac!;
			const mid = hA / 2;
			let shade = -2;
			for (let j = 0; j < n; j++) {
				const d = front - across[j];
				const s = d <= 0 ? -1 : Math.min(SHADES - 1, Math.round((d / REACH) * (SHADES - 1)));
				if (s !== shade) {
					if (shade !== -2) c.stroke();
					shade = s;
					c.strokeStyle = s < 0 ? QUIET : SHADE[s];
					c.beginPath();
				}
				const k = d <= 0 ? 0 : turned(d);
				bar(c, mid, xs[j], bLo[j] + (aLo[j] - bLo[j]) * k, bHi[j] + (aHi[j] - bHi[j]) * k);
			}
			if (shade !== -2) c.stroke();
		}

		function paint() {
			if (!w || !hA) return;
			ac!.clearRect(0, 0, w, hA);
			if (reduced) {
				bc!.clearRect(0, 0, w, hB);
				wave(bc!, hB / 2, bLo, bHi, QUIET);
				wave(ac!, hA / 2, aLo, aHi, CLEAR);
				return;
			}
			const mid = hA / 2;
			let p = time % PASS;
			if (p < REST) {
				clear = false;
				wave(ac!, mid, bLo, bHi, QUIET);
				return;
			}
			p -= REST;
			if (p < SWEEP) {
				const k = p / SWEEP;
				// The front runs from the left edge until the last bar has turned and cooled
				const front = smooth(k) * (1 + REACH);
				clear = front > 0.5;
				sweep(front);
				return;
			}
			p -= SWEEP;
			if (p < HOLD + OUT) {
				clear = true;
				wave(ac!, mid, aLo, aHi, CLEAR, p < HOLD ? 1 : 1 - smooth((p - HOLD) / OUT));
				return;
			}
			p -= HOLD + OUT;
			clear = false;
			wave(ac!, mid, bLo, bHi, QUIET, smooth(p / IN));
		}

		function frame(t: number) {
			raf = requestAnimationFrame(frame);
			// A stall is not time to jump over (and a pause off screen never counts: run() restarts the clock)
			if (last) time += Math.min(0.25, (t - last) / 1000);
			last = t;
			paint();
		}

		/** Animate only while it can be seen and motion is welcome */
		function run() {
			const go = onScreen && !reduced && !document.hidden;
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
			paint();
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
		io.observe(afterCanvas);

		const onVisibility = () => run();
		document.addEventListener('visibilitychange', onVisibility);
		// The layout changes with it (one lane or two), which the resize observer picks up and redraws
		const onMotion = (e: MediaQueryListEvent) => {
			reduced = e.matches;
			run();
			paint();
		};
		motion.addEventListener('change', onMotion);

		return () => {
			ro.disconnect();
			io.disconnect();
			document.removeEventListener('visibilitychange', onVisibility);
			motion.removeEventListener('change', onMotion);
			cancelAnimationFrame(raf);
			raf = 0;
			w = 0;
		};
	});
</script>

<svelte:head>
	<!-- Without scripts there is no sweep: before over after, still, as with reduced motion -->
	<noscript><style>
	#noise .before { display: block; }
	#noise .was, #noise .after .quiet { display: none; }
	#noise .is { color: var(--accent-ink); opacity: 1; }
	#noise .after .clear { display: inline; }
	</style></noscript>
</svelte:head>

<section id="noise" class="noise" aria-labelledby="noise-title">
	<header class="words">
		<h3 id="noise-title" class="display">
			Crystal clear voice <span class="second">with <em>ClearVoice</em><span class="wink mono">(not trademark)</span></span>
		</h3>
		<p class="body">
			Every dictation is cleaned up on the device before it's sent, so your speech service hears you loud and clear.
		</p>
	</header>

	<!-- A picture of what the words say, so a screen reader skips it -->
	<div class="picture" aria-hidden="true" style:--ratio={RATIO}>
		<div class="lane before">
			<p class="label mono"><span class="on">Before</span></p>
			<div class="wave">
				<canvas bind:this={beforeCanvas}></canvas>
				{#if !live}
					{#each STILLS as s (s.which)}
						<svg class={s.which} viewBox="0 {-s.top} {s.n * 4} {2 * s.top}" preserveAspectRatio="none">
							<path d={s.before} stroke={QUIET} />
						</svg>
					{/each}
				{/if}
			</div>
		</div>
		<div class="lane after">
			<p class="label mono">
				<span class="was" class:on={!clear}>Before</span>
				<span class="is" class:on={clear}>After</span>
			</p>
			<div class="wave">
				<canvas bind:this={afterCanvas}></canvas>
				{#if !live}
					<!-- Before the scripts run, the first moment of the sweep: the quiet wave in the one lane -->
					{#each STILLS as s (s.which)}
						<svg class={s.which} class:cleared={clear} viewBox="0 -1000 {s.n * 4} 2000" preserveAspectRatio="none">
							<path class="quiet" d={s.before} stroke={QUIET} />
							<path class="clear" d={s.after} stroke={CLEAR} />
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

	.picture {
		/* The clear lane's height; the quiet one's is the same scale, so only as tall as it needs */
		--lane: clamp(150px, 16vw, 230px);
		display: grid;
		gap: clamp(24px, 4vh, 36px);
		margin-top: clamp(40px, 7vh, 72px);
	}
	.label {
		display: flex;
		gap: 14px;
		margin-bottom: 12px;
		color: var(--ink);
	}
	.wave {
		position: relative;
		height: var(--lane);
	}
	.before .wave {
		height: calc(var(--lane) * var(--ratio));
	}
	canvas,
	.wave svg {
		position: absolute;
		inset: 0;
		width: 100%;
		height: 100%;
	}

	/*
	 * One lane, the sweep running in it, and a pair of names that says which wave it shows. This is also what the page
	 * shows before its scripts run: the sweep's first moment.
	 */
	.before {
		display: none;
	}
	.label span {
		color: var(--ink-3);
		opacity: 0.55;
		transition:
			color 0.5s var(--ease-out),
			opacity 0.5s var(--ease-out);
	}
	.label .on {
		color: var(--ink);
		opacity: 1;
	}
	.label .is.on {
		color: var(--accent-ink);
	}
	.after .clear,
	.cleared .quiet {
		display: none;
	}
	.cleared .clear {
		display: inline;
	}

	/* With reduced motion asked for (and without scripts, in the noscript block above): before over after, still */
	@media (prefers-reduced-motion: reduce) {
		.before {
			display: block;
		}
		.was,
		.after .quiet {
			display: none;
		}
		.label .is {
			color: var(--accent-ink);
			opacity: 1;
			transition: none;
		}
		.after .clear {
			display: inline;
		}
	}

	/* The SVG, drawn like the canvases */
	.wave svg {
		fill: none;
		stroke-linecap: round;
		overflow: visible;
	}
	.wave path {
		stroke-width: 2px;
		vector-effect: non-scaling-stroke;
	}
	.wave .narrow {
		display: none;
	}
	@media (max-width: 759px) {
		.wave .wide {
			display: none;
		}
		.wave .narrow {
			display: block;
		}
		.wave path {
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
	}
</style>
