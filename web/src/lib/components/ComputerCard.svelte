<!--
	"On your computer": a chat with an agent beside the device, showing what the keystrokes do. The dictated prompt is
	typed into its composer, Send's Enter sends it, and the agent answers in a line. It plays in step with the device's
	screen by reading the player's scene, time and marks every frame, and shows only in the chapters that have a computer
	act (story.ts). Decorative: the chapter text says the same, so it is hidden from assistive tech.

	Generic on purpose: no product's look or wording. Paper and ink, the device's emerald as the one accent.
-->
<script lang="ts" module>
	import { CHAPTERS, type ComputerAct } from '#lib/story.ts';
	import { copy, type SiteCopy } from '#lib/copy.ts';

	interface Message {
		/** Stable per message, so a message already shown is not shown arriving again. */
		key: string;
		who: 'you' | 'agent';
		text: string;
		/** The agent has the prompt but has not answered yet. */
		working?: boolean;
	}

	interface CardState {
		/** The conversation so far, oldest first. */
		thread: Message[];
		/** What the composer holds. */
		text: string;
		/**
		 * What Undo's backspaces have taken off its end so far. It stays on show after `text`, on red, so the
		 * deletion can be seen at every moment (a scroll past would otherwise catch only an empty composer).
		 */
		gone: string;
		/** Keys are arriving: the caret holds still instead of blinking. */
		keys: boolean;
		/** Enter has just been struck: the key in the composer lights for a moment. */
		enter: boolean;
	}

	// When the marks are missing, the moments from the scene scripts (tools/video/scenes), from each scene's start:
	// dictation.scene types from 4.9 s to 6.1 s and the 'type' scene starts at 3.7 s; Send is tapped at 8.2 s and
	// the 'send' scene starts at 7.6 s; in undo.scene the backspaces go out at 4.5 s and its scene starts at 3.4 s.
	// In site-phrases.scene Phrases opens the list at 0.5 s and its first card is tapped at 2.0 s (`tap`); the main
	// screen says Sending from 2.1 s while the phrase is typed and Send struck, and Ready again at 3.0 s (`sent`).
	const FALLBACK = { typing: 1.2, typed: 2.4, send: 0.6, undo: 1.1, tap: 2.0, sent: 3.0 };
	/**
	 * How long the backspaces take. The firmware sends them as fast as the link allows; the card takes a little longer,
	 * so the red can be seen running back over the words.
	 */
	const UNDO_SECONDS = 0.8;
	/** A saved phrase arrives in one burst as Sending shows: this long after the tap, taking at most PHRASE_SECONDS. */
	const PHRASE_AFTER = 0.1;
	const PHRASE_SECONDS = 0.45;
	/** Enter stays lit this long. */
	const ENTER_SECONDS = 0.3;
	/** After a prompt goes out: the agent is working from this long after, and answers this long after. */
	const WORKING_AFTER = 0.45;
	const ANSWER_AFTER = 1.5;
	/**
	 * A chapter whose scene has not been cut yet (the frames' manifest has no marks for it, so the screen never plays
	 * it) plays on the card's own clock, from this long after the chapter came nearest: about when the scroll settles.
	 */
	const OWN_CLOCK_WAIT = 0.5;

	/** The conversation (#lib/copy.ts), with the typed messages already split into keys. */
	interface Chat {
		text: SiteCopy['chat'];
		dictation: string[];
		mistake: string[];
		phrase: string[];
	}
	const keys = (s: string) => Array.from(s);
	/** Made once: the card reads it every frame. */
	const CHAT: Chat = {
		text: copy.text.chat,
		dictation: keys(copy.text.chat.dictation),
		mistake: keys(copy.text.chat.mistake),
		phrase: keys(copy.text.chat.phrase)
	};

	/** `all` typed in proportion to how far t is from `from` to `to`. */
	function typedBy(all: string[], t: number, from: number, to: number): string {
		if (t >= to) return all.join('');
		if (t < from) return '';
		return all.slice(0, Math.ceil((all.length * (t - from)) / (to - from))).join('');
	}

	/** A prompt sent at `at`, and the agent's side of it by time t: nothing, working, or its answer. */
	function exchange(chat: Chat, key: string, prompt: string, answer: string, t: number, at: number): Message[] {
		const you: Message = { key, who: 'you', text: prompt };
		if (t < at + WORKING_AFTER) return [you];
		const done = t >= at + ANSWER_AFTER;
		return [you, { key: `${key}-agent`, who: 'agent', text: done ? answer : chat.text.working, working: !done }];
	}

	function cardAt(
		chat: Chat,
		act: ComputerAct,
		t: number,
		marks: Record<string, number> | undefined,
		settled: boolean
	): CardState {
		const { dictation, mistake, reply, phrase, phraseReply } = chat.text;
		const mark = (name: keyof typeof FALLBACK) => marks?.[name] ?? FALLBACK[name];
		// With reduced motion every act is at rest, past all of its moments
		if (settled) t = Infinity;
		switch (act) {
			case 'type': {
				const from = mark('typing');
				const to = mark('typed');
				const text = typedBy(chat.dictation, t, from, to);
				return { thread: [], text, gone: '', keys: t >= from && t < to, enter: false };
			}
			case 'send': {
				const at = mark('send');
				if (t < at) return { thread: [], text: dictation, gone: '', keys: false, enter: false };
				const thread = exchange(chat, 'd', dictation, reply, t, at);
				return { thread, text: '', gone: '', keys: false, enter: t < at + ENTER_SECONDS };
			}
			case 'undo': {
				// The exchange from the chapter before stays in the thread
				const at = mark('undo');
				const thread = exchange(chat, 'd', dictation, reply, Infinity, 0);
				if (t < at) return { thread, text: mistake, gone: '', keys: false, enter: false };
				// Backspaces from the end: what they have taken goes red rather than away
				const taken = Math.ceil((chat.mistake.length * (t - at)) / UNDO_SECONDS);
				const left = Math.max(0, chat.mistake.length - taken);
				return {
					thread,
					text: chat.mistake.slice(0, left).join(''),
					gone: chat.mistake.slice(left).join(''),
					keys: left > 0,
					enter: false
				};
			}
			case 'phrases': {
				// A fresh conversation: the list is open on the screen, and the card stays short until the phrase goes out
				const tap = mark('tap');
				const sent = Math.max(mark('sent'), tap);
				if (t >= sent) {
					const thread = exchange(chat, 'p', phrase, phraseReply, t, sent);
					return { thread, text: '', gone: '', keys: false, enter: t < sent + ENTER_SECONDS };
				}
				const from = tap + PHRASE_AFTER;
				const to = Math.min(from + PHRASE_SECONDS, sent);
				const text = typedBy(chat.phrase, t, from, to);
				return { thread: [], text, gone: '', keys: t >= from && t < to, enter: false };
			}
		}
	}

	/** What a state looks like, as a string: the card changes only when this does. */
	function look(c: CardState): string {
		return `${c.text}\u0000${c.gone}\u0000${+c.keys}${+c.enter}${c.thread.map((m) => `${m.key}${m.working ? '…' : ''}`).join(',')}`;
	}

	const ACTS = new Set<string>(CHAPTERS.flatMap((c) => (c.computer ? [c.computer] : [])));
	const isAct = (s: string): s is ComputerAct => ACTS.has(s);
