// How the install button starts an install. On its own, ESP Web Tools' button opens its dialog on whatever port is
// picked (esp-web-tools/dist/connect.js), and on a running VocaKey that fails with "Failed to initialize": the port is
// the keyboard's console, and the only thing it takes is a request to restart into the ROM bootloader
// (components/core/include/core/updreq.h). So InstallSection takes the button's click. The keyboard is asked to restart
// (UpdateDialog.svelte), as tools/update_mode.py asks it, and the bootloader's port then goes to ESP Web Tools' dialog.
// Any other port goes there at once, as before. Browser only: InstallSection loads this in onMount.

import { requestSerialPort } from 'esp-web-tools/dist/util/serial.js';

const ESPRESSIF = 0x303a;
/** USB-Serial-JTAG: the ROM bootloader (or a bring-up build's console), which ESP Web Tools installs through. */
const BOOTLOADER = 0x1001;
/**
 * A shipping build's keyboard (s_desc_device in main/hid_kbd.c). Any TinyUSB composite device can have these ids, and
 * Web Serial does not give the product name that tools/update_mode.py checks; another device takes the line as text.
 */
const KEYBOARD = 0x4004;

/** The request, led by a line ending so that it is a line of its own, as tools/update_mode.py sends it. */
const REQUEST = new TextEncoder().encode('\nvocakey update\n');

const MANIFEST = 'manifest.json';

/** The device takes back its question after 30 s (UPD_TIMEOUT_MS, main/ui/ui_update.h): a little longer than that. */
export const ANSWER_MS = 40_000;

const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));

function is(port: SerialPort, productId: number): boolean {
	const info = port.getInfo();
	return info.usbVendorId === ESPRESSIF && info.usbProductId === productId;
}

export const isBootloader = (port: SerialPort) => is(port, BOOTLOADER);

/** A running VocaKey: its keyboard's console. */
export const isKeyboard = (port: SerialPort) => is(port, KEYBOARD);

/**
 * Whether this browser can ask it to restart. Asking needs Web Serial itself, which says when ports come and go. Chrome
 * on Android installs over WebUSB instead (ESP Web Tools' fallback), which does not: there the buttons do it.
 */
export const canAsk = () => 'serial' in navigator && !/Android/.test(navigator.userAgent);

/**
 * The browser's port picker, as ESP Web Tools' button opens it. If nothing is picked, ESP Web Tools' "no port picked"
 * help opens, whose Try again calls `retry`.
 */
export async function pickPort(retry: () => void): Promise<SerialPort | undefined> {
	try {
		return await requestSerialPort();
	} catch (err) {
		if (err instanceof Error && err.name === 'NotFoundError') {
			const { openNoPortPickedDialog } = await import('esp-web-tools/dist/no-port-picked/index.js');
			void openNoPortPickedDialog(retry);
			return undefined;
		}
		throw err;
	}
}

/** ESP Web Tools' install dialog on a port, opened as its own connect() opens it. */
export async function openInstallDialog(port: SerialPort): Promise<void> {
	await import('esp-web-tools/dist/install-dialog.js');
	await port.open({ baudRate: 115200, bufferSize: 8192 });
	const dialog = document.createElement('ewt-install-dialog');
	dialog.port = port;
	dialog.manifestPath = MANIFEST;
	dialog.addEventListener('closed', () => void port.close().catch(() => {}), { once: true });
	document.body.appendChild(dialog);
}

/**
 * Sends the request on the keyboard's console. A write is done once the browser has the bytes, not once they are sent,
 * and closing the port throws away what is unsent: so the bytes get a moment to go out before the close, as
 * update_mode.py gives them. And no more than a second in all: firmware from before the request never reads its
 * console, and once the console's buffer is full a write waits forever. What is left then is dropped.
 */
export async function askToRestart(keyboard: SerialPort): Promise<void> {
	await keyboard.open({ baudRate: 115200 });
	try {
		const writer = keyboard.writable!.getWriter();
		try {
			const sent = await Promise.race([
				writer.write(REQUEST).then(() => sleep(300).then(() => true)),
				sleep(1000).then(() => false)
			]);
			if (!sent) await writer.abort().catch(() => {});
		} finally {
			writer.releaseLock();
		}
	} finally {
		await keyboard.close().catch(() => {});
	}
}

/**
 * Waits for the keyboard to restart into its bootloader. Start it before asking: set to update without asking, the
 * device may be gone as soon as the request is in. Resolves with the bootloader's port if this page may already use it:
 * the browser remembers a port it was once allowed, and reports it as it comes. Only a bootloader that comes after the
 * keyboard has left counts, not another board's. Resolves with null once the keyboard has left and no such port came:
 * picking it then needs a click (pickBootloader). Rejects with a TimeoutError after `ms` if the keyboard never left,
 * or with the signal's reason. `onLeave` is called as the keyboard leaves.
 */
export function waitForBootloader(
	keyboard: SerialPort,
	ms: number,
	signal: AbortSignal,
	onLeave?: () => void
): Promise<SerialPort | null> {
	return new Promise((resolve, reject) => {
		let gone: ReturnType<typeof setTimeout> | undefined;
		const onConnect = (event: Event) => {
			const port = event.target as SerialPort;
			// update_mode.py lets a new port settle before esptool opens it, and so does this
			if (gone && isBootloader(port)) end(() => void sleep(500).then(() => resolve(port)));
		};
		const onDisconnect = (event: Event) => {
			// The bootloader comes up within a second or so of the keyboard leaving: that wait, not the long one
			if (event.target !== keyboard || gone) return;
			clearTimeout(timeout);
			gone = setTimeout(() => end(() => resolve(null)), 3000);
			onLeave?.();
		};
		const onAbort = () => end(() => reject(signal.reason));
		const timeout = setTimeout(
			() => end(() => reject(new DOMException('VocaKey did not restart', 'TimeoutError'))),
			ms
		);
		function end(then: () => void) {
			clearTimeout(timeout);
			clearTimeout(gone);
			navigator.serial.removeEventListener('connect', onConnect);
			navigator.serial.removeEventListener('disconnect', onDisconnect);
			signal.removeEventListener('abort', onAbort);
			then();
		}
		navigator.serial.addEventListener('connect', onConnect);
		navigator.serial.addEventListener('disconnect', onDisconnect);
		signal.addEventListener('abort', onAbort, { once: true });
	});
}

/** The picker again, with only the bootloader in it: the first time, the browser needs it picked (and a click). */
export const pickBootloader = () =>
	navigator.serial.requestPort({ filters: [{ usbVendorId: ESPRESSIF, usbProductId: BOOTLOADER }] });
