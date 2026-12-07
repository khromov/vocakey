<script lang="ts">
	import { REPO } from '#lib/site.ts';
	import { copy, around, LINKED } from '#lib/copy.svelte.ts';

	const t = $derived(copy.text.footer);
	const LINKS = $derived([
		{ label: t.github, href: REPO },
		{ label: t.hardware, href: `${REPO}/blob/main/docs/hardware.md` },
		{ label: t.security, href: `${REPO}/blob/main/docs/security.md` },
		{ label: t.endpoints, href: `${REPO}/blob/main/docs/custom-endpoints.md` }
	]);
	/** The credit, cut around the earlier project's name: a link */
	const credit = $derived(around(t.credit, LINKED.taptalk));
</script>

<footer>
	<div class="wrap">
		<p class="wordmark display">VocaKey</p>
		<nav aria-label="Project">
			<ul>
				{#each LINKS as link (link.href)}
					<li><a href={link.href}>{link.label}</a></li>
				{/each}
			</ul>
		</nav>
		<p class="credit mono">
			{credit[0]}<a href="https://github.com/jrfferreira/taptalk-keyboard">{credit[1]}</a>{credit[2]}
		</p>
	</div>
</footer>

<style>
	footer {
		position: relative;
		z-index: 1;
		background: var(--paper);
		/* The same centred column as the sections above it, at most --section-max wide */
		padding: 0 max(var(--gutter), calc((100% - var(--section-max)) / 2)) max(32px, env(safe-area-inset-bottom));
	}
	.wrap {
		padding-top: 28px;
		border-top: 1px solid var(--ink);
		display: grid;
		grid-template-columns: minmax(0, 1fr);
		gap: 18px;
		align-items: baseline;
	}
	.wordmark {
		font-size: calc(var(--display-scale-small) * 1.75rem);
		letter-spacing: var(--display-tracking-small);
		line-height: 1;
	}
	ul {
		display: flex;
		flex-wrap: wrap;
		gap: 6px 22px;
		font-size: 0.9375rem;
		font-weight: 500;
	}
	a {
		text-decoration: none;
	}
	a:hover {
		text-decoration: underline;
	}
	.credit {
		color: var(--ink-3);
	}
	.credit a {
		color: var(--ink-2);
		text-decoration: underline;
	}

	@media (min-width: 760px) {
		.wrap {
			grid-template-columns: auto 1fr auto;
			gap: 32px;
		}
		ul {
			justify-content: center;
		}
	}
	/* With room for equal side columns (the credit needs ~310px), the links sit at the column's true centre rather
	   than pushed left by the credit being wider than the wordmark */
	@media (min-width: 1200px) {
		.wrap {
			grid-template-columns: 1fr auto 1fr;
		}
		.credit {
			justify-self: end;
		}
	}
</style>