</script>

<script lang="ts">
	import { onMount } from 'svelte';
	import { fade, fly, slide } from 'svelte/transition';
	import { cubicOut } from 'svelte/easing';
	import type { ScreenPlayer } from '#lib/screen/types.ts';
	import { smoothstep } from '#lib/scroll.ts';

	interface Props {
		player: ScreenPlayer | undefined;
		getChapter: () => number;
		reducedMotion: boolean;
	}
	let { player, getChapter, reducedMotion }: Props = $props();

	/** 0–1: how present the card is (opacity, and a little lift). */
	let presence = $state(0);
	let card = $state.raw<CardState>({ thread: [], text: '', gone: '', keys: false, enter: false });

	/** Chapter indexes with a computer act. */
	const acting = CHAPTERS.flatMap((c, i) => (c.computer ? [i] : []));

	let el: HTMLDivElement;

	onMount(() => {
		let raf = 0;
		let last = 0;
		/** The act playing on the card's own clock, and that clock, s. */
		let ownAct: ComputerAct | undefined;
		let ownT = 0;
		let shown = look(card);
		const tick = (now: number) => {
			raf = requestAnimationFrame(tick);
			const dt = last ? Math.min(0.1, Math.max(0, (now - last) / 1000)) : 0;
			last = now;
			const chapter = getChapter();
			// Fully there within a third of a chapter of an acting chapter, gone by half a chapter away
			const nearest = Math.min(...acting.map((i) => Math.abs(chapter - i)));
			const p = 1 - smoothstep(0.3, 0.48, nearest);
			if (Math.abs(p - presence) > 0.002 || (p === 0) !== (presence === 0)) presence = p;
			if (p === 0) {
				ownAct = undefined;
				return;
			}

			// The screen decides which act plays and how far in. Before the player switches scene, the nearest
			// chapter's act waits at its start, unless the screen has no frames for it at all: then the card keeps time.
			const near = CHAPTERS[Math.round(Math.min(CHAPTERS.length - 1, Math.max(0, chapter)))];
			let act: ComputerAct | undefined;
			let t = 0;
			if (player && isAct(player.scene) && (!near.computer || player.scene === near.computer)) {
				act = player.scene;
				t = player.time;
				ownAct = undefined;
			} else {
				act = near.computer;
				const marks = player?.marks ?? {};
				if (act && Object.keys(marks).length && !(act in marks)) {
					if (act !== ownAct) {
						ownAct = act;
						ownT = 0;
					} else ownT += dt;
					t = Math.max(0, ownT - OWN_CLOCK_WAIT);
				} else ownAct = undefined;
			}
			if (!act) return;
			const next = cardAt(CHAT, act, t, player?.marks[act], reducedMotion);
			const key = look(next);
			if (key !== shown) {
				shown = key;
				card = next;
			}
		};
		// Only while the stage is on screen, like the stage's own loop: once the story has scrolled away there is
		// nothing to keep in step, and the page can go idle. The 1px margin makes a stage that only touches the
		// viewport's edge (scrolled to #install, exactly) count as gone; touching counts as intersecting.
		const io = new IntersectionObserver(
			(entries) => {
				const inView = entries[entries.length - 1].isIntersecting;
				if (inView && !raf) {
					last = 0;
					raf = requestAnimationFrame(tick);
				} else if (!inView && raf) {
					cancelAnimationFrame(raf);
					raf = 0;
				}
			},
			{ rootMargin: '-1px 0px' }
		);
		io.observe(el.parentElement ?? el);
		return () => {
			io.disconnect();
			cancelAnimationFrame(raf);
		};
	});

	// A message opens its row (the card grows upward) as it rises into place; with reduced motion it only fades in
	const open = (node: Element) =>
		reducedMotion ? fade(node, { duration: 0 }) : slide(node, { duration: 360, easing: cubicOut });
	const rise = (node: Element) =>
		reducedMotion ? fade(node, { duration: 150 }) : fly(node, { y: 36, duration: 460, easing: cubicOut, opacity: 0 });
