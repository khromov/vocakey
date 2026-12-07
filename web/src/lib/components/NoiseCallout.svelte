<!--
	What the device does to a dictation before it is uploaded, drawn from the firmware's own code. Two lanes of peaks at
	the same scale: the recording as the microphone heard it, and the clip that is sent. The second steps through the
	four stages the device runs, in the device's order, and a rail between the lanes names each one as it goes:

	  Beeps out    core/tonegate.c: the clip starts once the press tone has died away and keeps nothing from the
	               release tone; BOOT's click comes off the end (the last 60 ms before the release)
	  Rumble out   core/cleanup.c: a 100 Hz high-pass, as the samples are recorded (here, the pops of a "p" and two b's)
	  Levelled     one gain for the whole clip, bringing the speech to -24 dBFS: the shape stays, it is not a compressor
	  Peaks held   a look-ahead limiter at -1 dBFS, where the gain would push a peak past it

	Not there, so not drawn: noise suppression of any kind. The room's hiss rises with the gain like everything else; it is
	far below a bar's width here, as it is in any waveform drawn to scale.

	The dictation is synthetic (web/scripts/voice-clip.c), never a recording of anyone, and the stages are not drawn by
	hand: the generator runs it through tonegate.c and cleanup.c and keeps each stage's peaks (voiceClip.ts). The one
	state worked out here is the levelled clip before the limiter, which the device never holds (it applies the gain and
	the limiter in one pass): the high-passed peaks times cleanup.c's own gain. Emerald marks what each stage changes, as
	it changes it.

	The canvases animate only while on screen and the tab is visible. With reduced motion asked for they are a still, the
	clip as sent; without scripts the same still is inline SVG, rendered at build time from the same data.
-->
<script lang="ts" module>
	import {
		COLUMNS,
		LENGTH,
		CLIP,
		OWN,
		REPORT,
		TARGET_DBFS,
		CEILING_DBFS,
		HIGHPASS_HZ,
		RECORDED,
		HIGH_PASSED,
		SENT
	} from '#lib/components/voiceClip.ts';

	/** One stage's peaks, interleaved low and high per column, in full-scale units (voiceClip.ts says how they are packed) */
	function unpack(b64: string): Float32Array {
		const bytes = atob(b64);
		const out = new Float32Array(bytes.length);
		for (let i = 0; i < bytes.length; i++) {
			const b = (bytes.charCodeAt(i) << 24) >> 24;
			out[i] = Math.sign(b) * (b / 127) ** 2;
		}
		return out;
	}
	const PEAKS = [unpack(RECORDED), unpack(HIGH_PASSED), unpack(SENT)];
	const GAIN = 10 ** (REPORT.gainDb / 20);
	const CEILING = 10 ** (CEILING_DBFS / 20);
	const largest = (a: Float32Array, k = 1) => a.reduce((m, v) => Math.max(m, Math.abs(v) * k), 0);
	/** Full scale units from the sent lane's middle to its edge: room for the levelled peaks before the limiter */
	const VIEW = largest(PEAKS[1], GAIN) * 1.05;
	/** The recorded lane, at the same scale, is only as tall as the recording needs */
	const RATIO = (largest(PEAKS[0]) * 1.08) / VIEW;

	/** A minus sign, not a hyphen */
	const signed = (v: number, digits = 0) => (v < 0 ? '−' : '+') + Math.abs(v).toFixed(digits);
	const STEPS = [
		{ name: 'Beeps out', detail: 'own tones and click' },
		{ name: 'Rumble out', detail: `${HIGHPASS_HZ} Hz high-pass` },
		{ name: 'Levelled', detail: `${signed(REPORT.gainDb, 1)} dB to ${signed(TARGET_DBFS)} dBFS` },
		{ name: 'Peaks held', detail: `limiter at ${signed(CEILING_DBFS)} dBFS` }
	];

	/** Where the clip and the device's own sounds fall among `n` columns across the picture */
	function spans(n: number) {
		const own = new Uint8Array(n);
		const kept = new Uint8Array(n);
		for (let j = 0; j < n; j++) {
			const from = (j / n) * LENGTH;
			const to = ((j + 1) / n) * LENGTH;
			const mid = (from + to) / 2;
			kept[j] = mid >= CLIP[0] && mid < CLIP[1] ? 1 : 0;
			own[j] = OWN.some(([a, b]) => from < b && to > a) ? 1 : 0;
		}
		return { own, kept };
	}

	/**
	 * A stage's peaks merged down to `n` columns, into lo and hi. Each column takes the same number of the data's
	 * columns, centred on it, so no column is wider than its neighbours.
	 */
	function merge(peaks: Float32Array, n: number, lo: Float32Array, hi: Float32Array, scale = 1) {
		const take = Math.ceil(COLUMNS / n);
		for (let j = 0; j < n; j++) {
			const first = Math.min(COLUMNS - take, Math.max(0, Math.round(((j + 0.5) * COLUMNS) / n - take / 2)));
			let l = 0;
			let h = 0;
			for (let c = first; c < first + take; c++) {
				l = Math.min(l, peaks[2 * c]);
				h = Math.max(h, peaks[2 * c + 1]);
			}
			lo[j] = l * scale;
			hi[j] = h * scale;
		}
	}

	// Colours, as rgb() strings made once: older canvases do not read the space-separated kind
	type Rgb = readonly [number, number, number];
	const INK: Rgb = [13, 13, 12]; // --ink
	const MINT: Rgb = [61, 220, 151]; // --device-mint
	/** The recording: --ink-3 at 60 % on the paper, solid */
	const HAZE: Rgb = [161, 161, 156];
	const rgb = (a: Rgb, b: Rgb, k: number) =>
		`rgb(${a.map((v, i) => Math.round(v + (b[i] - v) * k)).join(', ')})`;
	const RECORDING = rgb(HAZE, HAZE, 0);
	const CLEAN = rgb(INK, INK, 0);
	const EMERALD = rgb(MINT, MINT, 0);
	/** Ink warming to emerald and back, while the gain is applied */
	const TINTS = 24;
	const TINT = Array.from({ length: TINTS }, (_, k) => rgb(INK, MINT, k / (TINTS - 1)));

	/**
	 * The still for pages without scripts: the recording and the clip as sent, `n` columns 4 units apart. The sent
	 * lane's box is 1000 units from its middle to its edge, the recording's as many units as the scale gives it.
	 */
	function still(n: number) {
		const lo = new Float32Array(n);
		const hi = new Float32Array(n);
		const { own, kept } = spans(n);
		const stroke = (x: number, l: number, h: number, unit: number) => {
			// A real length even in a pause: a zero-length subpath draws nothing in Safari
			const top = Math.round(-h * unit);
			const bottom = Math.max(top + 1, Math.round(-l * unit));
			return `M${x} ${top}V${bottom}`;
		};
		const unit = 1000 / VIEW;
		let recorded = '';
		let mine = '';
		merge(PEAKS[0], n, lo, hi);
		for (let j = 0; j < n; j++) {
			if (own[j]) mine += stroke(j * 4 + 2, lo[j], hi[j], unit);
			else recorded += stroke(j * 4 + 2, lo[j], hi[j], unit);
		}
		let sent = '';
		merge(PEAKS[2], n, lo, hi);
		for (let j = 0; j < n; j++) if (kept[j]) sent += stroke(j * 4 + 2, lo[j], hi[j], unit);
		return { n, recorded, mine, sent, top: Math.round(RATIO * 1000) };
	}
	const STILLS = [
		{ ...still(300), which: 'wide' },
		{ ...still(110), which: 'narrow' }
	];
</script>

<script lang="ts">
	import { onMount } from 'svelte';

	let recCanvas: HTMLCanvasElement;
	let sentCanvas: HTMLCanvasElement;
	/** The canvases are drawing: until then (and without scripts) the still SVG shows instead */
	let live = $state(false);
	/** The rail: stages before `now` are done, `now` is under way; past the last, all are done */
	let now = $state(STEPS.length);

	onMount(() => {
		const rc = recCanvas.getContext('2d');
		const sc = sentCanvas.getContext('2d');
		// No 2D canvas: the still stays
		if (!rc || !sc) return;
		live = true;

		const motion = matchMedia('(prefers-reduced-motion: reduce)');
		let reduced = motion.matches;

		// One pass, in seconds: the recording rests, each stage marks what it changes, changes it and settles, the clip
		// as sent rests, then fades back to the recording for the next pass
		const REST = 1.3;
		const MARK = 0.5;
		const MORPH = 0.65;
		const SETTLE = 0.55;
		const STAGE = MARK + MORPH + SETTLE;
		const DONE = 3;
		const FADE = 0.45;
		const PASS = REST + STEPS.length * STAGE + DONE + 2 * FADE;

		// Layout, redone only on a resize
		let w = 0;
		let hRec = 0;
		let hSent = 0;
		let dpr = 1;
		let n = 0;
		let barWidth = 2;
		/** css px per full-scale unit, the same in both lanes */
		let scale = 1;
		let xs = new Float32Array(0);
		let own = new Uint8Array(0);
		let kept = new Uint8Array(0);
		/** Five states of the sent lane, low and high peaks per column: recorded, kept, high-passed, levelled, sent */
		let lo: Float32Array[] = [];
		let hi: Float32Array[] = [];

		// Animation
		let time = 0;
		let last = 0;
		let raf = 0;
		let onScreen = false;

		function layout() {
			const rb = recCanvas.getBoundingClientRect();
			const sb = sentCanvas.getBoundingClientRect();
			w = sb.width;
			hRec = rb.height;
			hSent = sb.height;
			dpr = Math.min(3, devicePixelRatio || 1);
			for (const [c, h] of [
				[recCanvas, hRec],
				[sentCanvas, hSent]
			] as const) {
				c.width = Math.round(w * dpr);
				c.height = Math.round(h * dpr);
			}

			// Phones get finer bars, so the words still have a shape
			const pitch = w < 560 ? 3 : 4;
			n = Math.max(0, Math.floor(w / pitch));
			xs = new Float32Array(n);
			// Each bar a whole number of device pixels wide, starting on a device pixel, so its edges stay sharp
			const barPx = Math.max(1, Math.round((pitch / 2) * dpr));
			const offset = (w - n * pitch) / 2;
			for (let j = 0; j < n; j++) {
				const left = Math.round((offset + j * pitch + pitch / 4) * dpr);
				xs[j] = (left + barPx / 2) / dpr;
			}
			barWidth = barPx / dpr;
			scale = (hSent / 2 - 1) / VIEW;

			({ own, kept } = spans(n));
			lo = Array.from({ length: 5 }, () => new Float32Array(n));
			hi = Array.from({ length: 5 }, () => new Float32Array(n));
			merge(PEAKS[0], n, lo[0], hi[0]);
			merge(PEAKS[0], n, lo[1], hi[1]);
			merge(PEAKS[1], n, lo[2], hi[2]);
			merge(PEAKS[1], n, lo[3], hi[3], GAIN);
			merge(PEAKS[2], n, lo[4], hi[4]);
			// What the clip does not keep is not there at all from the first stage on
			for (let s = 1; s < 5; s++) {
				for (let j = 0; j < n; j++) if (!kept[j]) lo[s][j] = hi[s][j] = 0;
			}

			// Resizing a canvas resets its state
			for (const c of [rc!, sc!]) {
				c.setTransform(dpr, 0, 0, dpr, 0, 0);
				c.lineCap = 'round';
				c.lineWidth = barWidth;
			}
			drawRecorded();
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

		/** The recording, drawn once per size: the device's own sounds in emerald, everything else as heard */
		function drawRecorded() {
			const c = rc!;
			const mid = hRec / 2;
			c.clearRect(0, 0, w, hRec);
			for (const mine of [0, 1]) {
				c.strokeStyle = mine ? EMERALD : RECORDING;
				c.beginPath();
				for (let j = 0; j < n; j++) if (own[j] === mine) bar(c, mid, xs[j], lo[0][j], hi[0][j]);
				c.stroke();
			}
		}

		const smooth = (k: number) => k * k * (3 - 2 * k);
		const mix = (a: number, b: number, k: number) => a + (b - a) * k;

		/** The sent lane resting at state s, at opacity alpha */
		function drawState(s: number, alpha: number, colour = CLEAN) {
			const c = sc!;
			const mid = hSent / 2;
			c.globalAlpha = alpha;
			c.strokeStyle = colour;
			c.beginPath();
			for (let j = 0; j < n; j++) if (s === 0 || kept[j]) bar(c, mid, xs[j], lo[s][j], hi[s][j]);
			c.stroke();
			c.globalAlpha = 1;
		}

		/**
		 * The sent lane during stage i, from state i to state i + 1. While it marks (m, 0..1), what the stage takes away
		 * turns emerald; while it changes (u, 0..1), the bars move to the new state and the emerald goes. The levelling
		 * takes nothing away: the whole clip warms to emerald and grows, and cools to ink.
		 */
		function drawStage(i: number, m: number, u: number) {
			const c = sc!;
			const mid = hSent / 2;
			const a = i;
			const b = i + 1;
			if (i === 2) {
				const glow = u < 1 ? m * (1 - smooth(Math.max(0, u - 0.35) / 0.65)) : 0;
				c.strokeStyle = TINT[Math.round(glow * (TINTS - 1))];
				c.beginPath();
				const k = smooth(u);
				for (let j = 0; j < n; j++) {
					if (kept[j]) bar(c, mid, xs[j], mix(lo[a][j], lo[b][j], k), mix(hi[a][j], hi[b][j], k));
				}
				c.stroke();
				return;
			}
			// What goes, in emerald, under the ink: where it was, shrinking to where it will be, and fading
			const k = smooth(u);
			c.globalAlpha = m * (1 - k);
			c.strokeStyle = EMERALD;
			c.beginPath();
			for (let j = 0; j < n; j++) {
				if (a !== 0 && !kept[j]) continue;
				const goes = !kept[j];
				const centre = (lo[a][j] + hi[a][j]) / 2;
				const l = goes ? centre : lo[b][j];
				const h = goes ? centre : hi[b][j];
				bar(c, mid, xs[j], mix(lo[a][j], l, k), mix(hi[a][j], h, k));
			}
			c.stroke();
			c.globalAlpha = 1;
			// What stays, in ink: first drawn back to what the two states share, then out to the new state
			c.strokeStyle = CLEAN;
			c.beginPath();
			for (let j = 0; j < n; j++) {
				if (!kept[j]) {
					// Cut by the first stage: the ink draws in to nothing as the emerald comes up
					if (a === 0 && u === 0 && m < 1) {
						const centre = (lo[a][j] + hi[a][j]) / 2;
						bar(c, mid, xs[j], mix(lo[a][j], centre, smooth(m)), mix(hi[a][j], centre, smooth(m)));
					}
					continue;
				}
				const shareLo = Math.max(lo[a][j], lo[b][j]);
				const shareHi = Math.max(shareLo, Math.min(hi[a][j], hi[b][j]));
				const l = u > 0 ? mix(shareLo, lo[b][j], k) : mix(lo[a][j], shareLo, smooth(m));
				const h = u > 0 ? mix(shareHi, hi[b][j], k) : mix(hi[a][j], shareHi, smooth(m));
				bar(c, mid, xs[j], l, h);
			}
			c.stroke();
		}

		function paint() {
			if (!w || !hSent) return;
			sc!.clearRect(0, 0, w, hSent);
			if (reduced) {
				drawState(4, 1);
				now = STEPS.length;
				return;
			}
			let p = time % PASS;
			if (p < FADE) {
				drawState(0, smooth(p / FADE));
				now = -1;
				return;
			}
			p -= FADE;
			if (p < REST) {
				drawState(0, 1);
				now = -1;
				return;
			}
			p -= REST;
			if (p < STEPS.length * STAGE) {
				const i = Math.floor(p / STAGE);
				const q = p - i * STAGE;
				now = i;
				if (q < MARK) drawStage(i, smooth(q / MARK), 0);
				else if (q < MARK + MORPH) drawStage(i, 1, (q - MARK) / MORPH);
				else drawState(i + 1, 1);
				return;
			}
			p -= STEPS.length * STAGE;
			now = STEPS.length;
			drawState(4, p < DONE ? 1 : 1 - smooth((p - DONE) / FADE));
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
		for (const c of [recCanvas, sentCanvas]) {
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
		io.observe(sentCanvas);

		const onVisibility = () => run();
		document.addEventListener('visibilitychange', onVisibility);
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

<section id="noise" class="noise" aria-labelledby="noise-title">
	<header class="words">
		<h3 id="noise-title" class="display">Your voice, <em>tidied up.</em></h3>
		<p class="body">
			The device cleans up every dictation before it goes to your speech service. Its own beeps and any low rumble
			come out, and your words are brought up to a steady level.
		</p>
	</header>

	<!-- A picture of what the words say, so a screen reader skips it -->
	<div class="scope" aria-hidden="true" style:--ratio={RATIO} style:--ceiling={CEILING / VIEW}>
		<p class="lane-label mono">Recorded <span>what the microphone hears</span></p>
		<div class="lane recorded">
			<canvas bind:this={recCanvas}></canvas>
			{#if !live}
				{#each STILLS as s (s.which)}
					<svg class={s.which} viewBox="0 {-s.top} {s.n * 4} {2 * s.top}" preserveAspectRatio="none">
						<path d={s.recorded} stroke={RECORDING} />
						<path d={s.mine} stroke={EMERALD} />
					</svg>
				{/each}
			{/if}
		</div>

		<ol class="steps mono">
			{#each STEPS as step, i (step.name)}
				<li class:done={i < now} class:now={i === now}>
					<span class="name">{step.name}</span>
					<span class="detail">{step.detail}</span>
				</li>
			{/each}
		</ol>

		<p class="lane-label mono">Sent <span>what your speech service gets</span></p>
		<div class="lane sent">
			<span class="ceiling high"></span>
			<span class="ceiling low"></span>
			<canvas bind:this={sentCanvas}></canvas>
			{#if !live}
				{#each STILLS as s (s.which)}
					<svg class={s.which} viewBox="0 -1000 {s.n * 4} 2000" preserveAspectRatio="none">
						<path d={s.sent} stroke={CLEAN} />
					</svg>
				{/each}
			{/if}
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
	/* The second half in the display face's accent (the serif's italic), like the story's headlines */
	h3 em {
		font-style: var(--display-accent);
	}
	.body {
		max-width: 26rem;
		color: var(--ink-2);
		text-wrap: pretty;
	}

	.scope {
		/* The sent lane's height; the recording's is the same scale, so only as tall as it needs */
		--lane: clamp(140px, 16vw, 230px);
		margin-top: clamp(40px, 7vh, 72px);
	}
	/* The lane's name, and on the right what it is */
	.lane-label {
		display: flex;
		justify-content: space-between;
		gap: 16px;
		margin-bottom: 10px;
		color: var(--ink);
	}
	.lane-label span {
		color: var(--ink-3);
		text-align: right;
	}
	.lane {
		position: relative;
	}
	.recorded {
		height: calc(var(--lane) * var(--ratio));
	}
	.sent {
		height: var(--lane);
	}
	canvas,
	.lane svg {
		position: absolute;
		inset: 0;
		width: 100%;
		height: 100%;
	}

	/* Where the limiter holds the peaks, above and below the middle */
	.ceiling {
		position: absolute;
		left: 0;
		right: 0;
		border-top: 1px dashed var(--rule);
	}
	.ceiling.high {
		top: calc(50% * (1 - var(--ceiling)));
	}
	.ceiling.low {
		bottom: calc(50% * (1 - var(--ceiling)));
	}

	/* The stages, between the two lanes */
	.steps {
		display: grid;
		grid-template-columns: repeat(4, minmax(0, 1fr));
		gap: 16px;
		margin: clamp(22px, 4vh, 36px) 0;
		padding: 0;
		list-style: none;
	}
	/* A hairline over each: ink once done, a heavier emerald while under way, the rule's grey before */
	.steps li {
		display: grid;
		gap: 2px;
		padding-top: 10px;
		border-top: 1px solid var(--ink);
		transition:
			border-color 0.4s var(--ease-out),
			box-shadow 0.4s var(--ease-out),
			opacity 0.4s var(--ease-out);
	}
	.steps .name {
		color: var(--ink);
	}
	.steps .detail {
		color: var(--ink-3);
	}
	.steps .now {
		border-top-color: var(--device-mint);
		box-shadow: inset 0 1px 0 var(--device-mint);
	}
	.steps li:not(.done, .now) {
		border-top-color: var(--rule);
		opacity: 0.5;
	}

	/* The still, drawn like the canvases */
	.lane svg {
		fill: none;
		stroke-linecap: round;
		overflow: visible;
	}
	.lane path {
		stroke-width: 2px;
		vector-effect: non-scaling-stroke;
	}
	.lane .narrow {
		display: none;
	}
	@media (max-width: 759px) {
		.lane .wide {
			display: none;
		}
		.lane .narrow {
			display: block;
		}
		.lane path {
			stroke-width: 1.5px;
		}
	}

	@media (max-width: 559px) {
		.steps {
			grid-template-columns: repeat(2, minmax(0, 1fr));
			gap: 14px 12px;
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

	@media (prefers-reduced-motion: reduce) {
		.steps li {
			transition: none;
		}
	}
</style>
