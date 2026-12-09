// How the browser installer starts the new firmware once it is written. This takes the place of ESP Web Tools' reset
// at the end of a successful install, the hardResetDevice call before "DISCONNECT" in esp-web-tools/dist/flash.js;
// the espWebToolsReset plugin in vite.config.ts swaps it in there. The error paths keep ESP Web Tools' own reset: it
// leaves the board in its ROM bootloader, where Back and Install try again without the buttons.
//
// ESP Web Tools ends an install by pulsing RTS. On this board that goes through the S3's USB-Serial-JTAG, and there
// it is only a core reset: the chip reads BOOT again only at a chip reset, and keeps RTC_CNTL_FORCE_DOWNLOAD_BOOT,
// so it comes straight back up in the ROM bootloader it was installed through. The screen stays dark until the power
// is cycled (docs/hardware.md, "USB, the console, and reflashing").
//
// esptool's `--after watchdog-reset`, which tools/flash.sh uses, gets out with the RTC watchdog, whose reset is a chip
// reset. This arms the same watchdog with esptool's settings (esptool/targets/esp32s3.py, watchdog_reset), but has it
// fire about 3 s later instead of at once. Once the install is done, the installer reopens the port to show
// "Installation complete!", and if the port has gone by then it stays on "Wrapping up" for good. So the flasher stub
// is left running, the dialog says done, and then the board starts its new firmware.

import type { ESPLoader, Transport } from 'esptool-js';

const RTC_CNTL_WDTCONFIG0_REG = 0x6000_8098;
const RTC_CNTL_WDTCONFIG1_REG = 0x6000_809c;
const RTC_CNTL_WDTWPROTECT_REG = 0x6000_80b0;
const RTC_CNTL_WDT_WKEY = 0x50d8_3aa1;

/** esptool's: enabled, stage 0 resets the whole chip, chip reset enabled. */
const WDT_CONFIG = ((1 << 31) | (5 << 28) | (1 << 8) | 2) >>> 0;

/**
 * Stage 0's timeout, in RTC slow clock cycles: about 3 s. On the board, 272,000 took 3.6 s from arming to the reset,
 * and the installer had reopened the port 0.13 s after arming. In a tab in the background, the browser runs the
 * installer's timers (its 100 ms wait before the reopen among them) a second late or more: hence the margin. esptool's
 * 2,000 is a few milliseconds.
 */
export const WDT_TIMEOUT = 225_000;

const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));

export async function startNewFirmware(transport: Transport, esploader: ESPLoader): Promise<void> {
	if (esploader.chip?.CHIP_NAME === 'ESP32-S3') {
		try {
			await esploader.writeReg(RTC_CNTL_WDTWPROTECT_REG, RTC_CNTL_WDT_WKEY);
			await esploader.writeReg(RTC_CNTL_WDTCONFIG1_REG, WDT_TIMEOUT);
			await esploader.writeReg(RTC_CNTL_WDTCONFIG0_REG, WDT_CONFIG);
			await esploader.writeReg(RTC_CNTL_WDTWPROTECT_REG, 0);
			console.info('VocaKey: the board starts its new firmware in about 3 s (RTC watchdog)');
			return;
		} catch (err) {
			// The stub did not answer: the old reset, and the power button after it
			console.warn('VocaKey: could not arm the watchdog reset; resetting with RTS', err);
		}
	}
	// ESP Web Tools' own reset (hardResetDevice), for another chip
	await transport.setRTS(true);
	await sleep(100);
	await esploader.after();
}
