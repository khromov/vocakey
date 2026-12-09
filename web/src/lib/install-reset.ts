// How the browser installer starts the new firmware once it is written. This takes the place of ESP Web Tools' own
// reset, hardResetDevice in esp-web-tools/dist/flash.js; the espWebToolsReset plugin in vite.config.ts swaps it in.
//
// ESP Web Tools ends an install by pulsing RTS. On this board that goes through the S3's USB-Serial-JTAG, and there
// it is only a core reset: the chip reads BOOT again only at a chip reset, and keeps RTC_CNTL_FORCE_DOWNLOAD_BOOT,
// so it comes straight back up in the ROM bootloader it was installed through. The screen stays dark until the power
// is cycled (docs/hardware.md, "USB, the console, and reflashing").
//
// esptool's `--after watchdog-reset`, which tools/flash.sh uses, gets out with the RTC watchdog, whose reset is a chip
// reset. This arms the same watchdog with esptool's settings (esptool/targets/esp32s3.py, watchdog_reset), but has it
// fire about 2 s later instead of at once. Once the install is done, the installer reopens the port to show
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
 * Stage 0's timeout, in RTC slow clock cycles: about 2 s. On the board, 272,000 took 3.6 s from arming to the reset,
 * and the installer had reopened the port 0.13 s after arming. esptool's 2,000 is a few milliseconds.
 */
export const WDT_TIMEOUT = 150_000;

const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));

export async function hardResetDevice(transport: Transport, esploader: ESPLoader): Promise<void> {
	// The chip is known only once the installer has connected; before that, or for another chip, ESP Web Tools' reset.
	if (esploader.chip?.CHIP_NAME === 'ESP32-S3') {
		try {
			await esploader.writeReg(RTC_CNTL_WDTWPROTECT_REG, RTC_CNTL_WDT_WKEY);
			await esploader.writeReg(RTC_CNTL_WDTCONFIG1_REG, WDT_TIMEOUT);
			await esploader.writeReg(RTC_CNTL_WDTCONFIG0_REG, WDT_CONFIG);
			await esploader.writeReg(RTC_CNTL_WDTWPROTECT_REG, 0);
			console.info('VocaKey: the board starts its new firmware in about 2 s (RTC watchdog)');
			return;
		} catch (err) {
			// The stub did not answer (a failed write can leave it so): the old reset, and the power button after it.
			console.warn('VocaKey: could not arm the watchdog reset; resetting with RTS', err);
		}
	}
	await transport.setRTS(true);
	await sleep(100);
	await esploader.after();
}
