<!--
	The wordmark and three links, fixed over the page. On the home page it is transparent over the story, where the
	chapter text has faded by the time it reaches the top; once the story has scrolled by, it takes the paper behind it
	so the install steps never run under it. The docs keep it solid.
-->
<script lang="ts">
	import { page } from '$app/state';
	import { resolve } from '$app/paths';
	import { REPO } from '#lib/site.ts';
	import { copy } from '#lib/copy.ts';
	interface Props {
		/** The paper behind it: the story has scrolled out from under it, or there is no story (the docs). */
		solid: boolean;
	}
	let { solid }: Props = $props();

	const home = $derived(page.route.id === '/');
	// The docs' index is the page the link goes to; a doc is in the part of the site it opens
	const current = $derived(
		page.route.id === '/docs' ? 'page' : page.route.id?.startsWith('/docs/') ? 'true' : undefined
	);
</script>

<svelte:head>
	<!-- Without scripts nothing marks the header solid, so it always has the paper behind it -->
	<noscript><style>.site-header { background: #f3f3ef; box-shadow: 0 1px 0 #d6d6cf; }</style></noscript>
</svelte:head>

<header class="site-header" class:solid>
	<a class="wordmark display" href={resolve('/')} aria-label={home ? 'VocaKey, back to the top' : 'VocaKey, home'}
		>VocaKey</a
	>
	<nav aria-label="Site">
		<a class="docs" href={resolve('docs/')} aria-current={current}>{copy.text.header.docs}</a>
		<a class="pill github" href={REPO} aria-label={copy.text.header.github}>
			<!-- The GitHub mark (Octicons, MIT) -->
			<svg viewBox="0 0 16 16" width="16" height="16" aria-hidden="true" focusable="false">
				<path
					fill="currentColor"
					d="M8 0c4.42 0 8 3.58 8 8a8.01 8.01 0 0 1-5.45 7.59c-.4.08-.55-.17-.55-.38 0-.27.01-1.13.01-2.2 0-.75-.25-1.23-.54-1.48 1.78-.2 3.65-.88 3.65-3.95 0-.88-.31-1.59-.82-2.15.08-.2.36-1.02-.08-2.12 0 0-.67-.22-2.2.82-.64-.18-1.32-.27-2-.27-.68 0-1.36.09-2 .27-1.53-1.03-2.2-.82-2.2-.82-.44 1.1-.16 1.92-.08 2.12-.51.56-.82 1.28-.82 2.15 0 3.06 1.86 3.75 3.64 3.95-.23.2-.44.55-.51 1.07-.46.21-1.61.55-2.33-.66-.15-.24-.6-.83-1.23-.82-.67.01-.27.38.01.53.34.19.73.9.82 1.13.16.45.68 1.31 2.69.94 0 .67.01 1.3.01 1.49 0 .21-.15.45-.55.38A8 8 0 0 1 0 8c0-4.42 3.58-8 8-8Z"
				/>
			</svg>
			<span class="github-label">{copy.text.header.github}</span>
		</a>
		<!-- The home page's install steps, from wherever the header is -->
		<a class="pill install" href={resolve('/#install')}>{copy.text.header.install}</a>
	</nav>
</header>

<style>
	/* Its edges line up with the story's box (--story-max, centred) and its gutter, so on a wide screen the wordmark
	   sits over the chapter text and the links over the device's side, not out at the screen's corners. */
	header {
		position: fixed;
		inset: 0 0 auto 0;
		z-index: 20;
		height: var(--header-h);
		--edge: max(var(--gutter), calc((100% - var(--story-max)) / 2 + var(--gutter)));
		padding: 0 var(--edge);
		padding-top: env(safe-area-inset-top);
		display: flex;
		align-items: center;
		justify-content: space-between;
		gap: 16px;
		transition:
			background-color 0.3s ease,
			box-shadow 0.3s ease;
	}
	header.solid {
		background: color-mix(in srgb, var(--paper) 88%, transparent);
		-webkit-backdrop-filter: blur(12px) saturate(1.2);
		backdrop-filter: blur(12px) saturate(1.2);
		box-shadow: 0 1px 0 var(--rule);
	}

	.wordmark {
		font-size: calc(1.5rem * var(--display-scale-small));
		letter-spacing: var(--display-tracking-small);
		line-height: 1;
		text-decoration: none;
		/* Optical alignment: the serif's x-height sits on the nav's centre line */
		padding-bottom: 3px;
	}

	nav {
		display: flex;
		align-items: center;
		gap: 8px;
		font-size: 0.875rem;
		font-weight: 550;
	}
	.pill {
		display: inline-flex;
		align-items: center;
		gap: 7px;
		height: 36px;
		padding: 0 14px;
		border-radius: 999px;
		text-decoration: none;
		white-space: nowrap;
		transition:
			transform 0.2s var(--ease-out),
			background-color 0.2s ease,
			border-color 0.2s ease;
	}
	.pill:hover {
		transform: translateY(-1px);
	}
	.pill svg {
		width: 1.15em;
		height: 1.15em;
		flex: none;
	}

	/* Docs: a plain link, quieter than the two pills. Behind it, the GitHub pill's translucent paper: nothing on
	   paper, but it keeps the word clear of the story passing under the transparent header */
	.docs {
		display: inline-flex;
		align-items: center;
		height: 36px;
		padding: 0 10px;
		border-radius: 999px;
		background: color-mix(in srgb, var(--paper) 55%, transparent);
		text-decoration: none;
		text-underline-offset: 0.3em;
	}
	.docs:hover,
	.docs[aria-current] {
		text-decoration: underline;
		text-decoration-thickness: 2px;
		text-decoration-color: var(--device-mint);
	}

	/* GitHub: an outline, the secondary of the two */
	.github {
		padding-left: 12px;
		border: 1px solid color-mix(in srgb, var(--ink) 22%, transparent);
		background: color-mix(in srgb, var(--paper) 55%, transparent);
	}
	.github:hover {
		border-color: var(--ink);
		background: var(--paper-raised);
	}

	.install {
		background: var(--ink);
		color: var(--paper);
	}
	.install:hover {
		background: #262624;
	}

	/* A narrow phone has no room for the three links in words: GitHub keeps only its mark */
	@media (max-width: 374px) {
		.github {
			padding: 0 10px;
		}
		.github-label {
			display: none;
		}
	}

	/* Desktop: proper buttons, easy to find and to hit */
	@media (min-width: 900px) {
		.wordmark {
			font-size: calc(1.75rem * var(--display-scale-small));
		}
		nav {
			gap: 10px;
			font-size: 0.9375rem;
		}
		.pill {
			height: 44px;
			padding: 0 22px;
			gap: 9px;
		}
		.github {
			padding-left: 18px;
		}
		.docs {
			height: 44px;
			padding: 0 14px;
		}
	}

	@media (prefers-reduced-motion: reduce) {
		.pill:hover {
			transform: none;
		}
	}
</style>
