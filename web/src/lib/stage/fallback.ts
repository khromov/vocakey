// Without WebGL: the player's canvas goes into the flat CSS device as its screen, and is still played by the scroll.
// Like the 3D stage's loop, it runs only while the device is on screen and the tab is visible.
import type { ScreenPlayer } from '#lib/screen/types.ts';

/** Puts `player.canvas` in `slot`, switches it on and drives it while it can be seen. Returns the stop function. */
export function runFallback(
	slot: HTMLElement,
	player: ScreenPlayer,
	getChapter: () => number,
	reducedMotion: boolean
): () => void {
	slot.appendChild(player.canvas);
	let raf = 0;
	let last = 0;
	let inView = true;
	let pageVisible = !document.hidden;
	let stopped = false;
	// No spin to wait for: a moment's dark screen with motion, none without.
	const delay = reducedMotion ? 0 : 400;
	player.ready
		.catch(() => undefined)
		.then(() => setTimeout(() => !stopped && player.powerOn(), delay));
	const frame = (now: number): void => {
		raf = requestAnimationFrame(frame);
		const dt = Math.min(Math.max((now - last) / 1000, 0), 0.1);
		last = now;
		const chapter = getChapter();
		player.update(Number.isFinite(chapter) ? chapter : 0, dt);
	};
	const schedule = (): void => {
		const run = !stopped && inView && pageVisible;
		if (run && !raf) {
			last = performance.now();
			raf = requestAnimationFrame(frame);
		} else if (!run && raf) {
			cancelAnimationFrame(raf);
			raf = 0;
		}
	};
	// -1px: an edge that only touches the viewport (the story's bottom at y=0 after a jump to #install) is not seen
	const io = new IntersectionObserver(
		(entries) => {
			inView = entries[entries.length - 1].isIntersecting;
			schedule();
		},
		{ rootMargin: '-1px 0px' }
	);
	io.observe(slot);
	const onVisibility = (): void => {
		pageVisible = !document.hidden;
		schedule();
	};
	document.addEventListener('visibilitychange', onVisibility);
	schedule();
	return () => {
		stopped = true;
		cancelAnimationFrame(raf);
		raf = 0;
		io.disconnect();
		document.removeEventListener('visibilitychange', onVisibility);
		player.canvas.remove();
	};
}
