// Every visible string on the site, in two complete sets: `simple`, the copy after a humanize-and-simplify pass by
// Hemmingway 1.5 (the default, and what the server and the prerender render), and `original`, the copy before it.
// `copy.text` is the active set; components and the page read their words through it, so switching sets (the dev-only
// CopyToggle) re-renders them live. Alt texts and aria labels are not here: they stay in their components.
//
// Headlines break their lines with '\n'; the second line takes the display face's accent (Headline.svelte, and the
// callouts' <em>). A string that a component wraps a link or a price into must keep that part word for word: LINKED
// below says which, and a set that loses one fails at import.

import type { ChapterId } from '#lib/story.ts';

export type CopySetName = 'simple' | 'original';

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
	header: { github: string; install: string };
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
		board: Words;
		flash: {
			title: string;
			button: string;
			/** In place of the button: a browser that cannot install, a page not on https, no scripts. */
			unsupported: string;
			notAllowed: string;
			noScript: string;
			cable: string;
			updating: string;
		};
		setup: Words;
	};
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
	footer: { github: string; hardware: string; security: string; endpoints: string; credit: string };
}

/** Parts of a string that a component turns into a link or a price: kept word for word in every set. */
export const LINKED = {
	board: 'ESP32-S3-Touch-AMOLED-1.8',
	price: '$30',
	github: 'on GitHub',
	taptalk: 'TapTalk Keyboard'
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

/** The owner's own lines and the button labels: the same in both sets. */
const FIXED = {
	hero: 'The open\nvoice keyboard.',
	header: { github: 'GitHub', install: 'Install' },
	installButton: 'Install VocaKey',
	smoothTitle: 'Butter smooth UI.',
	suggest: 'Suggest a device',
	sponsorButton: 'Sponsor on GitHub',
	footerGithub: 'GitHub',
	/** Shown on the device's own screen in site-phrases.scene (demo mode's phrase, main/ui/ui_debug.h): as it is there. */
	phrase: 'Run the tests and fix what fails'
} as const;

const original: SiteCopy = {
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
		talk: { headline: 'Hold\nto talk.', body: 'Hold the big button, or the one on the side, then just talk.' },
		type: {
			headline: 'Let go.\nIt types.',
			body: 'Your words arrive as keystrokes, in any app, as if you had typed them yourself.'
		},
		send: { headline: 'Send it.', body: 'Send presses Enter, so your prompt goes straight to the agent.' },
		undo: { headline: 'Made a\nmistake?', body: 'Undo deletes what you just said. Tap again to go further back.' },
		usb: { headline: 'Plug it in.', body: 'Your computer sees an ordinary keyboard. No app, no driver.' },
		pair: { headline: 'Or cut\nthe cord.', body: 'Pair it over Bluetooth once, and it reconnects by itself.' },
		phrases: {
			headline: 'Say it\nonce.',
			body: 'Save up to ten phrases on the settings page. Open Phrases on the device, tap one, and it’s typed and sent.'
		}
	},
	chat: {
		caption: 'On your computer',
		placeholder: 'Talk to your agent…',
		working: 'Working…',
		dictation: 'Fix the login bug and add a test for it.',
		reply: 'Fixed. A test now covers it.',
		mistake: 'Rewrite the whole thing in Rust.',
		phrase: FIXED.phrase,
		phraseReply: 'Two were failing. Both pass now.'
	},
	install: {
		title: 'Set it up\nin a minute.',
		board: {
			title: 'Get the board',
			// Waveshare lists it at $27.99 to $29.99
			body: 'VocaKey runs on Waveshare’s ESP32-S3-Touch-AMOLED-1.8, V2 board (about $30).'
		},
		flash: {
			title: 'Install it',
			button: FIXED.installButton,
			unsupported: 'Installing needs Chrome or Edge on a computer.',
			notAllowed: 'Installing needs this page over https.',
			noScript: 'Installing needs JavaScript, in Chrome or Edge on a computer.',
			cable: 'You need a USB-C cable that carries data.',
			updating:
				'Updating? Switch it off (hold PWR until the screen goes dark), then hold BOOT, tap PWR, let go of BOOT, and install.'
		},
		setup: {
			title: 'Scan the code',
			body: 'Scan it with your phone to join its Wi-Fi, then choose your Wi-Fi and add your API key.'
		}
	},
	clearVoice: {
		body: "Every dictation is cleaned up on the device before it's sent, so your speech service hears you loud and clear.",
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
		body: 'A 3D-printed grip makes it nicer to hold while you talk.',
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
		// keymap_layouts[] in components/core/keymap.c
		layouts: { title: 'Your keyboard layout', body: 'Fourteen layouts, so accents and symbols come out right.' },
		openSource: { title: 'Open source', body: 'All of it is on GitHub. Change what you like.' }
	},
	footer: {
		github: FIXED.footerGithub,
		hardware: 'Hardware',
		security: 'Security',
		endpoints: 'Custom endpoints',
		credit: 'Based on TapTalk Keyboard by João Ferreira'
	}
};

/**
 * Hemmingway 1.5's humanize-and-simplify takes, triaged: a take that changed a fact, added or overclaimed, came out
 * longer or only reshuffled the words was turned down, and its line is the original's. Where it answered that a line
 * was already as simple as it gets, the line is the original's too.
 */
const simple: SiteCopy = {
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
			body: 'VocaKey runs on Waveshare’s ESP32-S3-Touch-AMOLED-1.8, V2 board (about $30).'
		},
		flash: {
			title: 'Install it',
			button: FIXED.installButton,
			unsupported: 'Installing needs Chrome or Edge on a computer.',
			notAllowed: 'The install page needs https.',
			noScript: 'Installing needs JavaScript, in Chrome or Edge on a computer.',
			cable: 'You need a USB-C cable that carries data.',
			updating:
				'Updating? Switch it off (hold PWR until the screen goes dark), then hold BOOT, tap PWR, let go of BOOT, and install.'
		},
		setup: {
			title: 'Scan the code',
			body: 'Scan it with your phone to join its Wi-Fi, then choose your Wi-Fi and add your API key.'
		}
	},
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
	footer: {
		github: FIXED.footerGithub,
		hardware: 'Hardware',
		security: 'Security',
		endpoints: 'Custom endpoints',
		credit: 'Based on TapTalk Keyboard by João Ferreira'
	}
};

export const COPY: Record<CopySetName, SiteCopy> = { simple, original };

// A set that lost a part a component links (or prices) would drop the link without a word: fail here instead
for (const [name, set] of Object.entries(COPY)) {
	const need: [string, string][] = [
		[set.install.board.body, LINKED.board],
		[set.install.board.body, LINKED.price],
		[set.points.openSource.body, LINKED.github],
		[set.footer.credit, LINKED.taptalk]
	];
	for (const [text, part] of need) {
		if (!text.includes(part)) throw new Error(`copy.svelte.ts: the ${name} set's "${text}" lost "${part}"`);
	}
}

class ActiveCopy {
	/** Which set the page shows: `simple` unless the dev-only toggle says otherwise. */
	set = $state<CopySetName>('simple');
	/** The active set's strings. */
	get text(): SiteCopy {
		return COPY[this.set];
	}
}

/** The active copy: `copy.text.<section>.<string>`, and `copy.set` to switch sets. */
export const copy = new ActiveCopy();
