<!--
	After the install steps: a heading that says there is more, then what else is good about it, in this order: ClearVoice, one dictation in two panels side by
	side, before and after the device cleans it up; the 60 fps screen, large, the real firmware recorded frame by frame
	(tools/video/scenes/site-smooth.scene, rendered to static/media/smooth.mp4) playing in a flat drawing of the device;
	the speech services it works with; the grip; more devices (coming soon); the sponsor ask; and two short points.

	Each callout after the first brings its own space above it and its ink rule, so moving one cannot lose a gap. The
	first (ClearVoice) has none: the heading's bottom margin is its space.

	Like the install steps and the footer, it sits in a centred column at most --section-max wide.

	The video loads only when it comes into view, plays while it is in view, and can be paused (it loops for longer than
	five seconds). With reduced motion asked for, it waits for a press of Play. Its poster is an image under it, loaded
	lazily: a video's own poster is fetched with the page, and on a slow connection its 37 kB took a share of the line
	from what the first screen needs.
-->
<script lang="ts">
	import { onMount } from 'svelte';
	import { asset } from '$app/paths';
	import { REPO } from '#lib/site.ts';
	import { copy, around, lines, LINKED } from '#lib/copy.ts';
	import SpeechServices from '#lib/components/SpeechServices.svelte';
	import Accessorize from '#lib/components/Accessorize.svelte';
	import NoiseCallout from '#lib/components/NoiseCallout.svelte';
	import MoreDevices from '#lib/components/MoreDevices.svelte';
	import SponsorCallout from '#lib/components/SponsorCallout.svelte';


	const t = $derived(copy.text);
	/** The open source point, cut around "on GitHub": a link */
	const github = $derived(around(t.points.openSource.body, LINKED.github));

	let video: HTMLVideoElement;
	let playing = $state(false);
	/** The visitor paused it (or, with reduced motion, has not started it): visibility alone never plays it then. */
	let held = $state(false);
	let inView = false;

	function play() {
		video.play().catch((err) => {
			// Autoplay refused (iOS Low Power Mode, for one): the poster stays, and Play is there to press. An AbortError
			// is only the observer pausing it before it started (scrolled past while loading): the next visit plays it.
			if (err?.name === 'NotAllowedError') held = true;
		});
	}

	function toggle() {
		if (playing) {
			held = true;
			video.pause();
		} else {
			held = false;
			play();
		}
	}

	onMount(() => {
		held = matchMedia('(prefers-reduced-motion: reduce)').matches;
		const io = new IntersectionObserver(
			(entries) => {
				// A quick change (the jump to a #more link, a flick) can come as two entries at once: the last is now
				inView = entries[entries.length - 1].isIntersecting;
				if (inView && !held) play();
				else if (!inView && !video.paused) video.pause();
			},
			{ threshold: 0.35 }
		);
		io.observe(video);
		return () => io.disconnect();
	});
</script>

<svelte:head>
	<!-- Without scripts the browser gives the video its own controls, and this toggle would do nothing -->
	<noscript><style>.callouts .device .toggle { display: none; }</style></noscript>
</svelte:head>

