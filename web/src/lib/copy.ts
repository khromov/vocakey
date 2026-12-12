// Every visible string on the site, in one place: `copy.text.<section>.<string>`. The copy went through a humanize-and-
// simplify pass by Hemmingway 1.5, triaged (see `text` below). Alt texts and aria labels are not here: they stay in
// their components.
//
// Headlines break their lines with '\n'; the second line takes the display face's accent (Headline.svelte, and the
// callouts' <em>). A string that a component wraps a link or a price into must keep that part word for word: LINKED
// below says which, and a line that loses one fails at import.

import type { ChapterId } from '#lib/story.ts';
import type { DocSlug } from '#lib/docs.ts';

interface Words {
	title: string;
	body: string;
}

export interface SiteCopy {
	meta: {
		/** The browser tab, search results and link previews. */
		title: string;
		/** Search results and link previews. */
		description: string;
		/** The share image's one line, under the hero headline (routes/og/). */
		shareLine: string;
	};
	header: { github: string; docs: string; install: string };
	/** Under the first screen: the story goes on below. */
	scrollHint: string;
	/** Per chapter (story.ts): a headline of two lines at most, and one sentence, two at most. */
	story: Record<ChapterId, { headline: string; body: string }>;
	/**
	 * The "on your computer" card's chat with an agent (ComputerCard.svelte). Each message short enough for one line in
	 * the card at its narrowest (about 270px of text); the typed ones are typed in step with the screen's marks.
	 */
	chat: {
		caption: string;
		/** The empty composer's hint. */
		placeholder: string;
		/** The agent has the prompt but has not answered yet. */
		working: string;
		/** The prompt said in 'talk' (dictation.scene's voice), typed in the 'type' chapter and sent in 'send'. */
		dictation: string;
		/** The agent's answer to it, once sent. */
		reply: string;
		/** The one that 'undo' types and takes back. */
		mistake: string;
		/** The saved phrase the 'phrases' chapter taps, typed and sent in one go. */
		phrase: string;
		/** The agent's answer to the phrase. */
		phraseReply: string;
	};
	install: {
		title: string;
		/**
		 * The board's sentence sets its name and price apart (LINKED.board, LINKED.price); then the button, an affiliate
		 * link, which `affiliate` says in words; then `plain`, the shop's page without the code (LINKED.plain).
		 */
		board: Words & { button: string; affiliate: string; plain: string };
		flash: {
			title: string;
			button: string;
			/** In place of the button: a browser that cannot install, a page not on https, no scripts. */
			unsupported: string;
			notAllowed: string;
			noScript: string;
			cable: string;
			/** The installer's own question before it writes (ESP Web Tools' "Erase device" box), named as it shows it. */
			erase: string;
			updating: string;
		};
		/**
		 * The dialog between the button and ESP Web Tools' own when the port picked is a running VocaKey
		 * (UpdateDialog.svelte): it is asked to restart into its bootloader, and its screen asks the person first, with
		 * Restart and Not now (main/ui/ui_update.h), named as it shows them.
		 */
		update: {
			title: string;
			/** While the request goes out, and for a moment after (it may restart without asking); then once it has left. */
			asking: string;
			restarting: string;
			/** Waiting for the tap, and the two other ways it goes. */
			tap: string;
			unasked: string;
			older: string;
			/** It restarted, and the browser has to be allowed its bootloader: one more pick, after a click. */
			pick: string;
			pickButton: string;
			/** No restart in ANSWER_MS (#lib/installer.ts). */
			timeout: string;
			/** The port would not open, or the write failed; the browser's message follows. */
			failed: string;
			/** A browser that cannot ask it (Chrome on Android, over WebUSB): the buttons instead. */
			noAsk: string;
			cancel: string;
			close: string;
		};
		/** Under the setup step: where every step is spelled out. Links the guide (LINKED.guide). */
		setup: Words & { guide: string };
	};
	/** Over the callouts, after the install steps: there is more below. */
	more: { title: string };
	clearVoice: {
		body: string;
		/** The two panels' labels, each before "ClearVoice". */
		before: string;
		after: string;
	};
	smooth: Words & { play: string; pause: string };
	speech: Words & { cloud: string; local: string; any: string };
	grip: Words & { photoSoon: string };
	devices: Words & { comingSoon: string; suggest: string };
	sponsor: Words & { button: string };
	points: { layouts: Words; openSource: Words };
	/** The docs pages (routes/docs/). The docs themselves are the repository's docs/*.md, as written. */
	docs: {
		/** The docs index's heading, and the sidebar's. */
		title: string;
		/** Under the index's heading; also its description in search results. */
		intro: string;
		/** After each docs page's own name in its tab title ("Hardware · VocaKey docs"); the index's whole title. */
		titleSuffix: string;
		/** Over a doc's list of its sections. */
		onThisPage: string;
		/** The links at the bottom of a doc to the docs before and after it. */
		previous: string;
		next: string;
		/** Per doc: its name in the navigation, and one sentence for the index, search results and link previews. */
		pages: Record<DocSlug, { label: string; description: string }>;
	};
	/** The docs links take their names from docs.pages. */
	footer: { github: string; credit: string };
}