</script>

<div
	bind:this={el}
	class="card"
	aria-hidden="true"
	style:opacity={presence}
	style:visibility={presence === 0 ? 'hidden' : null}
	style:--lift="{reducedMotion ? 0 : (1 - presence) * 14}px"
>
	<p class="caption mono">{copy.text.chat.caption}</p>
	<div class="thread">
		{#each card.thread as m (m.key)}
			<div class="row {m.who}" in:open>
				<p class="message {m.who}" class:working={m.working} in:rise>
					{#if m.who === 'agent'}<span class="mark"></span>{/if}{m.text}
				</p>
			</div>
		{/each}
	</div>
	<div class="composer">
		<span class="text" data-placeholder={card.text || card.gone ? null : copy.text.chat.placeholder}>
			{card.text}<span class="caret" class:keys={card.keys || reducedMotion}></span>{#if card.gone}<span
					class="gone">{card.gone}</span
				>{/if}
		</span>
		<!-- Enter: what Send strikes. Ready while there is something to send (struck text is not), lit as it goes. -->
		<span class="enter" class:ready={card.text !== ''} class:struck={card.enter}>
			<svg viewBox="0 0 16 16" width="12" height="12" fill="none" stroke="currentColor" stroke-width="1.6">
				<path d="M12.5 3.5V8A1.5 1.5 0 0 1 11 9.5H3.5M6.5 6.5l-3 3 3 3" stroke-linecap="round" stroke-linejoin="round" />
			</svg>
		</span>
	</div>
</div>

<style>
	/* A small chat window on the paper. It is anchored by its bottom edge, so the composer holds still and the window
	   grows upward as messages arrive. Opaque, so it reads over the device's floor shadow. */
	.card {
		position: absolute;
		z-index: 2;
		display: flex;
		flex-direction: column;
		padding: 10px;
		border: var(--hairline);
		border-radius: 18px;
		background: var(--paper-raised);
		box-shadow:
			0 1px 2px rgb(13 13 12 / 0.04),
			0 12px 32px -12px rgb(13 13 12 / 0.16);
		pointer-events: none;
		transform: translate(-50%, var(--lift));
		/* Portrait first: centred under the device (which spans 15–53% of the height), its lower edge at 59%, above
		   the chapter text. Without messages it just overlaps the device's lower edge; a prompt and its answer take it
		   up over the bottom of the screen at most, never its middle. */
		left: 50%;
		bottom: 41svh;
		width: min(360px, calc(100% - 2 * var(--gutter)));
		font-size: 0.875rem;
		line-height: 1.45;
	}
	/* A short viewport in the portrait layout (a small phone, any phone on its side) leaves the device too small for
	   the card to stay off its screen. The chapter text says the same, so the card goes; landscape brings it back. */
	@media (max-height: 600px) {
		.card {
			display: none;
		}
	}

	.caption {
		padding: 0 4px 8px;
		color: var(--ink-3);
		font-size: 0.6875rem;
		line-height: 1;
	}

	/* One line each on a phone, so the window climbs no higher over the device than it must */
	.thread {
		display: flex;
		flex-direction: column;
		font-size: 0.8125rem;
		line-height: 1.4;
	}
	.row {
		display: flex;
	}
	.row.you {
		justify-content: flex-end;
	}
	.message.you {
		max-width: 100%;
		margin-bottom: 7px;
		padding: 5px 11px 6px;
		border-radius: 14px 14px 4px 14px;
		background: var(--ink);
		color: var(--paper);
	}
	/* The agent answers in plain text, after a dot of the device's emerald. "Working…" is quieter, and its answer
	   takes its place in the same line. */
	.message.agent {
		display: flex;
		align-items: baseline;
		gap: 8px;
		margin: 0 0 8px;
		padding: 0 4px;
		color: var(--ink);
		transition: color 0.3s;
	}
	.message.working {
		color: var(--ink-3);
	}
	.mark {
		flex: none;
		width: 7px;
		height: 7px;
		border-radius: 50%;
		background: var(--device-mint);
	}

	.composer {
		display: flex;
		align-items: center;
		gap: 8px;
		min-height: 38px;
		padding: 7px 7px 7px 12px;
		border-radius: 11px;
		background: var(--paper);
	}
	.text {
		flex: 1;
		min-width: 0;
		overflow-wrap: anywhere;
	}
	/* After the caret, as in a real text field (and past its overhang) */
	.text[data-placeholder]::after {
		content: attr(data-placeholder);
		margin-left: 4px;
		color: var(--ink-3);
	}

	/* It overhangs into the gap before Enter rather than take room: a prompt that just fits does not wrap for it */
	.caret {
		/* Over Undo's red (.gone), which starts where the caret stands */
		position: relative;
		z-index: 1;
		display: inline-block;
		width: 2px;
		height: 1.15em;
		margin: 0 -3px 0 1px;
		vertical-align: -0.2em;
		background: var(--accent-ink);
		animation: blink 1.06s steps(1) infinite;
	}
	.caret.keys {
		animation: none;
	}

	/* Text Undo has backspaced over: still there to read, on the device's red, behind the caret as it runs back */
	.gone {
		border-radius: 3px;
		background: var(--device-red);
		color: var(--ink);
		-webkit-box-decoration-break: clone;
		box-decoration-break: clone;
	}
	@keyframes blink {
		50% {
			opacity: 0;
		}
	}

	/* The Enter key: faint with nothing to send, ready with a prompt, lit in the emerald as Send strikes it */
	.enter {
		flex: none;
		align-self: flex-end;
		display: grid;
		place-items: center;
		width: 24px;
		height: 24px;
		border: var(--hairline);
		border-radius: 7px;
		background: var(--paper-raised);
		color: var(--rule);
		transition:
			color 0.2s,
			background-color 0.2s,
			border-color 0.2s;
	}
	.enter.ready {
		color: var(--ink-2);
	}
	.enter.struck {
		border-color: var(--device-mint);
		background: var(--device-mint);
		color: var(--ink);
		transition: none;
	}

	/* Landscape (the shared layout rule): centred under the device, which sits at 68% across the story's box (centred,
	   at most --story-max wide; #lib/layout.ts), near the bottom. 50% + (68% - 50%) of the box's width. */
	@media (min-width: 900px) and (min-aspect-ratio: 11/10) {
		.card {
			display: flex;
			left: calc(50% + 0.18 * min(100%, var(--story-max)));
			bottom: max(16px, 3.5svh);
			width: min(420px, 32vw);
			font-size: 0.9375rem;
		}
		.thread {
			font-size: inherit;
		}
		.composer {
			min-height: 42px;
			padding: 8px 8px 8px 13px;
		}
		.enter {
			width: 26px;
			height: 26px;
		}
		.message.you {
			max-width: 92%;
			padding: 6px 12px 7px;
			border-radius: 16px 16px 4px 16px;
		}
	}
</style>
