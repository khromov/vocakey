// The scroll position as one number, `chapter` (story.ts): 0 when step 0's centre is at the viewport's centre, 1 when
// step 1's is, fractions in between, clamped to [0, last step].
//
// The step centres are measured on resize (and when the page's size changes), so a scroll only reads scrollY: no
// layout work per frame. Scroll and resize are passive and throttled to one update per animation frame.
//
// The browser keeps the scroll from coming to rest between two steps, where neither step's text shows: the page's CSS
// snaps it to the steps (+page.svelte). snapInStory() looks after that snapping.

export interface ChapterTracker {
	/** The latest value. A plain property, mutated in place, cheap to read every frame (the 3D stage does). */
	readonly chapter: number;
	/** How many steps there are. */
	readonly steps: number;
	/**
	 * Svelte's store contract, so a component can follow the value (`$tracker` or a manual subscribe). `run` is called
	 * at once with the current value, then at most once per animation frame while it changes.
	 */
	subscribe(run: (chapter: number) => void): () => void;
	/** The chapter at a scroll offset, measured now rather than at the next frame. */
	chapterAt(y: number): number;
	/** The scroll offset that puts step `i`'s centre at the viewport's centre. */
	offsetOf(i: number): number;
	/** Measure the steps again, for layout changes the observers cannot see. */
	measure(): void;
	destroy(): void;
}

/** Steps are the elements with a data-step attribute under `root`, in document order. */
export function trackChapter(root: ParentNode = document): ChapterTracker {
	const subscribers = new Set<(chapter: number) => void>();
	/** Each step's centre, in page coordinates (scrollY + viewport offset). */
	let centres: number[] = [];
	let frame = 0;
	let measureNext = true;

	const state = {
		chapter: 0,
		get steps() {
			return centres.length;
		},
		subscribe(run: (chapter: number) => void) {
			subscribers.add(run);
			run(state.chapter);
			return () => subscribers.delete(run);
		},
		chapterAt(y: number) {
			fresh();
			return compute(y);
		},
		offsetOf(i: number) {
			fresh();
			const n = centres.length;
			return n ? centres[Math.min(n - 1, Math.max(0, i))] - innerHeight / 2 : 0;
		},
		measure() {
			measureNext = true;
			schedule();
		},
		destroy() {
			cancelAnimationFrame(frame);
			removeEventListener('scroll', schedule);
			removeEventListener('resize', remeasure);
			observer?.disconnect();
			subscribers.clear();
		}
	};

	function measure() {
		const steps = root.querySelectorAll<HTMLElement>('[data-step]');
		const y = scrollY;
		centres = Array.from(steps, (el) => {
			const r = el.getBoundingClientRect();
			return y + r.top + r.height / 2;
		});
	}

	/** Measures first if a resize has made the last measurement stale. */
	function fresh() {
		if (!measureNext) return;
		measure();
		measureNext = false;
	}

	function compute(y: number): number {
		const n = centres.length;
		if (n === 0) return 0;
		const mid = y + innerHeight / 2;
		if (mid <= centres[0]) return 0;
		for (let i = 0; i < n - 1; i++) {
			const a = centres[i];
			const b = centres[i + 1];
			if (mid < b) return i + (mid - a) / (b - a || 1);
		}
		return n - 1;
	}

	function update() {
		frame = 0;
		fresh();
		const next = compute(scrollY);
		// Sub-pixel scrolls change nothing anyone can see
		if (Math.abs(next - state.chapter) < 1e-4) return;
		state.chapter = next;
		for (const run of subscribers) run(next);
	}

	function schedule() {
		if (!frame) frame = requestAnimationFrame(update);
	}

	function remeasure() {
		measureNext = true;
		schedule();
	}

	addEventListener('scroll', schedule, { passive: true });
	addEventListener('resize', remeasure, { passive: true });
	// Fonts arriving, the mobile URL bar settling and the like change the page's height without a window resize
	const observer = typeof ResizeObserver === 'function' ? new ResizeObserver(remeasure) : undefined;
	observer?.observe(document.body);

	fresh();
	state.chapter = compute(scrollY);
	return state;
}

/** Further than this past the story's end, px, the scroll is in the sections after the story (snapInStory). */
const PAST = 4;
/** How long after the last scroll event the scroll counts as resting, ms. */
const SETTLE_MS = 150;
/** How long after the last resize the layout counts as settled, ms: a rotation can arrive as several resizes. */
const RELAYOUT_MS = 250;
/** The blocks after the story, in document order: the install steps, each callout (Callouts.svelte), the footer. */
const BLOCKS = '#install, #more > *, footer';

/**
 * Where the scroll rests: on a step, or in the sections after the story. There it is the block the reader was on
 * (blockAt) and, should that block be gone, the offset `below` the story's end.
 */
type Place = { step: number } | { below: number; block: Block | null };

/** A block after the story and where it was in the viewport, px. */
interface Block {
	el: Element;
	top: number;
	height: number;
}

