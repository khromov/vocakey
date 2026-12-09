// The scroll position as one number, `chapter` (story.ts): 0 when step 0's centre is at the viewport's centre, 1 when
// step 1's is, fractions in between, clamped to [0, last step].
//
// The step centres are measured on resize (and when the page's size changes), so a scroll only reads scrollY: no
// layout work per frame. Scroll and resize are passive and throttled to one update per animation frame.
//
// snapToSteps() then keeps the scroll from coming to rest between two steps, where neither step's text shows, or
// between the last step and the install steps after the story.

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

/** How long a scrollend must go unfollowed by more scrolling to count, ms (see onScrollEnd). */
const CONFIRM_MS = 90;
/** How long after the last resize the layout counts as settled, ms: a rotation can arrive as several resizes. */
const RELAYOUT_MS = 250;
/** Closer than this to a step's centre, in steps, the scroll is on the step (9px of a 900px step). */
const ON_STEP = 0.01;
/** The blocks after the story, in document order: the install steps, each callout (Callouts.svelte), the footer. */
const BLOCKS = '#install, #more > *, footer';
/** The section after the story: its top is the snap's last stop (the header's Install link lands there too). */
const AFTER_STORY = '#install';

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

export interface SnapOptions {
	/** Read at each snap: smooth scrolling unless the visitor has asked for less motion. */
	reducedMotion: () => boolean;
	/**
	 * How far from a step's centre, in steps, the scroll may rest without a snap. Within it the step's text is fully
	 * shown: copyStyle (+page.svelte) starts fading it at 0.14.
	 */
	tolerance?: number;
	/** Where the browser has no `scrollend` event: how long after the last scroll event the scroll counts as resting, ms. */
	settle?: number;
}

/**
 * When the scroll comes to rest between two steps, where neither step's text is fully shown, it carries on to a step's
 * centre: the nearest one, or after a short nudge (less than half a step since the last rest: a wheel notch, an arrow
 * key, a small swipe) the next one in the nudge's direction. Snapping to the nearest step after a nudge would undo
 * it, and a mouse wheel turned a notch at a time could then never leave a step. A longer move (a page key, a fling)
 * that ends close to a step, its text already shown, still finishes on it: a page key scrolls a little less than a
 * step, and without this each press would leave the scroll further off.
 *
 * The last step has one more stop after it: the install steps' top, where the header's Install link lands, so the
 * last step is not left half scrolled away by a nudge meant to go on, and a nudge back up from there returns to it.
 * Only between the first step and that stop, so it never pulls anyone out of the sections after the story, and never
 * while a finger or a mouse button is down. Its own scroll comes to rest on a step centre, which needs no snap, and
 * any input during it hands the scroll back to the visitor.
 *
 * Two more ways to end up somewhere without scrolling there, both put right at once (no glide: the page moved, not
 * the visitor). A resize or a rotation that changes the steps' height keeps the scroll offset but moves everything
 * under it, so once the layout settles the scroll goes back to where it rested before: its step, or in the sections
 * the block the reader was on, at the same place. And a position restored on load (SvelteKit restores it, as a jump,
 * before the page mounts, so no scroll event says so) gets one look.
 *
 * Returns a function that stops it.
 */
