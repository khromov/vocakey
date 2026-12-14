// The server's one transcription service, and its start.
//
// The site must answer from the first moment, so nothing here is waited for: the queue starts, then the model is
// downloaded if it is not there yet (model.ts checks it at every start) and loaded, which takes a while. Until then
// the API answers 503. If the engine does not start (no network for the download, say), it is tried again, ever more
// rarely, and the site goes on without it.

import { MockEngine } from './mock-engine.ts';
import type { SttSettings } from './config.ts';
import { SttService } from './service.ts';
import type { Engine } from './types.ts';

/** What gets the model onto the disk and loads it: model.ts's and engine.ts's. */
export interface EngineModules {
	/** `signal` aborts when the server stops: a download under way ends there, with an error. */
	ensureModel: (dir: string, log?: (message: string) => void, signal?: AbortSignal) => Promise<void>;
	loadEngine: (dir: string, options?: { threads?: number; slots?: number }) => Promise<Engine>;
}

/** The real ones. Imported only when asked for, so that the mock needs neither the model nor the runtime that runs it. */
async function engineModules(): Promise<EngineModules> {
	const [{ ensureModel }, { loadEngine }] = await Promise.all([import('./model.ts'), import('./engine.ts')]);
	return { ensureModel, loadEngine };
}

interface Running {
	service: SttService;
	/** Where the lines for the log go. */
	log: (message: string) => void;
	/** Ends the tries to start the engine, and a download of the model that is under way. */
	stop: AbortController;
	/** The start itself (boot()): over when the engine is there, or when it has been stopped. */
	booting: Promise<void>;
	/** stopStt() under way, or done. */
	stopping?: Promise<void>;
}

// Kept on globalThis: under `vite dev` this module is loaded again on every edit, and the service must stay the one
const KEY = Symbol.for('vocakey.stt');
const slot = globalThis as { [KEY]?: Running };

/** The service, once startStt() has run. */
export const sttService = (): SttService | undefined => slot[KEY]?.service;

export interface StartOptions {
	/** Where the lines for the log go. */
	log?: (message: string) => void;
	/** Seconds to wait before try n + 1 of starting the engine: 10, 20, 40… and 5 minutes at most. */
	retrySeconds?: (attempt: number) => number;
	/** In place of model.ts and engine.ts: for the tests, which have no model. */
	modules?: () => Promise<EngineModules>;
}

/** Starts the service, once; returns at once. */
export function startStt(settings: SttSettings, options: StartOptions = {}): SttService {
	const running = slot[KEY];
	if (running) return running.service;
	const log = options.log ?? ((message: string) => console.log(message));
	const retrySeconds = options.retrySeconds ?? ((attempt: number) => Math.min(300, 10 * 2 ** attempt));
	const service = new SttService(settings.service, { log });
	const stop = new AbortController();
	const modules = options.modules ?? engineModules;
	const booting = boot(service, settings, log, retrySeconds, modules, stop.signal).catch(() => {});
	slot[KEY] = { service, log, stop, booting };
	return service;
}

/**
 * Stops the service: whoever waits or is being transcribed is answered 503, and the engine's threads are ended. It
 * is over only when they are, which the process must wait for (engine.ts: a thread cannot be cut off in the middle
 * of a model run). That holds for a start that is still under way too: a download of the model is broken off, and
 * an engine that is loading is closed when it has loaded. Safe to call more than once: every call is over when the
 * one stop is. It never rejects: a stop that fails is logged, and the service is let go of all the same. Its caller
 * is a signal's handler, and a rejection that nobody handles ends a Bun process on the spot, engine threads and all.
 */
export function stopStt(): Promise<void> {
	const running = slot[KEY];
	if (!running) return Promise.resolve();
	running.stopping ??= (async () => {
		try {
			running.stop.abort();
			await running.service.stop();
		} catch (error) {
			stopFailed(running.log, error);
		} finally {
			// However the stop went: a start still under way is waited for (it never throws), and the service is let
			// go of, so that a later start makes a new one
			await running.booting;
			if (slot[KEY] === running) delete slot[KEY];
		}
	})();
	return running.stopping;
}

/** A stop that failed, in the log. Never throws: a log that does (stdout closed at shutdown) must not end the stop. */
function stopFailed(log: (message: string) => void, error: unknown): void {
	try {
		log(`stt: the stop failed: ${firstLine(error)}`);
	} catch {
		// Nowhere to say it
	}
}

/** An error as one short line for the log. */
function firstLine(error: unknown): string {
	const message = error instanceof Error ? error.message : String(error);
	return message.split('\n')[0].slice(0, 200);
}

/** The engine the settings name, loaded. Throws if `stopped` aborts before the model is being loaded. */
async function engineFor(
	settings: SttSettings,
	log: (message: string) => void,
	modules: () => Promise<EngineModules>,
	stopped: AbortSignal
): Promise<Engine> {
	if (settings.engine === 'mock') return new MockEngine(settings.mock);
	const { ensureModel, loadEngine } = await modules();
	await ensureModel(settings.modelDir, log, stopped);
	stopped.throwIfAborted();
	return loadEngine(settings.modelDir, { threads: settings.threads, slots: settings.service.slots });
}

async function boot(
	service: SttService,
	settings: SttSettings,
	log: (message: string) => void,
	retrySeconds: (attempt: number) => number,
	modules: () => Promise<EngineModules>,
	stopped: AbortSignal
): Promise<void> {
	const started = performance.now();
	for (let attempt = 0; !stopped.aborted; attempt++) {
		try {
			await service.start();
			if (stopped.aborted) return;
			const engine = await engineFor(settings, log, modules, stopped);
			// Loading cannot be broken off: an engine that was loading when the stop came is closed now
			if (stopped.aborted) {
				try {
					await engine.close();
				} catch (error) {
					stopFailed(log, error);
				}
				return;
			}
			service.setEngine(engine);
			const seconds = ((performance.now() - started) / 1000).toFixed(1);
			log(`stt: ready after ${seconds} s: ${settings.engine} engine, ${settings.service.slots} at a time`);
			return;
		} catch (error) {
			// Stopped (the download was broken off): not a start that failed, and nothing to try again
			if (stopped.aborted) return;
			const wait = retrySeconds(attempt);
			log(`stt: not started: ${firstLine(error)}; trying again in ${wait} s`);
			await new Promise<void>((resolve) => {
				const timer = setTimeout(resolve, wait * 1000);
				// Neither a reason to stay up nor one to wait at shutdown
				timer.unref?.();
				stopped.addEventListener('abort', () => (clearTimeout(timer), resolve()), { once: true });
			});
		}
	}
}