/**
 * The story snaps by itself: the page's CSS (+page.svelte) makes the root scroller a mandatory snap container with a
 * snap position at each step's centre, so the browser ends every scroll in the story on a step. That is part of the
 * scroll, not a second one after it: a fling's momentum is aimed at the step when the finger lifts (Chrome, Safari),
 * a mouse wheel's notch or an arrow key goes to the next step, and a slow drag or a trackpad swipe that ends between
 * two steps settles on the nearer one.
 * From the story's end (the install steps' top) an empty snap area (.beyond) runs to the end of the page; any position
 * inside a snap area taller than the viewport is a valid rest (CSS Scroll Snap 1, "Snapping Boxes that Overflow the
 * Scrollport"), so the sections after the story scroll freely, and a fling out of the story ends where its momentum
 * takes it. The area's start is the story's last stop: between the last step and the install steps the scroll settles
 * on one or the other, never with the last step's text half faded over the install steps.
 *
 * What is left to do here:
 *
 * The snapping is switched off (html.unsnapped) once the scroll is past the story's end, and back on when it comes back
 * into the story; and for a link to a place on this page (the header's Install link and its wordmark), from the click
 * until that scroll has come to rest. Snapping on the root scroller has had bugs in WebKit that this keeps out of the
 * sections and out of those jumps. Before Safari 27 a layout change put a scroll that rested inside a tall snap area
 * back to the area's start (https://bugs.webkit.org/show_bug.cgi?id=317067), which would pull a reader of the
 * install steps back to the story's end whenever the page laid out again. And on iOS a smooth programmatic scroll,
 * or a jump to an anchor, could be snapped back to where it started (https://bugs.webkit.org/show_bug.cgi?id=245722,
 * 272079). Switching it is safe in both directions: past the story's end there is nothing left to snap to, and coming
 * back the switch is made as the scroll crosses into the story, before it comes to rest.
 *
 * A resize or a rotation that changes the steps' height keeps the scroll offset but moves everything under it. In the
 * story the browser snaps back to a stop, but not always the one it was on (the old offset can be nearer another, or
 * inside the free area, a valid rest), and in the sections nothing snaps. So the scroll goes back to where it rested
 * before, at each resize and again once the layout has settled: its step, the story's end, or in the sections the
 * block the reader was on, at the same place. As a jump, not a glide: the page moved, not the visitor.
 *
 * A position restored on load needs nothing: SvelteKit puts it back with a scroll, which the browser snaps like any
 * other.
 *
 * Returns a function that stops it.
 */
