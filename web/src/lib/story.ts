// The scroll story, one entry per chapter. The page lays out one step per chapter; the 3D stage and the device's
// screen read the same list, so a chapter's words, what its screen shows and what happens around the device stay
// together. Poses live in stage/poses.ts, keyed by chapter id.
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

export interface Chapter {
	id: string;
	/** Two lines at most; '\n' breaks the line. */
	headline: string;
	/** One sentence, two at most. */
	body: string;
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
		headline: 'The open\nvoice keyboard.',
		body: 'An open source device you talk to. Hold the button, say it, let go, and the words land wherever your cursor is.',
		screen: 'boot'
	},
	{
		id: 'talk',
		headline: 'Hold\nto talk.',
		body: 'Press the big button, or the one on the side, and just say it.',
		screen: 'talk',
		bootKey: true
	},
	{
		id: 'type',
		headline: 'Let go.\nIt types.',
		body: 'Your words arrive as keystrokes, in any app, as if you had typed them yourself.',
		screen: 'type',
		computer: 'type'
	},
	{
		id: 'send',
		headline: 'Send it.',
		body: 'Send presses Enter, so your prompt goes straight to the agent.',
		screen: 'send',
		computer: 'send'
	},
	{
		id: 'undo',
		headline: 'Made a\nmistake?',
		body: 'Undo deletes what it just typed. Tap again to go further back.',
		screen: 'undo',
		computer: 'undo'
	},
	{
		id: 'usb',
		headline: 'Plug it in.',
		body: 'Your computer sees an ordinary keyboard. No app, no driver.',
		screen: 'usb',
		cable: true
	},
	{
		id: 'pair',
		headline: 'Or cut\nthe cord.',
		body: 'Pair it over Bluetooth once, and it reconnects by itself.',
		screen: 'pair',
		rings: true
	},
	{
		id: 'phrases',
		headline: 'Say it\nonce.',
		body: 'Save up to ten phrases on the settings page. Open Phrases on the device, tap one, and it’s typed and sent.',
		screen: 'phrases',
		computer: 'phrases'
	}
];

// The card's conversation with an agent. Each short enough for one line in the card, at its narrowest too (about
// 270px of text), and the typed ones to type in step with the screen's marks.

/** The prompt said in 'talk' (dictation.scene's voice), typed in the 'type' chapter and sent in 'send'. */
export const DICTATION = 'Fix the login bug and add a test for it.';
/** The agent's answer to it, once sent. */
export const REPLY = 'Fixed. A test now covers it.';
/** The one that 'undo' types and takes back. */
export const MISTAKE = 'Rewrite the whole thing in Rust.';
/**
 * The saved phrase the 'phrases' chapter taps, typed and sent in one go, and the agent's answer to it. As demo mode
 * has it (main/ui/ui_debug.h), since site-phrases.scene shows its card on the screen.
 */
export const PHRASE = 'Run the tests and fix what fails';
export const PHRASE_REPLY = 'Two were failing. Both pass now.';
