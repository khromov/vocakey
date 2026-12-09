<!--
	Between the install button and ESP Web Tools' dialog, when the port picked is a running VocaKey: it is asked to restart
	into its bootloader, and the person taps Restart on its screen. Then the bootloader's port goes to ESP Web Tools,
	by itself if the browser may already use it, after one more pick if not (#lib/installer.ts). InstallSection calls
	start() with the keyboard's port.
-->
<script lang="ts">
	import { copy } from '#lib/copy.ts';
	import type * as Installer from '#lib/installer.ts';

	let { installer }: { installer: typeof Installer } = $props();

	type Step = 'asking' | 'tap' | 'restarting' | 'pick' | 'timeout' | 'failed';
	/**
	 * Set to update without asking, VocaKey leaves about a second after the request, without a question on its screen:
	 * "Tap Restart" shows only if it is still there after this.
	 */
	const GRACE_MS = 2000;
	let step = $state<Step>('asking');
	let reason = $state('');
	let dialog: HTMLDialogElement;
	let run: AbortController | undefined;

	const t = $derived(copy.text.install.update);

	export async function start(keyboard: SerialPort): Promise<void> {
		run?.abort();
		const current = (run = new AbortController());
		step = 'asking';
		if (!dialog.open) dialog.showModal();
		try {
			await installer.askToRestart(keyboard);
			if (current.signal.aborted) return;
			const grace = setTimeout(() => {
				if (step === 'asking') step = 'tap';
			}, GRACE_MS);
			let port: SerialPort | null;
			try {
				port = await installer.waitForBootloader(keyboard, installer.ANSWER_MS, current.signal, () => {
					clearTimeout(grace);
					step = 'restarting';
				});
			} finally {
				clearTimeout(grace);
			}
			if (port) await install(port);
			else step = 'pick';
		} catch (err) {
			if (current.signal.aborted) return;
			if (err instanceof DOMException && err.name === 'TimeoutError') {
				step = 'timeout';
			} else {
				fail(err);
			}
		}
	}

	async function pick() {
		let port: SerialPort;
		try {
			port = await installer.pickBootloader();
		} catch (err) {
			// The picker closed without a pick: Continue is still there
			if (!(err instanceof DOMException && err.name === 'NotFoundError')) fail(err);
			return;
		}
		await install(port);
	}

	/** ESP Web Tools' dialog takes over from here: this one closes first, or it would sit on top. */
	async function install(port: SerialPort) {
		close();
		try {
			await installer.openInstallDialog(port);
		} catch (err) {
			fail(err);
			dialog.showModal();
		}
	}

	function fail(err: unknown) {
		reason = err instanceof Error ? err.message : String(err);
		step = 'failed';
	}

	function close() {
		run?.abort();
		if (dialog.open) dialog.close();
	}
</script>

<dialog bind:this={dialog} class="update" aria-labelledby="update-title" onclose={() => run?.abort()}>
	<h2 id="update-title" class="display">{t.title}</h2>
	<div class="body" aria-live="polite">
		{#if step === 'asking'}
			<p>{t.asking}</p>
		{:else if step === 'restarting'}
			<p>{t.restarting}</p>
		{:else if step === 'tap'}
			<p class="lead">{t.tap}</p>
			<p class="small">{t.unasked}</p>
			<p class="small">{t.older}</p>
		{:else if step === 'pick'}
			<p class="lead">{t.pick}</p>
		{:else if step === 'timeout'}
			<p class="lead">{t.timeout}</p>
			<p class="small">{t.older}</p>
		{:else}
			<p class="lead">{t.failed}</p>
			<p class="small reason">{reason}</p>
		{/if}
	</div>
	<div class="actions">
		{#if step === 'pick'}
			<button type="button" class="primary" onclick={pick}>{t.pickButton}</button>
		{/if}
		<button type="button" class="secondary" onclick={close}>
			{step === 'timeout' || step === 'failed' ? t.close : t.cancel}
		</button>
	</div>
</dialog>

<style>
	.update {
		width: min(440px, calc(100vw - 32px));
		padding: 28px 28px 22px;
		border: 0;
		border-radius: 20px;
		background: var(--paper-raised);
		color: var(--ink);
		box-shadow: 0 24px 60px rgb(13 13 12 / 0.22);
	}
	.update::backdrop {
		background: rgb(13 13 12 / 0.4);
	}
	h2 {
		font-size: 1.75rem;
		line-height: 1.1;
	}
	.body {
		margin-top: 14px;
		min-height: 3.5em;
	}
	.lead {
		font-size: 1.0625rem;
		font-weight: 550;
		line-height: 1.45;
	}
	.small {
		margin-top: 8px;
		color: var(--ink-2);
		font-size: 0.875rem;
		line-height: 1.5;
	}
	.reason {
		font-family: var(--font-mono);
		font-size: 0.8125rem;
		overflow-wrap: anywhere;
	}
	.actions {
		display: flex;
		flex-wrap: wrap;
		justify-content: flex-end;
		gap: 10px;
		margin-top: 22px;
	}
	button {
		appearance: none;
		height: 44px;
		padding: 0 20px;
		border-radius: 999px;
		font: inherit;
		font-size: 0.9375rem;
		font-weight: 600;
		cursor: pointer;
	}
	.primary {
		border: 0;
		background: var(--ink);
		color: var(--paper);
	}
	.secondary {
		border: 1px solid var(--rule);
		background: transparent;
		color: var(--ink);
	}
	.secondary:hover {
		border-color: var(--ink-3);
	}
</style>
