<!--
	A doc: its Markdown rendered at build time (+page.server.ts), between the site's header and footer.

	Wide (1200px and up): the docs on the left, the doc in the middle at a reading measure, and "On this page" on the
	right for a doc with sections enough to need it, both sticky. Narrower: a bar under the header names the doc and
	opens a menu with the docs and, under them, the doc's sections. It is a <details>, so it works without scripts.
-->
<script lang="ts">
	import { afterNavigate } from '$app/navigation';
	import { resolve } from '$app/paths';
	import SiteHeader from '#lib/components/SiteHeader.svelte';
	import SiteFooter from '#lib/components/SiteFooter.svelte';
	import DocsNav from '#lib/components/DocsNav.svelte';
	import DocsToc from '#lib/components/DocsToc.svelte';
	import { DOCS, docHref } from '#lib/docs.ts';
	import { copy } from '#lib/copy.ts';
	import '#lib/styles/prose.css';
	import type { PageProps } from './$types';

	let { data }: PageProps = $props();

	const t = $derived(copy.text.docs);
	const doc = $derived(data.doc);
	const at = $derived(DOCS.findIndex((d) => d.slug === doc.slug));
	const prev = $derived(DOCS[at - 1]);
	const next = $derived(DOCS[at + 1]);
	/** Only a doc with several sections gets a list of them; a short one is read whole. */
	const toc = $derived(doc.toc.filter((e) => e.depth === 2).length >= 4 ? doc.toc : []);

	let article: HTMLElement;
	let bar: HTMLDetailsElement;
	let menuOpen = $state(false);
	/** The section being read: the last heading that has scrolled up past the line under the header. */
	let active = $state<string>();

	afterNavigate(() => (menuOpen = false));

	$effect(() => {
		// Again for each doc: client-side navigation swaps the HTML under the same component
		void doc.slug;
		const heads = [...article.querySelectorAll<HTMLElement>('h2[id], h3[id]')];
		// A code block or table too wide for the page scrolls in its own box. Such a box takes the keyboard's focus, to
		// be scrolled with the arrow keys: Chrome and Firefox make it a stop themselves, Safari does not.
		const boxes = [...article.querySelectorAll<HTMLElement>('.prose pre, .prose .table-scroll')];
		let frame = 0;
		let sized = false;
		let live = true;
		const update = () => {
			frame = 0;
			if (!sized) {
				sized = true;
				for (const box of boxes) {
					if (box.scrollWidth > box.clientWidth) box.tabIndex = 0;
					else box.removeAttribute('tabindex');
				}
			}
			// A heading counts as reached once it is in the top fifth of the window, and always once a jump to it has
			// landed (just under the header)
			const offset = heads.length ? parseFloat(getComputedStyle(heads[0]).scrollMarginTop) || 0 : 0;
			const line = Math.max(offset + 24, innerHeight * 0.2);
			let id: string | undefined;
			for (const h of heads) {
				if (h.getBoundingClientRect().top > line) break;
				id = h.id;
			}
			// The last sections can be too short to scroll up that far: at the end of the page, the last one is read
			if (heads.length && scrollY > 0 && scrollY + innerHeight >= document.documentElement.scrollHeight - 2) {
				id = heads[heads.length - 1].id;
			}
			active = id;
		};
		const onScroll = () => (frame ||= requestAnimationFrame(update));
		const onResize = () => {
			sized = false;
			onScroll();
		};
		addEventListener('scroll', onScroll, { passive: true });
		addEventListener('resize', onResize, { passive: true });
		// The code face arriving changes how wide a block is
		document.fonts?.ready.then(() => live && onResize());
		update();
		return () => {
			live = false;
			removeEventListener('scroll', onScroll);
			removeEventListener('resize', onResize);
			cancelAnimationFrame(frame);
		};
	});

	/** A link chosen in the menu closes it (a jump within the page is no navigation to close it otherwise). */
	function closeOnLink(e: MouseEvent) {
		if ((e.target as Element).closest('a')) menuOpen = false;
	}
	function closeOnEscape(e: KeyboardEvent) {
		if (e.key === 'Escape' && menuOpen) {
			menuOpen = false;
			bar.querySelector('summary')?.focus();
		}
	}
</script>