export function snapToSteps(tracker: ChapterTracker, options: SnapOptions): () => void {
	const { reducedMotion, tolerance = 0.14, settle = 150 } = options;
	const native = 'onscrollend' in window;

	let timer = 0;
	let touches = 0;
	let pressed = false;
	/** A rest came while a finger or button was down; it is looked at again on release. */
	let deferred = false;
	/**
	 * Where the visitor's current movement started: the last rest, or where they took over from a snap. A position
	 * restored on load is already in place (smooth scrolling starts after it: base.css), so it is no movement.
	 */
	let anchor = scrollY;
	/** Where the snap in flight is heading, if one is. */
	let target: number | null = null;
	/** Where the scroll rests (placeNow); null while it moves. */
	let here: Place | null = null;
	/**
	 * Where the scroll in flight is heading: a snap's step, or the place a resize goes back to. It stands in for `here`
	 * until a rest or the visitor's input replaces it, so a resize that comes before that rest (a window drag that
	 * pauses for a moment, then goes on) still goes back to it.
	 */
	let pending: Place | null = null;
	/** From the first step's centre to the last's, px: a resize that changes it has moved the steps. */
	let length = storyLength();
	/** Running while a resize that moved the steps goes on: rests wait for its end. */
	let relayout = 0;
	/** Where to go back to once the new layout has settled. */
	let restore: Place | null = null;

	function storyLength() {
		return tracker.offsetOf(tracker.steps - 1) - tracker.offsetOf(0);
	}

	/** How far the scroll at offset `y` is from step `i`'s centre, in steps. Unlike chapterAt, it does not stop at the
	 *  last step, so a scroll down in the sections is far from it. */
	function distance(y: number, i: number): number {
		const at = tracker.offsetOf(i);
		const span = tracker.steps > 1 ? Math.abs(tracker.offsetOf(i > 0 ? i - 1 : 1) - at) : innerHeight;
		return Math.abs(y - at) / (span || 1);
	}

	/** The scroll offset at the story's end, where the sections begin. The steps are back to back, so each is as tall
	 *  as the distance between two centres. */
	function storyEnd(): number {
		const last = tracker.steps - 1;
		const span = last > 0 ? tracker.offsetOf(last) - tracker.offsetOf(last - 1) : innerHeight;
		return tracker.offsetOf(last) + innerHeight / 2 + span / 2;
	}

	/**
	 * The scroll offsets the scroll can be carried on to, in order: each step's centre, then the top of the section
	 * after the story (as its anchor puts it, scroll-margin and all), when there is one below the last step.
	 */
	function stops(): number[] {
		const out = Array.from({ length: tracker.steps }, (_, i) => tracker.offsetOf(i));
		const after = document.querySelector(AFTER_STORY);
		if (after && out.length) {
			const margin = parseFloat(getComputedStyle(after).scrollMarginTop) || 0;
			const at = scrollY + after.getBoundingClientRect().top - margin;
			if (at > out[out.length - 1] + 1) out.push(at);
		}
		return out;
	}

	/**
	 * The place a snap to stop `i` (at offset `top`) heads for: a step, or the stop after the story, kept as its
	 * distance from the story's end, which a new layout keeps (the section follows the story directly).
	 */
	function placeOfStop(i: number, top: number): Place {
		return i < tracker.steps ? { step: i } : { below: top - storyEnd(), block: null };
	}

	/** The fixed header's height (--header-h), px: the reader's view of the page starts under it. */
	function headerLine(): number {
		return parseFloat(getComputedStyle(document.documentElement).getPropertyValue('--header-h')) || 0;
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

	/** The scroll offset that goes back to `place` in the current layout; null if the scroll at `y` is there. */
	function offsetOfPlace(place: Place, y: number): number | null {
		if ('step' in place) return distance(y, place.step) > tolerance ? tracker.offsetOf(place.step) : null;
		return (place.block && offsetOfBlock(place.block)) ?? storyEnd() + place.below;
	}

	/** Where the scroll rests now: the step whose text is fully shown, or a place in the sections; null between. */
	function placeNow(): Place | null {
		if (tracker.steps === 0) return null;
		const y = scrollY;
		const c = tracker.chapterAt(y);
		const step = Math.round(c);
		if (distance(y, step) <= tolerance) return { step };
		return c >= tracker.steps - 1 ? { below: y - storyEnd(), block: blockAt() } : null;
	}

	/**
	 * Which of `at` (stops()) a visitor's rest at `y` should carry on to, after moving `moved` px since the last one;
	 * null to stay.
	 */
	function pick(at: number[], y: number, moved: number): number | null {
		const last = at.length - 1;
		if (last < 1 || y <= at[0] || y >= at[last]) return null;
		let below = 0;
		while (below + 1 < last && at[below + 1] <= y) below++;
		const span = at[below + 1] - at[below];
		const c = below + (y - at[below]) / (span || 1);
		const nearest = Math.round(c);
		// Half a step or more since the last rest: a page key, a fling, the scrollbar. Less is a nudge, and no move at
		// all (the look on load) is neither
		const long = Math.abs(moved) >= span / 2;
		const off = Math.abs(c - nearest);
		if (off <= tolerance) return long && off > ON_STEP ? nearest : null;
		return moved !== 0 && !long ? (moved > 0 ? below + 1 : below) : nearest;
	}

	function rest(instant = false) {
		clearTimeout(timer);
		timer = 0;
		// The steps are still moving under the scroll: the end of the resize looks again
		if (relayout) return;
		if (touches > 0 || pressed) {
			deferred = true;
			return;
		}
		deferred = false;
		const y = scrollY;
		const moved = y - anchor;
		anchor = y;

		/** Where the scroll goes on to, and that place's offset; null to stay. */
		let heading: Place | null = null;
		let to: number | null = null;
		if (restore !== null) {
			// After a resize: back to where the scroll rested before it
			heading = restore;
			restore = null;
			to = offsetOfPlace(heading, y);
			instant = true;
		} else {
			// A snap that arrived needs nothing more; one the visitor's input took over leaves a rest of theirs
			const arrived = target !== null && Math.abs(y - target) < 2;
			target = null;
			const at = stops();
			const stop = arrived ? null : pick(at, y, moved);
			if (stop !== null) {
				to = at[stop];
				heading = placeOfStop(stop, to);
			}
		}

		const top = to === null ? y : Math.min(Math.max(0, to), document.documentElement.scrollHeight - innerHeight);
		if (Math.abs(top - y) < 1) {
			here = placeNow();
			pending = null;
			return;
		}
		target = top;
		pending = heading;
		scrollTo({ top, behavior: instant || reducedMotion() ? 'instant' : 'smooth' });
	}

	function onScroll() {
		here = null;
		clearTimeout(timer);
		// With scrollend the browser says when the scroll (and any fling after it) is over
		timer = native ? 0 : window.setTimeout(rest, settle);
	}

	/**
	 * Believed only if nothing scrolls for a moment after it: WebKit fires scrollend after every step of its animated
	 * keyboard scroll, and snapping on the first would fight the rest of that animation.
	 */
	function onScrollEnd() {
		clearTimeout(timer);
		timer = window.setTimeout(rest, CONFIRM_MS);
	}

	/**
	 * Only a resize that changes the steps' height counts. A phone's toolbar sliding away as the visitor scrolls
	 * resizes the window too, but the steps are sized to the small viewport (svh) and stay put; a snap back to where
	 * that scroll began would fight it.
	 */
	function onResize() {
		tracker.measure();
		const now = storyLength();
		if (Math.abs(now - length) < 1) return;
		length = now;
		// The first resize of a burst: the scroll events this one causes come after it, so `here` is still where the
		// scroll rested in the old layout (or `pending`, where it was heading). A place still waiting from an earlier
		// burst (a finger was down) is kept.
		if (!relayout) restore ??= here ?? pending;
		clearTimeout(timer);
		timer = 0;
		clearTimeout(relayout);
		relayout = window.setTimeout(afterResize, RELAYOUT_MS);
	}

	function afterResize() {
		relayout = 0;
		// The last rest's offset and any snap in flight belong to the old layout
		anchor = scrollY;
		target = null;
		rest();
	}

	/** Any input hands the scroll to the visitor: a snap running stops being one, and no resize sends them back. */
	function takeOver() {
		restore = null;
		pending = null;
		if (target === null) return;
		target = null;
		anchor = scrollY;
	}

	function release() {
		if (touches > 0 || pressed || !deferred) return;
		// A fling may follow the finger; its scroll events cancel this, and its own rest comes after
		clearTimeout(timer);
		timer = window.setTimeout(rest, settle);
	}

	const onTouch = (e: TouchEvent) => {
		touches = e.touches.length;
		if (e.type === 'touchstart') takeOver();
		else release();
	};
	const onPointerDown = (e: PointerEvent) => {
		if (e.pointerType === 'touch') return; // touches are counted above; a scrolling touch cancels its pointer
		pressed = true;
		takeOver();
	};
	const onPointerUp = (e: PointerEvent) => {
		if (e.pointerType === 'touch') return;
		pressed = false;
		release();
	};
	const onBlur = () => {
		touches = 0;
		pressed = false;
		release();
	};

	const passive = { passive: true } as const;
	addEventListener('scroll', onScroll, passive);
	if (native) addEventListener('scrollend', onScrollEnd, passive);
	addEventListener('resize', onResize, passive);
	addEventListener('wheel', takeOver, passive);
	addEventListener('keydown', takeOver, passive);
	addEventListener('touchstart', onTouch, passive);
	addEventListener('touchend', onTouch, passive);
	addEventListener('touchcancel', onTouch, passive);
	addEventListener('pointerdown', onPointerDown, passive);
	addEventListener('pointerup', onPointerUp, passive);
	addEventListener('pointercancel', onPointerUp, passive);
	addEventListener('blur', onBlur);

	// The look at a restored position. Any scroll before it cancels it, and that scroll's own rest looks instead.
	timer = window.setTimeout(() => rest(true), settle);

	return () => {
		clearTimeout(timer);
		clearTimeout(relayout);
		removeEventListener('scroll', onScroll);
		removeEventListener('scrollend', onScrollEnd);
		removeEventListener('resize', onResize);
		removeEventListener('wheel', takeOver);
		removeEventListener('keydown', takeOver);
		removeEventListener('touchstart', onTouch);
		removeEventListener('touchend', onTouch);
		removeEventListener('touchcancel', onTouch);
		removeEventListener('pointerdown', onPointerDown);
		removeEventListener('pointerup', onPointerUp);
		removeEventListener('pointercancel', onPointerUp);
		removeEventListener('blur', onBlur);
	};
}

/** 0 → 0, 1 → 1, eased at both ends; `edge0`/`edge1` bound the ramp. */
export function smoothstep(edge0: number, edge1: number, x: number): number {
	const t = Math.min(1, Math.max(0, (x - edge0) / (edge1 - edge0)));
	return t * t * (3 - 2 * t);
}
