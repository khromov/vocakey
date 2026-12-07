<!--
	Accessorize: a 3D-printed grip that makes the device nicer to hold. Until its photo exists, a placeholder frame holds
	the photo's place at the same size, so the section looks the same once the photo goes in.
-->
<script lang="ts">
	import { asset } from '$app/paths';
	import { copy } from '#lib/copy.svelte.ts';

	/**
	 * The grip's photo: put the file in web/static/media/ (4:3, about 1600 x 1200, a JPEG) and set its path here, e.g.
	 * 'media/grip.jpg'. null shows the placeholder.
	 */
	const GRIP_PHOTO: string | null = null;
</script>

<section id="accessorize" class="accessorize" aria-labelledby="accessorize-title">
	<figure class="photo">
		{#if GRIP_PHOTO}
			<img
				src={asset(GRIP_PHOTO)}
				width="1600"
				height="1200"
				alt="VocaKey in a 3D-printed grip, held in one hand"
				loading="lazy"
				decoding="async"
			/>
		{:else}
			<!-- Nothing to describe yet, so nothing for a screen reader to hear -->
			<div class="placeholder" aria-hidden="true">
				<span class="corner tl"></span>
				<span class="corner tr"></span>
				<span class="corner bl"></span>
				<span class="corner br"></span>
				<p class="mono">{copy.text.grip.photoSoon}</p>
			</div>
		{/if}
	</figure>

	<div class="words">
		<h3 id="accessorize-title" class="display">{copy.text.grip.title}</h3>
		<p class="body">{copy.text.grip.body}</p>
	</div>
</section>

<style>
	.accessorize {
		display: grid;
		grid-template-columns: minmax(0, 1fr);
		gap: clamp(28px, 4.5vh, 44px);
		margin-top: clamp(96px, 15vh, 168px);
		padding-top: clamp(28px, 5vh, 48px);
		border-top: 1px solid var(--ink);
	}

	.photo {
		aspect-ratio: 4 / 3;
		border-radius: 20px;
		overflow: hidden;
		/* A shade darker than the paper: reads as a space set aside, not as a hole in the page */
		background: #e8e8e2;
	}
	.photo img {
		width: 100%;
		height: 100%;
		object-fit: cover;
	}

	/* Crop marks at the corners and a small label: a frame waiting for its picture */
	.placeholder {
		position: relative;
		display: grid;
		place-items: center;
		height: 100%;
		box-shadow: inset 0 0 0 1px rgb(13 13 12 / 0.06);
		border-radius: inherit;
	}
	.placeholder p {
		color: var(--ink-3);
	}
	.corner {
		position: absolute;
		width: 18px;
		height: 18px;
		border: 0 solid var(--ink-3);
		opacity: 0.55;
	}
	.tl {
		top: 22px;
		left: 22px;
		border-width: 1px 0 0 1px;
	}
	.tr {
		top: 22px;
		right: 22px;
		border-width: 1px 1px 0 0;
	}
	.bl {
		bottom: 22px;
		left: 22px;
		border-width: 0 0 1px 1px;
	}
	.br {
		bottom: 22px;
		right: 22px;
		border-width: 0 1px 1px 0;
	}

	h3 {
		font-size: calc(var(--display-scale-small) * clamp(2rem, 4.4vw, 3.5rem));
		line-height: 0.95;
		padding-bottom: 0.04em;
	}
	.body {
		margin-top: 14px;
		max-width: 22rem;
		color: var(--ink-2);
		text-wrap: pretty;
	}

	/* Wider: the photo on the left, the words on the right (the 60 fps callout above has them the other way round).
	   The words start at the top, under the rule, like every section's heading. */
	@media (min-width: 760px) {
		.accessorize {
			grid-template-columns: minmax(0, 7fr) minmax(0, 5fr);
			gap: 48px;
			align-items: start;
		}
	}
</style>
