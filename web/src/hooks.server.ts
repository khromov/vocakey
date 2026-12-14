// The transcription service starts with the server (#lib/server/stt/boot.ts) and is stopped with it. Not while the
// site is built: the pages are prerendered by this same code, and nothing is transcribed then.

import type { ServerInit } from '@sveltejs/kit/hooks';
import { building, dev } from '$app/env';
import { startStt, stopStt } from '#lib/server/stt/boot.ts';
import { sttSettings } from '#lib/server/stt/config.ts';

export const init: ServerInit = () => {
	if (building) return;
	// A setting that cannot be used throws here, and the server does not start
	startStt(sttSettings(process.env, { dev }));
};

// Stopping. adapter-bun, told to stop (SIGTERM from Docker, Ctrl+C), waits for the requests under way before it lets
// the process end, and a transcription can take most of a minute: Docker kills the container after ten seconds. So
// the service stops at the signal itself: whoever waits or is being transcribed is answered 503 at once, the
// adapter then has nothing to wait for, and the process ends when the engine's threads have ended, which it must
// not be cut short of (stopStt). The adapter's own event comes after and finds it done, or stops it if the signal
// was not ours to see. Nothing here waits for stopStt(), and it never rejects: a stop that fails is logged
// (boot.ts), where a rejection that nobody handled would end the process at once, the engine's threads with it.
if (!building && !dev) {
	const stop = (): void => void stopStt();
	process.once('SIGTERM', stop);
	process.once('SIGINT', stop);
	process.on('sveltekit:shutdown', stop);
}