/**
 * Parts of a string that a component turns into a link, or sets apart (the board's name, its price): they must stay in
 * the string word for word.
 */
export const LINKED = {
	board: 'ESP32-S3-Touch-AMOLED-1.8',
	price: '$30',
	plain: 'non-affiliate link',
	github: 'on GitHub',
	taptalk: 'TapTalk Keyboard',
	guide: 'Getting started'
} as const;

/**
 * `text` cut around `part` (one of LINKED), which the component wraps: [before, part, after]. Only the first time it
 * occurs.
 */
export function around(text: string, part: string): [string, string, string] {
	const i = text.indexOf(part);
	if (i < 0) return [text, '', ''];
	return [text.slice(0, i), part, text.slice(i + part.length)];
}

/** A headline's lines ('\n'), for the callouts that set the second in <em>. */
export const lines = (text: string): string[] => text.split('\n');

/** The owner's own lines and the button labels, as written: the simplify pass left them alone. */
const FIXED = {
	hero: 'The open\nvoice keyboard.',
	header: { github: 'GitHub', docs: 'Docs', install: 'Install' },
	installButton: 'Install VocaKey',
	buyButton: 'Buy the board',
	/** The affiliate link said in words, next to the button that is one. */
	affiliate: 'The button is an affiliate link: buying through it supports VocaKey at no extra cost to you.',
	smoothTitle: 'Butter smooth UI.',
	moreTitle: '& that’s\nnot all…',
	suggest: 'Suggest a device',
	sponsorButton: 'Sponsor on GitHub',
	footerGithub: 'GitHub',
	/** Shown on the device's own screen in site-phrases.scene (demo mode's phrase, main/ui/ui_debug.h): as it is there. */
	phrase: 'Run the tests and fix what fails'
} as const;

/**
 * Hemmingway 1.5's humanize-and-simplify takes, triaged: a take that changed a fact, added or overclaimed, came out
 * longer or only reshuffled the words was turned down, and the line stayed as it was; so did the lines it found as
 * simple as they get. The owner chose these over the earlier copy (git history has that).
 */
