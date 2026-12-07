// The scroll story, one entry per chapter. The page lays out one step per chapter; the 3D stage and the device's
// screen read the same list, so what a chapter's screen shows and what happens around the device stay together. Its
// words (headline and body) live in copy.svelte.ts and its poses in stage/poses.ts, both keyed by chapter id.
//
// Scroll position is a single number, `chapter`: 0 when the first step is centred in the viewport, 1 when the second
// is, and so on up to CHAPTERS.length - 1. Fractions are in between. (See scroll.ts.)

/** What the device's screen plays (screen/player.ts). Each is cut from a real capture of the firmware (tools/video). */
export type ScreenScene =
	| 'boot' // dark glass, then Starting → Connecting → Ready                            site-boot.scene
	| 'talk' // Ready → the big button pressed → Listening, the wave following a voice    dictation.scene 0–3.7 s
	| 'type' // Transcribing → Typing → Ready, "Send or undo" (Undo and Send lit)        dictation.scene 3.7–7.0 s
	| 'send' // "Send or undo" → Send tapped → Sending → Ready                            dictation.scene 7.6–10.6 s
	| 'undo' // "Send or undo" → Undo tapped → Ready                                      undo.scene 3.4–6.6 s
	| 'usb' //  "No computer connected" → a cable goes in → "USB keyboard"                site-usb.scene
	| 'pair' // Settings → Bluetooth, "Ready to pair" → "Connected"                        site-pair.scene
	| 'phrases' // Phrases → its list → the first card tapped → Sending → Ready            site-phrases.scene
	| 'setup'; // the setup screen and its QR code (a still; the install steps)          site-setup.scene

/**
 * What the agent chat on the "on your computer" card does during a chapter. Each is played by the screen scene of the
 * same name, in step with it.
 */
export type ComputerAct = 'type' | 'send' | 'undo' | 'phrases';

export type ChapterId = 'hello' | 'talk' | 'type' | 'send' | 'undo' | 'usb' | 'pair' | 'phrases';

export interface Chapter {
	id: ChapterId;
	screen: ScreenScene;
	computer?: ComputerAct;
	/** A USB-C cable plugged into the device's right edge. */
	cable?: boolean;
	/** Bluetooth: rings going out from the device. */
	rings?: boolean;
	/** The BOOT key on the right edge is held down during the chapter. */
	bootKey?: boolean;
}

export const CHAPTERS: Chapter[] = [
	{
		id: 'hello',
		screen: 'boot'
	},
	{
		id: 'talk',
		screen: 'talk',
		bootKey: true
	},
	{
		id: 'type',
		screen: 'type',
		computer: 'type'
	},
	{
		id: 'send',
		screen: 'send',
		computer: 'send'
	},
	{
		id: 'undo',
		screen: 'undo',
		computer: 'undo'
	},
	{
		id: 'usb',
		screen: 'usb',
		cable: true
	},
	{
		id: 'pair',
		screen: 'pair',
		rings: true
	},
	{
		id: 'phrases',
		screen: 'phrases',
		computer: 'phrases'
	}
];