<section id="more" class="callouts" aria-labelledby="callouts-title">
	<h2 id="callouts-title" class="title display">
		{#each lines(t.more.title) as line, i (i)}{#if i > 0}<br />{' '}{/if}{line}{/each}
	</h2>

	<NoiseCallout />

	<div class="smooth">
		<div class="words">
			<p class="figure display" aria-hidden="true">60<span class="unit mono">fps</span></p>
			<h3 class="display">{t.smooth.title}</h3>
			<p class="body">{t.smooth.body}</p>
		</div>

		<figure class="device">
			<div class="case">
				<div class="glass" aria-hidden="true"></div>
				<!-- The poster, under the video, which is clear until it has a frame to show -->
				<img
					class="screen poster"
					src={asset('media/smooth-poster.jpg')}
					alt=""
					width="736"
					height="896"
					loading="lazy"
					decoding="async"
				/>
				<!-- No speech or sound in it, so no captions; the label says what it shows -->
				<!-- svelte-ignore a11y_media_has_caption -->
				<video
					class="screen"
					bind:this={video}
					onplay={() => (playing = true)}
					onpause={() => (playing = false)}
					muted
					loop
					playsinline
					preload="none"
					width="736"
					height="896"
					aria-label="The device's Settings list flicked to its end and back, then its keyboard layouts flying past, at 60 frames a second"
				>
					<source src={asset('media/smooth.mp4')} type="video/mp4" />
				</video>
				<div class="sheen" aria-hidden="true"></div>
				<span class="key boot" aria-hidden="true"></span>
				<span class="port" aria-hidden="true"></span>
				<span class="key pwr" aria-hidden="true"></span>
			</div>
			<button type="button" class="toggle mono" onclick={toggle} aria-label={playing ? 'Pause the video' : 'Play the video'}>
				<svg viewBox="0 0 12 12" width="10" height="10" aria-hidden="true">
					{#if playing}
						<path d="M2.5 1.5h2.2v9H2.5zM7.3 1.5h2.2v9H7.3z" fill="currentColor" />
					{:else}
						<path d="M2.5 1.2 10.5 6l-8 4.8z" fill="currentColor" />
					{/if}
				</svg>
				{playing ? t.smooth.pause : t.smooth.play}
			</button>
		</figure>
	</div>

	<SpeechServices />
	<Accessorize />
	<MoreDevices />
	<SponsorCallout />

	<ul class="points">
		<li>
			<h3 class="display">{t.points.layouts.title}</h3>
			<p>{t.points.layouts.body}</p>
		</li>
		<li>
			<h3 class="display">{t.points.openSource.title}</h3>
			<p>{github[0]}<a href={REPO}>{github[1]}</a>{github[2]}</p>
		</li>
	</ul>
</section>

<style>
	/* A link to any callout (#noise, #speech, #accessorize, #devices, #sponsor) lands below the fixed header */
	.callouts > :global(section) {
		scroll-margin-top: var(--header-h);
	}
	.callouts {
		position: relative;
		z-index: 1;
		/* A link to #more lands below the fixed header */
		scroll-margin-top: var(--header-h);
		background: var(--paper);
		/* Content at most --section-max wide, centred; never closer to the edges than the gutter */
		padding: 0 max(var(--gutter), calc((100% - var(--section-max)) / 2)) clamp(72px, 12vh, 140px);
	}

	/* As the install section's title, and as far from what it heads: the page's second chapter of words */
	.title {
		padding-top: clamp(56px, 10vh, 120px);
		margin-bottom: clamp(56px, 9vh, 104px);
		font-size: max(
			calc(var(--display-scale-small) * 2.75rem),
			min(calc(var(--display-scale) * 15.5vw), calc(min(var(--display-scale), 1.1) * 8.5rem))
		);
		text-wrap: balance;
	}

	/* The featured callout: words and the device, side by side on wide screens */
	.smooth {
		display: grid;
		grid-template-columns: minmax(0, 1fr);
		gap: clamp(36px, 6vh, 56px);
		align-items: center;
		margin-top: clamp(96px, 15vh, 168px);
		padding-top: clamp(28px, 5vh, 48px);
		border-top: 1px solid var(--ink);
	}

	.figure {
		display: flex;
		align-items: flex-start;
		gap: 0.08em;
		font-size: calc(var(--display-scale-small) * clamp(7rem, 26vw, 15rem));
		letter-spacing: var(--display-tracking);
		line-height: 0.78;
		font-variant-numeric: tabular-nums;
	}
	/* In proportion to the numeral (em of .figure), so it reads as part of it at every width; never below 1.5rem */
	.unit {
		margin-top: 0.3em;
		font-size: max(1.5rem, 0.13em);
		letter-spacing: 0.02em;
		line-height: 1;
		color: var(--accent-ink);
	}
	.words h3 {
		margin-top: clamp(20px, 3vh, 32px);
		font-size: calc(var(--display-scale-small) * clamp(2rem, 4.4vw, 3.5rem));
		line-height: 0.95;
	}
	.body {
		margin-top: 14px;
		max-width: 26rem;
		color: var(--ink-2);
		text-wrap: pretty;
	}

	/*
	 * The device, flat, in the 3D model's proportions (Waveshare's drawing): a 37.6 x 45.2 mm case with ~8.5 mm corners,
	 * the 28.70 x 34.94 mm screen centred in it with 3.43 mm corners; BOOT, the USB-C port and PWR on the right edge at
	 * 29 %, 51 % and 73 % of the height.
	 */
	.device {
		justify-self: center;
		display: grid;
		justify-items: center;
		gap: 18px;
	}
	.case {
		position: relative;
		width: clamp(220px, 62vw, 300px);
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
		object-fit: cover;
	}
	/* Black until the poster is in; the video over it stays clear until it has a frame */
	.poster {
		background: #000;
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

	.toggle {
		display: inline-flex;
		align-items: center;
		gap: 8px;
		height: 32px;
		padding: 0 14px;
		border: 1px solid var(--rule);
		border-radius: 999px;
		background: var(--paper-raised);
		color: var(--ink-2);
		cursor: pointer;
	}
	.toggle:hover {
		color: var(--ink);
		border-color: var(--ink-3);
	}

	/* The short points */
	.points {
		display: grid;
		grid-template-columns: minmax(0, 1fr);
		gap: 28px;
		margin-top: clamp(96px, 15vh, 168px);
	}
	.points li {
		padding-top: 16px;
		border-top: var(--hairline);
	}
	.points h3 {
		font-size: calc(var(--display-scale-small) * 1.75rem);
		letter-spacing: var(--display-tracking-small);
		line-height: 1;
		margin-bottom: 10px;
	}
	.points p {
		color: var(--ink-2);
		max-width: 24rem;
		text-wrap: pretty;
	}
	.points a {
		color: var(--ink);
		font-weight: 550;
	}
	.points a:hover {
		text-decoration-thickness: 2px;
	}

	@media (min-width: 760px) {
		.smooth {
			grid-template-columns: minmax(0, 7fr) minmax(0, 5fr);
			gap: 48px;
		}
		.case {
			width: clamp(240px, 24vw, 320px);
		}
		/* Two points on the same 7:5 split as the callouts above, so their left edges line up down the page */
		.points {
			grid-template-columns: minmax(0, 7fr) minmax(0, 5fr);
			gap: 48px;
		}
	}
</style>