<svelte:window onkeydown={closeOnEscape} />

<SiteHeader solid />

<main class="docs" class:has-toc={toc.length > 0}>
	<!-- Phones and tablets: the doc's name, and a menu of the docs and its sections -->
	<details class="bar" bind:open={menuOpen} bind:this={bar}>
		<!-- Named as read aloud: the crumb's parts run together without the separator, which is drawn, not spoken -->
		<summary aria-label="{t.title}: {t.pages[doc.slug].label}">
			<span class="crumb"><span class="muted">{t.title}</span><span class="sep" aria-hidden="true">/</span>{t.pages[doc.slug].label}</span>
			<svg class="chevron" viewBox="0 0 16 16" width="16" height="16" aria-hidden="true">
				<path d="m4 6 4 4 4-4" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round" />
			</svg>
		</summary>
		<!-- Only a click on a link inside matters here, and the links take the keys themselves -->
		<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions -->
		<div class="panel" onclick={closeOnLink}>
			<nav aria-label={t.title}>
				<DocsNav current={doc.slug} />
			</nav>
			{#if toc.length}
				<nav class="panel-toc" aria-labelledby="toc-title-menu">
					<p class="label" id="toc-title-menu">{t.onThisPage}</p>
					<DocsToc {toc} {active} />
				</nav>
			{/if}
		</div>
	</details>

	<!-- Wide screens: the docs, beside the doc -->
	<nav class="side" aria-label={t.title}>
		<div class="sticky">
			<a class="side-title display" href={resolve('docs/')}>{t.title}</a>
			<DocsNav current={doc.slug} />
		</div>
	</nav>

	<article bind:this={article} aria-labelledby="doc-title">
		<h1 id="doc-title" class="display">{doc.title}</h1>
		<div class="prose">
			<!-- The repository's own Markdown, rendered and checked at build time -->
			{@html doc.html}
		</div>

		<nav class="pager" aria-label="{t.previous} / {t.next}">
			{#if prev}
				<a class="prev" href={docHref(prev.slug)} rel="prev">
					<span class="dir">← {t.previous}</span>
					<span class="name display">{t.pages[prev.slug].label}</span>
				</a>
			{/if}
			{#if next}
				<a class="next" href={docHref(next.slug)} rel="next">
					<span class="dir">{t.next} →</span>
					<span class="name display">{t.pages[next.slug].label}</span>
				</a>
			{/if}
		</nav>
	</article>

	{#if toc.length}
		<!-- Wide screens: the doc's sections, beside it -->
		<nav class="toc" aria-labelledby="toc-title">
			<div class="sticky">
				<p class="label" id="toc-title">{t.onThisPage}</p>
				<DocsToc {toc} {active} />
			</div>
		</nav>
	{/if}
</main>

<SiteFooter />

<style>
	/*
	 * Phones first: the bar under the header, then the doc across the width. The docs' column shares its edges with
	 * the header's and the footer's (--section-max, centred).
	 */
	.docs {
		--bar-h: 48px;
		--edge: max(var(--gutter), calc((100% - var(--section-max)) / 2));
		padding: var(--header-h) var(--edge) clamp(72px, 10vh, 120px);
	}

	.bar {
		position: sticky;
		top: var(--header-h);
		z-index: 10;
		margin: 0 calc(-1 * var(--edge));
		background: color-mix(in srgb, var(--paper) 92%, transparent);
		-webkit-backdrop-filter: blur(12px) saturate(1.2);
		backdrop-filter: blur(12px) saturate(1.2);
		box-shadow: 0 1px 0 var(--rule);
	}
	summary {
		display: flex;
		align-items: center;
		justify-content: space-between;
		gap: 12px;
		height: var(--bar-h);
		padding: 0 var(--edge);
		font-size: 0.9375rem;
		font-weight: 550;
		cursor: pointer;
		list-style: none;
		-webkit-tap-highlight-color: transparent;
	}
	summary::-webkit-details-marker {
		display: none;
	}
	summary:focus-visible {
		outline-offset: -4px;
	}
	.crumb {
		min-width: 0;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
	}
	.muted {
		color: var(--ink-3);
		font-weight: 450;
	}
	.sep {
		margin: 0 0.5em;
		color: var(--ink-3);
		font-weight: 400;
	}
	.chevron {
		flex: none;
		color: var(--ink-2);
		transition: transform 0.2s var(--ease-out);
	}
	.bar[open] .chevron {
		transform: rotate(180deg);
	}
	.panel {
		position: absolute;
		inset: 100% 0 auto;
		max-height: calc(100svh - var(--header-h) - var(--bar-h));
		overflow-y: auto;
		overscroll-behavior: contain;
		padding: 18px var(--edge) 26px;
		background: var(--paper);
		box-shadow:
			0 1px 0 var(--rule),
			0 24px 40px -24px rgb(13 13 12 / 0.35);
		display: grid;
		gap: 24px;
	}
	.label {
		margin-bottom: 10px;
		font-size: 0.8125rem;
		font-weight: 600;
		color: var(--ink);
	}

	.side,
	.toc {
		display: none;
	}

	article {
		/* Jumps land under the header and the bar (prose.css), as does the section counted as being read */
		--jump-offset: calc(var(--header-h) + var(--bar-h) + 20px);
		min-width: 0;
		max-width: 70ch;
		margin: 0 auto;
		padding-top: clamp(32px, 6vh, 56px);
		font-size: 1.0625rem;
	}

	h1 {
		margin-bottom: clamp(24px, 4vh, 40px);
		font-size: calc(var(--display-scale-small) * clamp(2.375rem, 6.5vw, 3.75rem));
		letter-spacing: var(--display-tracking-small);
		line-height: 0.98;
		text-wrap: balance;
		/* The display face's tight leading clips descenders without a little room */
		padding-bottom: 0.04em;
	}

	/* The docs before and after this one, under a rule as the site's sections are */
	.pager {
		display: grid;
		grid-template-columns: minmax(0, 1fr) minmax(0, 1fr);
		gap: 16px;
		margin-top: clamp(56px, 9vh, 96px);
		padding-top: 22px;
		border-top: 1px solid var(--ink);
	}
	.pager a {
		display: grid;
		gap: 6px;
		padding: 4px 0;
		text-decoration: none;
	}
	.next {
		grid-column: 2;
		text-align: right;
	}
	.dir {
		color: var(--ink-3);
		font-size: 0.875rem;
	}
	.name {
		font-size: calc(var(--display-scale-small) * clamp(1.5rem, 3vw, 1.875rem));
		letter-spacing: var(--display-tracking-small);
		line-height: 1;
		text-decoration: underline;
		text-decoration-color: transparent;
		text-decoration-thickness: 2px;
		text-underline-offset: 0.18em;
		transition: text-decoration-color 0.15s ease;
	}
	.pager a:hover .name {
		text-decoration-color: var(--device-mint);
	}

	/*
	 * Wide: three columns, the docs, the doc and its sections. No bar: both lists are always in view.
	 */
	@media (min-width: 1200px) {
		.docs {
			display: grid;
			grid-template-columns: 200px minmax(0, 1fr) 200px;
			column-gap: clamp(40px, 4vw, 72px);
			align-items: start;
		}
		.bar {
			display: none;
		}
		.side,
		.toc {
			display: block;
			min-width: 0;
		}
		.sticky {
			position: sticky;
			top: calc(var(--header-h) + 40px);
			max-height: calc(100vh - var(--header-h) - 64px);
			overflow-y: auto;
			/* Its scrolling clips at its edges, so room all round for a focused link's ring (base.css: 2px, 3px out),
			   which the margin takes back */
			margin: -2px -6px 0;
			padding: 6px 6px 16px;
		}
		.side,
		.toc {
			padding-top: clamp(32px, 6vh, 56px);
			align-self: stretch;
		}
		.side-title {
			display: block;
			margin-bottom: 14px;
			font-size: calc(var(--display-scale-small) * 1.5rem);
			letter-spacing: var(--display-tracking-small);
			line-height: 1;
			text-decoration: none;
		}
		article {
			--jump-offset: calc(var(--header-h) + 24px);
			grid-column: 2;
			width: 100%;
			margin: 0;
			justify-self: center;
		}
	}

	@media (prefers-reduced-motion: reduce) {
		.chevron,
		.name {
			transition: none;
		}
	}
</style>