const text: SiteCopy = {
	meta: {
		title: 'VocaKey: the open voice keyboard',
		description:
			'An open source device you talk to. Hold the button, speak, let go, and your words are typed into any app or AI agent, over USB or Bluetooth.',
		shareLine: 'An open source device you talk to.'
	},
	header: FIXED.header,
	scrollHint: '(Scroll)',
	story: {
		hello: {
			headline: FIXED.hero,
			body: 'An open source device you talk to. Hold the button, say it, let go, and the words land wherever your cursor is.'
		},
		talk: { headline: 'Hold\nto talk.', body: 'Hold the big button or the one on the side and talk.' },
		type: {
			headline: 'Let go.\nIt types.',
			body: 'Your words show up as keystrokes in any app, like you typed them yourself.'
		},
		send: { headline: 'Send it.', body: 'Send presses Enter, so your prompt goes straight to the agent.' },
		undo: { headline: 'Made a\nmistake?', body: 'Undo removes what you just said. Tap it again to remove more.' },
		usb: { headline: 'Plug it in.', body: 'Your computer sees a normal keyboard. No app, no driver.' },
		pair: { headline: 'Or cut\nthe cord.', body: 'Pair it over Bluetooth once, and it reconnects by itself.' },
		phrases: {
			headline: 'Say it\nonce.',
			body: 'Save up to ten phrases on the settings page. On the device, open Phrases and tap one to type and send it.'
		}
	},
	chat: {
		caption: 'On your computer',
		placeholder: 'Talk to your agent…',
		working: 'Working…',
		dictation: 'Fix the login bug and add a test.',
		reply: "Fixed. There's a test for it.",
		mistake: 'Rewrite everything in Rust.',
		phrase: FIXED.phrase,
		phraseReply: 'Two failed. Both pass now.'
	},
	install: {
		title: 'Set it up\nin a minute.',
		board: {
			title: 'Get the board',
			body: 'VocaKey runs on Waveshare’s ESP32-S3-Touch-AMOLED-1.8, V2 board (about $30).',
			button: FIXED.buyButton,
			affiliate: FIXED.affiliate,
			plain: 'Or use a non-affiliate link.'
		},
		flash: {
			title: 'Install it',
			button: FIXED.installButton,
			unsupported: 'Installing needs Chrome or Edge on a computer.',
			notAllowed: 'The install page needs https.',
			noScript: 'Installing needs JavaScript, in Chrome or Edge on a computer.',
			cable: 'You need a USB-C cable that carries data.',
			erase:
				'The installer asks whether to erase the device first. Leave “Erase device” unticked to keep your settings. Tick it to start fresh, and on a board that is new to you: new, second-hand, or one that ran other firmware.',
			updating:
				'Updating? Leave it on and plugged in. Click Install VocaKey, pick it in the list, and tap Restart on its screen when it asks.'
		},
		update: {
			title: 'Update VocaKey',
			asking: 'Asking VocaKey to restart for the update…',
			restarting: 'VocaKey is restarting for the update…',
			tap: 'Tap Restart on VocaKey’s screen.',
			unasked: 'If it’s set to update without asking, it restarts by itself.',
			older:
				'No question on its screen? Its firmware is older. Switch it off (hold PWR until the screen goes dark), then hold BOOT, tap PWR, let go of BOOT, and click Install VocaKey again.',
			pick: 'VocaKey is ready. Click Continue and pick it in the list. Your browser asks for this only once.',
			pickButton: 'Continue',
			timeout: 'VocaKey didn’t restart. It stops asking after 30 seconds. Click Install VocaKey to ask again.',
			failed: 'Couldn’t reach VocaKey. Close any other app that uses it, and try again.',
			noAsk:
				'This browser can’t ask VocaKey to restart for the update. Switch it off (hold PWR until the screen goes dark), then hold BOOT, tap PWR, let go of BOOT, and click Install VocaKey again.',
			cancel: 'Cancel',
			close: 'Close'
		},
		setup: {
			title: 'Scan the code',
			body: 'Scan it with your phone to join its Wi-Fi, then choose your Wi-Fi and add your API key.',
			guide: 'Every step, in more detail: Getting started.'
		}
	},
	more: { title: FIXED.moreTitle },
	clearVoice: {
		body: 'Your dictation is cleaned up on the device before it’s sent to your speech service.',
		before: 'Before',
		after: 'After'
	},
	smooth: {
		title: FIXED.smoothTitle,
		body: 'Every screen runs at 60 frames a second, so lists glide under your thumb the way they do on a phone.',
		play: 'Play',
		pause: 'Pause'
	},
	speech: {
		title: 'Choose who\nlistens.',
		body: 'OpenAI by default. Or a server on your own network, so your voice stays at home.',
		cloud: 'In the cloud',
		local: 'On your own network',
		any: 'Any OpenAI-compatible transcription API'
	},
	grip: {
		title: 'Accessorize.',
		body: 'A 3D-printed grip to hold while you talk.',
		photoSoon: '(Photo soon)'
	},
	devices: {
		title: 'More devices\nsoon.',
		body: 'VocaKey is coming to other boards. Tell us which one you’d like next.',
		comingSoon: 'Coming soon',
		suggest: FIXED.suggest
	},
	sponsor: {
		title: 'Keep it\ngoing.',
		body: 'The software is free. Sponsoring pays for the time it takes.',
		button: FIXED.sponsorButton
	},
	points: {
		layouts: { title: 'Your keyboard layout', body: 'Fourteen layouts. Accents and symbols come out right.' },
		openSource: { title: 'Open source', body: 'Everything’s on GitHub. Change whatever you like.' }
	},
	docs: {
		title: 'Docs',
		intro: 'How to set it up and use it, and how it works inside.',
		titleSuffix: 'VocaKey docs',
		onThisPage: 'On this page',
		previous: 'Previous',
		next: 'Next',
		pages: {
			'getting-started': {
				label: 'Getting started',
				description: 'From a new board to your first dictation: install, set up, connect, and talk.'
			},
			hardware: {
				label: 'Hardware',
				description: 'The board, its pin map, which code drives which chip, the boot order, and reflashing.'
			},
			security: {
				label: 'Security',
				description: 'Where your API key is kept, who can read it, and the threat model, stated plainly.'
			},
			'custom-endpoints': {
				label: 'Custom endpoints',
				description: 'How to use another speech service or a server of your own, and the exact request VocaKey sends.'
			}
		}
	},
	footer: {
		github: FIXED.footerGithub,
		credit: 'Based on TapTalk Keyboard by João Ferreira'
	}
};

// A line that lost a part a component links (or prices) would drop the link without a word: fail here instead
for (const [line, part] of [
	[text.install.board.body, LINKED.board],
	[text.install.board.body, LINKED.price],
	[text.install.board.plain, LINKED.plain],
	[text.points.openSource.body, LINKED.github],
	[text.install.setup.guide, LINKED.guide],
	[text.footer.credit, LINKED.taptalk]
] as const) {
	if (!line.includes(part)) throw new Error(`copy.ts: "${line}" lost "${part}"`);
}

/** The site's words: `copy.text.<section>.<string>`. */
export const copy = { text } as const;
