<!--
	Under the story: three numbered steps (get the board, install from the browser, scan the setup code). The board's
	button is an affiliate link, which the step says in words, with the shop's plain page under it. The installer
	is esp-web-tools' <esp-web-install-button>, loaded in the browser only, whose click #lib/installer.ts takes: a running
	VocaKey is asked to restart into its bootloader first (UpdateDialog). The talking points follow in Callouts.
-->
<script lang="ts">
	import { onMount } from 'svelte';
	import { stillUrl, SETUP_STILL_2X } from '#lib/screen/frames.ts';
	import FlatDevice from '#lib/components/FlatDevice.svelte';
	import UpdateDialog from '#lib/components/UpdateDialog.svelte';
	import { docHref } from '#lib/docs.ts';
	import { BOARD, BOARD_AFFILIATE } from '#lib/site.ts';
	import { copy, around, lines, LINKED } from '#lib/copy.ts';
	import type * as Installer from '#lib/installer.ts';

	let activate: HTMLButtonElement;
	let installer: typeof Installer | undefined = $state();
	let update: UpdateDialog | undefined = $state();

	onMount(() => {
		// Registers <esp-web-install-button>. Until then the element is inert and only its "activate" slot shows.
		import('esp-web-tools').catch((err) => console.warn('The installer did not load', err));
		import('#lib/installer.ts').then(
			(module) => (installer = module),
			(err) => console.warn('The installer did not load', err)
		);
		// The button's own listener (on its slot, in esp-web-install-button's shadow root) would open ESP Web Tools'
		// dialog on whatever port is picked. This one runs first, on the button itself, and stops it. Until
		// #lib/installer.ts has loaded, ESP Web Tools' own runs. Not Svelte's onclick: that is delegated to the root, so
		// it would run after the slot's.
		const onClick = (event: MouseEvent) => {
			if (!installer) return;
			event.stopPropagation();
			event.preventDefault();
			void connect();
		};
		activate.addEventListener('click', onClick);
		return () => activate.removeEventListener('click', onClick);
	});

	/** The picker, then ESP Web Tools' dialog, or the update dialog first for a running VocaKey. */
	async function connect() {
		if (!installer) return;
		try {
			const port = await installer.pickPort(connect);
			if (!port) return;
			if (!installer.isKeyboard(port) || !update) await installer.openInstallDialog(port);
			else if (installer.canAsk()) await update.start(port);
			else update.buttons();
		} catch (err) {
			// As ESP Web Tools' own connect() reports these
			alert(err instanceof Error ? err.message : String(err));
		}
	}

	const t = $derived(copy.text.install);
	// The board's sentence, cut around its name and then its price, both set apart
	const board = $derived(around(t.board.body, LINKED.board));
	const price = $derived(around(board[2], LINKED.price));
	// Under the button: the shop's page without the affiliate code, cut around its link
	const plain = $derived(around(t.board.plain, LINKED.plain));
	// The pointer to the guide, cut around its name (a link)
	const guide = $derived(around(t.setup.guide, LINKED.guide));
</script>

<svelte:head>
	<!-- Without scripts the installer never loads, so its button would do nothing; the note below says why instead -->
	<noscript><style>.installer esp-web-install-button .cta { display: none; }</style></noscript>
</svelte:head>

