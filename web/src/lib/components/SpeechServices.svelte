<!--
	Who turns the recording into text. VocaKey posts the audio to an OpenAI-compatible POST /v1/audio/transcriptions
	(docs/custom-endpoints.md, the Custom endpoints page), so it works with anything that serves that API, in the cloud or
	on your own network.
	Text bubbles, no logos: brand marks would need permission and would shout over the page. They come in two groups,
	the services in the cloud and the ones you run yourself, since where the audio goes is what tells them apart.

	The bubbles rise in, one after another, when the cluster comes into view, then float gently and out of step. With
	reduced motion (or without scripts) they are simply there, still.
-->
<script lang="ts">
	import { docHref } from '#lib/docs.ts';
	import { copy, lines } from '#lib/copy.ts';
	import { onMount } from 'svelte';

	const t = $derived(copy.text.speech);
	const title = $derived(lines(t.title));
	// "Works with" is all the page claims for any of them. `title` names the group's label in the copy.
	const GROUPS = [
		{ id: 'speech-cloud', title: 'cloud', services: ['OpenAI', 'Groq'] },
		{ id: 'speech-local', title: 'local', services: ['Ollama', 'Speaches'] }
	] as const;
	/** Every bubble's place in the rise-in, across both groups, so they come in one after another. */
	const order = (g: number, k: number): number =>
		GROUPS.slice(0, g).reduce((n, group) => n + group.services.length, 0) + k;
	const COUNT = order(GROUPS.length, 0);
	const ENDPOINTS_DOC = docHref('custom-endpoints');

	let cloud: HTMLElement;
	/** The bubbles wait out of sight until the cluster scrolls into view. Only with scripts and motion welcome:
	 *  otherwise this never turns on and the server-rendered bubbles just show. */
	let armed = $state(false);
	let shown = $state(false);

	onMount(() => {
		if (matchMedia('(prefers-reduced-motion: reduce)').matches) return;
		armed = true;
		const io = new IntersectionObserver(
			(entries) => {
				if (!entries.some((e) => e.isIntersecting)) return;
				// They come in once; scrolling back up and down again does not replay it
				shown = true;
				io.disconnect();
			},
			{ threshold: 0.3 }
		);
		io.observe(cloud);
		return () => io.disconnect();
	});
</script>

<section id="speech" class="speech" aria-labelledby="speech-title">
	<header class="words">
		<h3 id="speech-title" class="display">{title[0]}{#if title[1]}{' '}<em>{title[1]}</em>{/if}</h3>
		<p class="body">{t.body}</p>
	</header>

	<div class="cloud" class:armed class:shown bind:this={cloud}>
		<div class="groups">
			{#each GROUPS as group, g (group.id)}
				<div class="group">
					<p id={group.id} class="group-title">{t[group.title]}</p>
					<ul aria-labelledby={group.id}>
						{#each group.services as name, k (name)}
							<li style:--i={order(g, k)}>
								<span class="bubble"><span class="name display">{name}</span></span>
							</li>
						{/each}
					</ul>
				</div>
			{/each}
		</div>
		<!-- A row of its own: the whole family, in ink, and a link to the docs page on how to point VocaKey at one -->
		<ul class="rest">
			<li class="any" style:--i={COUNT}>
				<a class="bubble" href={ENDPOINTS_DOC}>
					<span class="name">{t.any}</span>
					<span class="visually-hidden">: how to set one up</span>
					<svg viewBox="0 0 16 16" width="16" height="16" aria-hidden="true">
						<path
							d="M3 8h10M8.5 3.5 13 8l-4.5 4.5"
							fill="none"
							stroke="currentColor"
							stroke-width="1.8"
							stroke-linecap="round"
							stroke-linejoin="round"
						/>
					</svg>
				</a>
			</li>
		</ul>
	</div>
</section>

<style>
	.speech {
		margin-top: clamp(96px, 15vh, 168px);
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

	.cloud {
		margin-top: clamp(40px, 7vh, 72px);
	}

	/* The two groups: stacked on phones, side by side and centred on wider screens */
	.groups {
		display: grid;
		gap: 32px;
		justify-content: center;
	}
	.group-title {
		color: var(--ink-2);
		font-size: 0.9375rem;
		text-align: center;
		margin-bottom: 14px;
	}

	/* A centred cluster that wraps; every other bubble sits a little lower, so it reads as a cloud, not a row */
	ul {
		display: flex;
		flex-wrap: wrap;
		justify-content: center;
		align-items: flex-start;
		gap: 12px 10px;
	}
	li {
		/* Each one floats on its own beat, so the cluster never moves as a block */
		--float: calc(5.2s + var(--i) * 0.65s);
	}
	li:nth-child(even) {
		margin-top: 14px;
	}

	/* A speech bubble: one corner tucked in, where its tail would be */
	.bubble {
		display: inline-flex;
		align-items: center;
		padding: 0.6em 1.1em 0.65em;
		border-radius: 1.6em 1.6em 1.6em 0.45em;
		background: var(--paper-raised);
		box-shadow:
			0 1px 2px rgb(13 13 12 / 0.06),
			0 12px 28px -14px rgb(13 13 12 / 0.24);
		line-height: 1;
	}
	.name {
		font-size: calc(var(--display-scale-small) * clamp(1.375rem, 2.6vw, 2.5rem));
		letter-spacing: var(--display-tracking-small);
		line-height: 1;
	}
	/* The last, wider and in ink, on a row of its own under both groups and not lowered */
	.rest {
		margin-top: clamp(24px, 4vh, 36px);
	}
	.any {
		flex-basis: 100%;
		display: flex;
		justify-content: center;
	}
	.any .bubble {
		flex-direction: row;
		align-items: center;
		gap: 16px;
		padding: 1em 1.2em 1em 1.4em;
		background: var(--ink);
		color: var(--paper);
		text-decoration: none;
		box-shadow:
			0 1px 2px rgb(13 13 12 / 0.1),
			0 16px 32px -14px rgb(13 13 12 / 0.5);
	}
	.any .name {
		font-family: var(--font-body);
		font-size: clamp(1rem, 1.4vw, 1.125rem);
		font-weight: 550;
		letter-spacing: -0.01em;
		line-height: 1.3;
	}
	.any svg {
		flex: none;
		color: var(--device-mint);
		transition: transform 0.25s var(--ease-out);
	}
	.any .bubble:hover svg {
		transform: translateX(3px);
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
		.groups {
			grid-template-columns: auto auto;
			gap: clamp(48px, 8vw, 120px);
		}
		ul {
			gap: 16px 14px;
		}
		.bubble {
			padding: 0.55em 1.1em 0.6em;
		}
		li:nth-child(even) {
			margin-top: 26px;
		}
	}

	/* Motion: waiting out of sight, then rising in one after another, then floating */
	.armed:not(.shown) li {
		opacity: 0;
	}
	.shown li {
		animation:
			rise 0.9s var(--ease-out) calc(var(--i) * 110ms) both,
			float var(--float) ease-in-out calc(var(--i) * -1.4s) infinite alternate;
	}
	@keyframes rise {
		from {
			opacity: 0;
			transform: translateY(26px) scale(0.94);
		}
	}
	/* translate, not transform: it adds to the rise instead of replacing it */
	@keyframes float {
		from {
			translate: 0 3px;
		}
		to {
			translate: 0 -5px;
		}
	}

	@media (prefers-reduced-motion: reduce) {
		li,
		.shown li {
			animation: none;
			opacity: 1;
		}
		.any svg {
			transition: none;
		}
	}
</style>