export function snapInStory(tracker: ChapterTracker): () => void {
	const html = document.documentElement;
	/** Snapping is off: the scroll is past the story's end, or `jumping`. */
	let free = false;
	/** A link on this page has been followed and its scroll has not come to rest yet. */
	let jumping = false;
	let frame = 0;
	let timer = 0;
	/** Where the scroll rests (placeNow); null while it moves. */
	let here: Place | null = null;
	/** From the first step's centre to the last's, px: a resize that changes it has moved the steps. */
	let length = storyLength();
	/** Running while a resize that moved the steps goes on. */
	let relayout = 0;
	/** Where to go back to once the new layout has settled. */
	let restore: Place | null = null;

	function storyLength() {
		return tracker.offsetOf(tracker.steps - 1) - tracker.offsetOf(0);
	}

	/** A step's height: the steps are back to back, so it is the distance between two centres. */
	function span(): number {
		const last = tracker.steps - 1;
		return last > 0 ? tracker.offsetOf(last) - tracker.offsetOf(last - 1) : innerHeight;
	}

	/**
	 * The scroll offset at the story's end, which puts the install steps' top at the viewport's top: where the free area
	 * (.beyond) starts, and where the header's Install link lands.
	 */
	function storyEnd(): number {
		return tracker.offsetOf(tracker.steps - 1) + innerHeight / 2 + span() / 2;
	}

	/** Snapping off past the story's end, on again in the story (not during a jump); in between (a few px) it stays. */
	function check() {
		frame = 0;
		if (tracker.steps === 0) return;
		const y = scrollY;
		const end = storyEnd();
		setFree(y > end + PAST || jumping ? true : y <= end ? false : free);
	}

	function setFree(next: boolean) {
		if (next === free) return;
		free = next;
		html.classList.toggle('unsnapped', free);
	}

	/** The fixed header's height (--header-h), px: the reader's view of the page starts under it. */
	function headerLine(): number {
		return parseFloat(getComputedStyle(html).getPropertyValue('--header-h')) || 0;
	}

	/** The block under the header's bottom edge or, when that edge is over the gap between two, the one after it. */
	function blockAt(): Block | null {
		const line = headerLine();
		for (const el of document.querySelectorAll(BLOCKS)) {
			const r = el.getBoundingClientRect();
			// A visually hidden heading (1px) marks no place
			if (r.height > 1 && r.bottom > line) return { el, top: r.top, height: r.height };
		}
		return null;
	}

	/**
	 * The scroll offset that puts a block back: its top where it was, if it started below the header; else with the
	 * header's edge as far into it, as a share of its height, as before (a rotation can change its height a lot, and
	 * the same number of pixels could then be in the next block). Null if it is gone.
	 */
	function offsetOfBlock(block: Block): number | null {
		if (!block.el.isConnected) return null;
		const r = block.el.getBoundingClientRect();
		if (r.height <= 1) return null;
		const line = headerLine();
		const top = block.top >= line ? block.top : line - ((line - block.top) / block.height) * r.height;
		return scrollY + r.top - top;
	}

	/**
	 * Where the scroll rests now: a step in the story (where snapping has put it), the story's end, or a place in the
	 * sections.
	 */
	function placeNow(): Place | null {
		if (tracker.steps === 0) return null;
		const y = scrollY;
		const end = storyEnd();
		if (y < end - PAST) return { step: Math.round(tracker.chapterAt(y)) };
		if (y <= end + PAST) return { below: 0, block: null };
		return { below: y - end, block: blockAt() };
	}

	/** Scrolls back to `place` in the current layout. */
	function putBack(place: Place) {
		const to =
			'step' in place
				? tracker.offsetOf(place.step)
				: ((place.block && offsetOfBlock(place.block)) ?? storyEnd() + place.below);
		const top = Math.min(Math.max(0, to), html.scrollHeight - innerHeight);
		if (Math.abs(top - scrollY) >= 1) scrollTo({ top, behavior: 'instant' });
	}

	function rest() {
		timer = 0;
		// The steps are still moving under the scroll: the end of the resize looks again
		if (relayout) return;
		here = placeNow();
		if (!jumping) return;
		jumping = false;
		check();
	}

	function onScroll() {
		here = null;
		frame ||= requestAnimationFrame(check);
		clearTimeout(timer);
		timer = window.setTimeout(rest, SETTLE_MS);
	}

	/**
	 * Only a resize that changes the steps' height counts. A phone's toolbar sliding away as the visitor scrolls
	 * resizes the window too, but the steps are sized to the small viewport (svh) and stay put.
	 */
	function onResize() {
		tracker.measure();
		const now = storyLength();
		if (Math.abs(now - length) < 1) return;
		length = now;
		// The first resize of a burst: the scroll events this one causes come after it, so `here` is still where the
		// scroll rested in the old layout
		if (!relayout) restore ??= here;
		// At once, so that no frame shows the wrong place, and again when the layout has settled
		if (restore) putBack(restore);
		clearTimeout(relayout);
		relayout = window.setTimeout(afterResize, RELAYOUT_MS);
	}

	function afterResize() {
		relayout = 0;
		if (restore) putBack(restore);
		restore = null;
		check();
		clearTimeout(timer);
		timer = window.setTimeout(rest, SETTLE_MS);
	}

	/** Any input hands the scroll to the visitor: no resize sends them back, and a jump has ended. */
	function takeOver() {
		restore = null;
		if (!jumping) return;
		jumping = false;
		frame ||= requestAnimationFrame(check);
	}

	/**
	 * A link to this page: the router scrolls to its anchor (or the top), smoothly, after this. Snapping goes off before
	 * it starts. Only a plain click, which the router handles; one that opens a new tab leaves this page alone.
	 */
	function onClick(e: MouseEvent) {
		if (e.button !== 0 || e.metaKey || e.ctrlKey || e.shiftKey || e.altKey) return;
		const a = e.target instanceof Element ? e.target.closest('a[href]') : null;
		if (!(a instanceof HTMLAnchorElement) || (a.target && a.target !== '_self')) return;
		const url = new URL(a.href);
		if (url.origin !== location.origin || url.pathname !== location.pathname) return;
		jumping = true;
		setFree(true);
	}

	const passive = { passive: true } as const;
	addEventListener('scroll', onScroll, passive);
	addEventListener('resize', onResize, passive);
	for (const type of ['wheel', 'keydown', 'touchstart', 'pointerdown'] as const)
		addEventListener(type, takeOver, passive);
	addEventListener('click', onClick, { capture: true, passive: true });
	check();
	rest();

	return () => {
		cancelAnimationFrame(frame);
		clearTimeout(timer);
		clearTimeout(relayout);
		removeEventListener('scroll', onScroll);
		removeEventListener('resize', onResize);
		for (const type of ['wheel', 'keydown', 'touchstart', 'pointerdown'] as const) removeEventListener(type, takeOver);
		removeEventListener('click', onClick, { capture: true });
		html.classList.remove('unsnapped');
	};
}

/** 0 → 0, 1 → 1, eased at both ends; `edge0`/`edge1` bound the ramp. */
export function smoothstep(edge0: number, edge1: number, x: number): number {
	const t = Math.min(1, Math.max(0, (x - edge0) / (edge1 - edge0)));
	return t * t * (3 - 2 * t);
}
