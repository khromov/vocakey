import type { ScreenScene } from '#lib/story.ts';

/**
 * What the device's screen shows. The page creates one, the 3D stage drives it from its animation loop and uploads its
 * canvas as the screen's texture, and the "on your computer" card reads `scene`/`time`/`marks` to keep in step.
 *
 * Playback is time-based, started by the scroll: when the nearest chapter changes, that chapter's scene plays from its
 * start at real speed and holds its last frame. Before `powerOn()` the screen is dark glass.
 *
 * A scene whose frames have not loaded (yet, or after a failure that is being retried) shows its resting frame
 * meanwhile, as with reduced motion, so `scene` follows the scroll even then; it plays once its frames are there.
 * A scene missing from the frames' manifest altogether (written into the story before its take was cut) never plays:
 * its chapter shows the scene of the nearest chapter before it instead, which `scene` then names, and `marks` has
 * nothing for it.
 */
export interface ScreenPlayer {
	/** 736 × 896 (the 368 × 448 panel at 2×): the screen texture's source. */
	readonly canvas: HTMLCanvasElement;
	/** Resolves once the manifest and the first scene's still are loaded: the screen can come on. */
	readonly ready: Promise<void>;
	/**
	 * Switch the screen on. It comes on at once, showing the scroll's scene at rest (for the first chapter, boot's
	 * Ready), as the page's placeholder shows it. The stage calls this before its first frame.
	 */
	powerOn(): void;
	/**
	 * Every animation frame, from the stage's loop. `chapter` is the scroll position (story.ts), `dt` the seconds since
	 * the last call. Returns true when the canvas changed and the texture needs uploading.
	 */
	update(chapter: number, dt: number): boolean;
	/** The scene playing now, and how far into it, in seconds. */
	readonly scene: ScreenScene;
	readonly time: number;
	/**
	 * Named moments in each scene, in seconds from its start, for the computer card:
	 * type: { typing, typed } · send: { send } · undo: { undo } · usb: { plugged } · pair: { connected } ·
	 * phrases: { open, tap, sent } (the list opens; its first card is tapped; Sending gives way to Ready, the phrase sent)
	 * and for the stage: boot: { ready } (the screen says Ready) · talk: { press, release } (the big button goes
	 * down; release is the scene's end, where it rests on Listening with the finger still down).
	 * Empty until `ready`. With reduced motion `time` is the scene's resting moment, past all of its marks.
	 */
	readonly marks: Partial<Record<ScreenScene, Record<string, number>>>;
	/**
	 * One still per scene (its resting frame, 368 × 448), as an image URL, for places that show the screen in 2D ('' for
	 * a scene not cut yet). The same URLs, and the setup screen at 736 × 896 (SETUP_STILL_2X), come from
	 * '#lib/screen/frames.ts' without a player, so prerendered markup can use them.
	 */
	still(scene: ScreenScene): string;
	dispose(): void;
}

export interface ScreenPlayerOptions {
	/** prefers-reduced-motion: no playback, each scene shows its resting frame (with a short cross-fade). */
	reducedMotion: boolean;
}
