<script lang="ts">
	import { onMount } from 'svelte';
	import { onNavigate, afterNavigate } from '$app/navigation';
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
	import { page } from '$app/state';
	import { copy } from '#lib/copy.ts';
	import { SITE } from '#lib/site.ts';

	let { children }: LayoutProps = $props();

	// Smooth scrolling (base.css) from now on, not before: SvelteKit has already put a reloaded page back where it
	// was, which must be a jump
	onMount(() => {
		const root = document.documentElement;
		root.classList.add('smooth');
		return () => root.classList.remove('smooth');
	});
	// A move to another page jumps, as a page load would: to its top, or straight to its anchor (Install, from the
	// docs). Only a jump within the page glides. onNavigate rather than beforeNavigate, which also runs for a link that
	// unloads the page (another site): Back can bring the page from the browser's cache as it was, and nothing would
	// put the class back. And after such a return SvelteKit skips beforeNavigate for the next move, not onNavigate.
	onNavigate(({ from, to }) => {
		if (to && from?.url.pathname !== to.url.pathname) document.documentElement.classList.remove('smooth');
	});
	afterNavigate(() => {
		requestAnimationFrame(() => document.documentElement.classList.add('smooth'));
	});

	// The one place a page's <title> and description are set: a page's load may return its own (App.PageData.meta, as
	// the docs do); every other page has the home page's
	const meta = $derived(page.data.meta);
	const title = $derived(meta?.title ?? copy.text.meta.title);
	const description = $derived(meta?.description ?? copy.text.meta.description);
	const url = $derived(SITE + (meta?.path ?? ''));
	// The docs set no italic display type, so they need no head start on it
	const docs = $derived(page.route.id?.startsWith('/docs') ?? false);
	const IMAGE_ALT =
		'“The open voice keyboard.” beside VocaKey, a small black keyboard whose touchscreen says Ready, and a $30 price sticker.';
</script>

<svelte:head>
	<title>{title}</title>
	<meta name="description" content={description} />
	<link rel="canonical" href={url} />
	<link rel="preload" as="font" type="font/woff2" crossorigin="anonymous" href={serifLatin} />
	{#if !docs}
		<link rel="preload" as="font" type="font/woff2" crossorigin="anonymous" href={serifItalicLatin} />
	{/if}
	<link rel="preload" as="font" type="font/woff2" crossorigin="anonymous" href={interLatin} />
	<meta property="og:type" content="website" />
	<meta property="og:site_name" content="VocaKey" />
	<meta property="og:title" content={title} />
	<meta property="og:description" content={description} />
	<meta property="og:url" content={url} />
	<!-- The share image is static/og.png, rendered from the /og/ page by scripts/og.mjs. Crawlers need it absolute. -->
	<meta property="og:image" content="{SITE}og.png" />
	<meta property="og:image:type" content="image/png" />
	<meta property="og:image:width" content="1200" />
	<meta property="og:image:height" content="630" />
	<meta property="og:image:alt" content={IMAGE_ALT} />
	<!-- The share video: the same card, the device swaying, the image its poster (scripts/og-video.mjs). After the image,
	     which stays the card wherever video is not played. No Twitter player card: that would need a player page. -->
	<meta property="og:video" content="{SITE}og.mp4" />
	<meta property="og:video:secure_url" content="{SITE}og.mp4" />
	<meta property="og:video:type" content="video/mp4" />
	<meta property="og:video:width" content="1200" />
	<meta property="og:video:height" content="630" />
	<meta name="twitter:card" content="summary_large_image" />
	<meta name="twitter:title" content={title} />
	<meta name="twitter:description" content={description} />
	<meta name="twitter:image" content="{SITE}og.png" />
	<meta name="twitter:image:alt" content={IMAGE_ALT} />
	<!-- Without scripts nothing adds the class, and the browser's own restore on reload is a jump anyway (base.css) -->
	<noscript><style>@media (prefers-reduced-motion: no-preference) { html { scroll-behavior: smooth; } }</style></noscript>
</svelte:head>

{@render children()}