<section id="install" class="install" aria-labelledby="install-title">
	<div>
		<header class="intro">
			<h2 id="install-title" class="title display">
				{#each lines(t.title) as line, i (i)}{#if i > 0}<br />{' '}{/if}{line}{/each}
			</h2>
		</header>

		<ol class="steps">
			<li class="step">
				<span class="num display" aria-hidden="true">01</span>
				<div class="content">
					<h3 class="display">{t.board.title}</h3>
					<p>
						{board[0]}<span class="name">{board[1]}</span>{price[0]}<span class="price">{price[1]}</span
						>{price[2]}{' '}{t.board.affiliate}
					</p>
					<!-- rel="sponsored": an affiliate link, as search engines ask it to be marked. Both links to the shop open
					     in a new tab, so the install steps stay where they were -->
					<p class="buy">
						<a class="cta" href={BOARD_AFFILIATE} target="_blank" rel="sponsored noopener">
							<svg viewBox="0 0 24 24" aria-hidden="true" width="18" height="18">
								<path
									d="M5.5 8.5h13l-1 11.5h-11l-1-11.5ZM9 8.5V7a3 3 0 0 1 6 0v1.5"
									fill="none"
									stroke="currentColor"
									stroke-width="2.2"
									stroke-linecap="round"
									stroke-linejoin="round"
								/>
							</svg>
							{t.board.button}
						</a>
					</p>
					<p class="small">{plain[0]}<a href={BOARD} target="_blank" rel="noopener">{plain[1]}</a>{plain[2]}</p>
				</div>
			</li>

			<li class="step">
				<span class="num display" aria-hidden="true">02</span>
				<div class="content">
					<h3 class="display">{t.flash.title}</h3>
					<div class="installer">
						<esp-web-install-button manifest="manifest.json">
							<button slot="activate" type="button" class="cta" bind:this={activate}>
								<svg viewBox="0 0 24 24" aria-hidden="true" width="18" height="18">
									<path
										d="M12 4v11m0 0-4.5-4.5M12 15l4.5-4.5M5 19.5h14"
										fill="none"
										stroke="currentColor"
										stroke-width="2.2"
										stroke-linecap="round"
										stroke-linejoin="round"
									/>
								</svg>
								{t.flash.button}
							</button>
							<p slot="unsupported" class="unavailable">{t.flash.unsupported}</p>
							<p slot="not-allowed" class="unavailable">{t.flash.notAllowed}</p>
						</esp-web-install-button>
						<noscript><p class="unavailable">{t.flash.noScript}</p></noscript>
					</div>
					<!-- No browser named here: where it cannot install, the button shows the "unsupported" note -->
					<p class="small">{t.flash.cable}</p>
					<!-- The installer writes the firmware's parts at their own offsets and never the settings (NVS), unless
					     its "Erase device" box is ticked: then it erases the whole chip first -->
					<p class="small">{t.flash.erase}</p>
					<!-- A running VocaKey is asked to restart into its bootloader (UpdateDialog): its buttons cannot do it,
					     BOOT being talk and PWR Undo while it runs -->
					<p class="small">{t.flash.updating}</p>
				</div>
			</li>

			<li class="step">
				<span class="num display" aria-hidden="true">03</span>
				<div class="content">
					<h3 class="display">{t.setup.title}</h3>
					<p>{t.setup.body}</p>
					<p class="small guide">{guide[0]}<a href={docHref('getting-started')}>{guide[1]}</a>{guide[2]}</p>
				</div>
				<!-- The device as it greets you, its setup screen in the flat drawing the 60 fps callout uses. In the
				     prerendered markup, so it holds its space from the start and shows without scripts -->
				<figure class="still">
					<FlatDevice>
						<img
							src={stillUrl('setup')}
							srcset="{stillUrl('setup')} 368w, {SETUP_STILL_2X} 736w"
							sizes="(min-width: 760px) 230px, 130px"
							width="368"
							height="448"
							alt="The setup screen: a QR code, the Wi-Fi to join, and its password"
							loading="lazy"
							decoding="async"
						/>
					</FlatDevice>
				</figure>
			</li>
		</ol>

	</div>
	{#if installer}<UpdateDialog bind:this={update} {installer} />{/if}
</section>

<style>
	.install {
		position: relative;
		z-index: 1;
		background: var(--paper);
		/* Content at most --section-max wide, centred (like the callouts and the footer); never closer to the edges
		   than the gutter */
		/* Little below: the last step's own padding already ends it, and the next section starts with its rule */
		padding: clamp(96px, 16vh, 180px) max(var(--gutter), calc((100% - var(--section-max)) / 2))
			clamp(40px, 6vh, 80px);
	}

	.title {
		/* Width-matched across the themes, like the chapter headlines, with the same limit on how tall it may grow; the
		   floor scales too, or the wide face would break onto a third line on phones */
		font-size: max(
			calc(var(--display-scale-small) * 2.75rem),
			min(calc(var(--display-scale) * 15.5vw), calc(min(var(--display-scale), 1.1) * 8.5rem))
		);
		text-wrap: balance;
	}

	/* Numbered steps: big numerals, thin rules. No rule under the last: the callouts' rule follows. */
	.steps {
		margin-top: clamp(56px, 9vh, 104px);
	}
	/* Phones: the numeral beside the text; wider: numeral, text and the setup screen in three columns */
	.step {
		display: grid;
		grid-template-columns: 4.25rem minmax(0, 1fr);
		gap: 14px 12px;
		padding: 20px 0 28px;
		border-top: 1px solid var(--ink);
	}
	.num {
		font-size: calc(var(--display-scale-small) * clamp(2.75rem, 9vw, 7.5rem));
		letter-spacing: var(--display-tracking-small);
		line-height: 0.8;
		font-variant-numeric: tabular-nums;
	}
	.content {
		max-width: 34rem;
	}
	.content h3 {
		font-size: calc(var(--display-scale-small) * clamp(1.5rem, 2.2vw, 2rem));
		line-height: 1;
		margin-bottom: 10px;
	}
	.content p {
		color: var(--ink-2);
		text-wrap: pretty;
	}
	.content a {
		color: var(--ink);
		font-weight: 550;
	}
	.content a:hover {
		text-decoration-thickness: 2px;
	}
	.name,
	.price {
		color: var(--ink);
		font-weight: 550;
	}
	.price {
		white-space: nowrap;
	}
	/* The board's name moves to a line of its own rather than break at a hyphen; below 360px it does not fit one */
	@media (min-width: 360px) {
		.name,
		.content a {
			white-space: nowrap;
		}
	}

	/* The install step's button, as a link: the paper on ink of the button, not the ink of the step's links */
	.buy {
		margin: 14px 0 16px;
	}
	.content a.cta {
		color: var(--paper);
		font-weight: 600;
		text-decoration: none;
	}

	.installer {
		margin: 14px 0 16px;
		min-height: 52px;
	}
	/* Until the element is defined it shows all three slots; only the button belongs on the page then */
	esp-web-install-button:not(:defined) [slot='unsupported'],
	esp-web-install-button:not(:defined) [slot='not-allowed'] {
		display: none;
	}
	.cta {
		appearance: none;
		display: inline-flex;
		align-items: center;
		gap: 10px;
		height: 52px;
		padding: 0 26px 0 22px;
		border: 0;
		border-radius: 999px;
		background: var(--ink);
		color: var(--paper);
		font-size: 1rem;
		font-weight: 600;
		letter-spacing: -0.005em;
		cursor: pointer;
		transition:
			transform 0.2s var(--ease-out),
			box-shadow 0.2s var(--ease-out);
	}
	.cta:hover {
		transform: translateY(-1px);
		box-shadow: 0 8px 22px rgb(13 13 12 / 0.18);
	}
	.cta:active {
		transform: translateY(0);
		box-shadow: none;
	}
	.unavailable {
		display: inline-block;
		padding: 13px 18px;
		border: 1px solid var(--ink);
		border-radius: 14px;
		color: var(--ink);
		font-weight: 550;
	}
	.small {
		font-size: 0.875rem;
		line-height: 1.5;
	}
	.small + .small {
		margin-top: 4px;
	}
	.guide {
		margin-top: 12px;
	}

	/* Phones: under the step's text, big enough to make out the code */
	.still {
		grid-column: 2;
		justify-self: start;
		width: 170px;
		margin-top: 6px;
	}


	@media (min-width: 760px) {
		.step {
			grid-template-columns: minmax(0, 3fr) minmax(0, 6fr) minmax(0, 3fr);
			align-items: start;
			gap: 10px 24px;
			padding: 26px 0 40px;
		}
		.content {
			padding-top: 6px;
		}
		.still {
			grid-column: 3;
			justify-self: end;
			width: clamp(220px, 19vw, 300px);
			margin-top: 0;
		}
	}

	@media (prefers-reduced-motion: reduce) {
		.cta,
		.cta:hover {
			transition: none;
			transform: none;
		}
	}
</style>
