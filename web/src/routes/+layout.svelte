<script lang="ts">
	import { onMount } from 'svelte';
	// Inter for the body, Geist Mono for labels, Instrument Serif (upright and italic) for the display face
	import '@fontsource-variable/inter/wght.css';
	import '@fontsource-variable/geist-mono';
	import '@fontsource/instrument-serif/400.css';
	import '@fontsource/instrument-serif/400-italic.css';
	import '#lib/styles/tokens.css';
	import '#lib/styles/typography.css';
	import '#lib/styles/base.css';
	// The hero's faces, preloaded so its first paint is already in the right type: its headline is one upright line
	// and one italic, its lede is Inter. Latin subsets only; the others load on demand like any other face.
	import serifLatin from '@fontsource/instrument-serif/files/instrument-serif-latin-400-normal.woff2?url';
	import serifItalicLatin from '@fontsource/instrument-serif/files/instrument-serif-latin-400-italic.woff2?url';
	import interLatin from '@fontsource-variable/inter/files/inter-latin-wght-normal.woff2?url';
	import type { LayoutProps } from './$types';

	let { children }: LayoutProps = $props();

	// Smooth scrolling (base.css) from now on, not before: SvelteKit has already put a reloaded page back where it
	// was, which must be a jump
	onMount(() => {
		const root = document.documentElement;
		root.classList.add('smooth');
		return () => root.classList.remove('smooth');
	});

	const SITE = 'https://khromov.github.io/vocakey/';
	const TITLE = 'VocaKey: the open voice keyboard';
	const DESCRIPTION =
		'An open source device you talk to. Hold the button, speak, let go, and your words are typed into any app or AI agent, over USB or Bluetooth.';
	const IMAGE_ALT =
		'“The open voice keyboard.” beside VocaKey, a small black keyboard whose touchscreen says Ready, and a $30 price sticker.';
</script>

<svelte:head>
	<title>{TITLE}</title>
	<meta name="description" content={DESCRIPTION} />
	<link rel="canonical" href={SITE} />
	<link rel="preload" as="font" type="font/woff2" crossorigin="anonymous" href={serifLatin} />
	<link rel="preload" as="font" type="font/woff2" crossorigin="anonymous" href={serifItalicLatin} />
	<link rel="preload" as="font" type="font/woff2" crossorigin="anonymous" href={interLatin} />
	<meta property="og:type" content="website" />
	<meta property="og:site_name" content="VocaKey" />
	<meta property="og:title" content={TITLE} />
	<meta property="og:description" content={DESCRIPTION} />
	<meta property="og:url" content={SITE} />
	<!-- The share image is static/og.png, rendered from the /og/ page by scripts/og.mjs. Crawlers need it absolute. -->
	<meta property="og:image" content="{SITE}og.png" />
	<meta property="og:image:type" content="image/png" />
	<meta property="og:image:width" content="1200" />
	<meta property="og:image:height" content="630" />
	<meta property="og:image:alt" content={IMAGE_ALT} />
	<meta name="twitter:card" content="summary_large_image" />
	<meta name="twitter:title" content={TITLE} />
	<meta name="twitter:description" content={DESCRIPTION} />
	<meta name="twitter:image" content="{SITE}og.png" />
	<meta name="twitter:image:alt" content={IMAGE_ALT} />
	<!-- Without scripts nothing adds the class, and the browser's own restore on reload is a jump anyway (base.css) -->
	<noscript><style>@media (prefers-reduced-motion: no-preference) { html { scroll-behavior: smooth; } }</style></noscript>
</svelte:head>

{@render children()}
