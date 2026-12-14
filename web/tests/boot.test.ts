// The service's start: the site does not wait for the engine, and an engine that does not start is tried again.
import { afterEach, describe, expect, test } from 'bun:test';
import { sttService, startStt, stopStt, type EngineModules } from '#lib/server/stt/boot.ts';
import { MockEngine } from '#lib/server/stt/mock-engine.ts';
import { sttSettings } from '#lib/server/stt/config.ts';
import { formRequest, makeWav, until } from './helpers.ts';

// The model and the engine, stood in for: the real ones download and load a model. They are handed to startStt()
// and not put in the real modules' place (mock.module), which would be for every test file of the run
const calls: string[] = [];
let failures = 0;
let engine: MockEngine | undefined;
const modules = async (): Promise<EngineModules> => ({
	ensureModel: async (dir, log) => {
		calls.push(`ensureModel ${dir}`);
		log?.('model: checked');
		if (failures-- > 0) throw new Error('no network\nand a second line that is not for the log');
	},
	loadEngine: async (dir, options) => {
		calls.push(`loadEngine ${dir} ${JSON.stringify(options)}`);
		engine = new MockEngine({ text: 'From the stand-in.', cost: 0, minMs: 200 });
		return engine;
	}
});

const logs: string[] = [];
const log = (message: string): void => void logs.push(message);
afterEach(async () => {
	await stopStt();
	logs.length = 0;
	calls.length = 0;
	failures = 0;
	engine = undefined;
});

describe('startStt', () => {
	test('returns at once; the API answers 503 until the engine is there', async () => {
		expect(sttService()).toBeUndefined();
		const service = startStt(sttSettings({ STT_ENGINE: 'mock' }), { log });
		expect(sttService()).toBe(service);
		expect(service.health().ready).toBe(false);
		expect((await service.handle(formRequest(makeWav()), 'a')).status).toBe(503);
		await until(() => service.health().ready);
		expect((await service.handle(formRequest(makeWav()), 'a')).status).toBe(200);
		expect(logs.length).toBe(2);
		expect(logs[0]).toMatch(/^stt: ready after [\d.]+ s: mock engine, 1 at a time$/);
		expect(logs[1]).toMatch(/^stt: \S+Z transcribed 1\.0 s of audio in [\d.]+ s \(waited [\d.]+ s\)$/);
		// The mock needs neither the model nor the engine
		expect(calls).toEqual([]);
	});

	test('is the one service, however often it is started', async () => {
		const first = startStt(sttSettings({ STT_ENGINE: 'mock' }), { log });
		expect(startStt(sttSettings({ STT_ENGINE: 'mock', STT_SLOTS: '5' }), { log })).toBe(first);
		expect(first.config.slots).toBe(1);
	});

	test('the model is checked, then loaded with the settings', async () => {
		const settings = sttSettings({ STT_ENGINE: 'onnx', MODEL_DIR: '/data/model', STT_THREADS: '3', STT_SLOTS: '1' });
		const service = startStt(settings, { log, modules });
		await until(() => service.health().ready);
		expect(calls).toEqual(['ensureModel /data/model', 'loadEngine /data/model {"threads":3,"slots":1}']);
		const response = await service.handle(formRequest(makeWav()), 'a');
		expect(await response.json()).toEqual({ text: 'From the stand-in.' });
		expect(logs[0]).toBe('model: checked');
		expect(logs[1]).toMatch(/^stt: ready after [\d.]+ s: onnx engine, 1 at a time$/);
	});

	test('an engine that does not start is tried again, and the API says 503 meanwhile', async () => {
		failures = 2;
		const waits: number[] = [];
		const service = startStt(sttSettings({ STT_ENGINE: 'onnx' }), {
			log,
			modules,
			retrySeconds: (attempt) => {
				waits.push(attempt);
				return 0.05;
			}
		});
		await until(() => logs.some((line) => line.startsWith('stt: not started')));
		expect(service.health().ready).toBe(false);
		expect((await service.handle(formRequest(makeWav()), 'a')).status).toBe(503);
		await until(() => service.health().ready);
		expect(waits).toEqual([0, 1]);
		expect(logs.filter((line) => line.startsWith('stt:'))).toEqual([
			'stt: not started: no network; trying again in 0.05 s',
			'stt: not started: no network; trying again in 0.05 s',
			expect.stringMatching(/^stt: ready after /)
		]);
		expect(calls.filter((call) => call.startsWith('ensureModel')).length).toBe(3);
	});

	test('the first wait is 10 s, and stopping does not wait it out', async () => {
		failures = 1_000;
		const service = startStt(sttSettings({ STT_ENGINE: 'onnx' }), { log, modules });
		await until(() => logs.some((line) => line.startsWith('stt: not started')));
		expect(logs.at(-1)).toBe('stt: not started: no network; trying again in 10 s');
		const asked = performance.now();
		await stopStt();
		expect(performance.now() - asked).toBeLessThan(1000);
		expect(sttService()).toBeUndefined();
		expect(service.health().ready).toBe(false);
	});
});

describe('stopStt', () => {
	test('answers whoever is being transcribed 503, and is over only when the engine has closed', async () => {
		const service = startStt(sttSettings({ STT_ENGINE: 'onnx' }), { log, modules });
		await until(() => service.health().ready);
		const underWay = service.handle(formRequest(makeWav()), 'a');
		await until(() => service.health().running === 1);
		// The engine's close() takes a while: the threads end between two runs of the model
		let closed = false;
		const close = engine!.close.bind(engine);
		engine!.close = async () => {
			await close();
			await Bun.sleep(80);
			closed = true;
		};
		const stopping = stopStt();
		expect((await underWay).status).toBe(503);
		expect(closed).toBe(false);
		// A second call (the adapter's own shutdown event, after the signal) is over when the first is, not before:
		// whoever waits for it may end the process
		await stopStt();
		expect(closed).toBe(true);
		await stopping;
		expect(sttService()).toBeUndefined();
		expect(logs.filter((line) => line.includes('failed'))).toEqual([]);
	});

	test('a stop that fails is logged, never rejected, and the service is let go of all the same', async () => {
		const service = startStt(sttSettings({ STT_ENGINE: 'onnx' }), { log, modules });
		await until(() => service.health().ready);
		// The whole stop is done, and then it fails
		const stop = service.stop.bind(service);
		service.stop = async () => {
			await stop();
			throw new Error('the queue would not close\nand a second line that is not for the log');
		};
		// Not a rejection: a signal's handler has nobody to hand one to, and Bun would end the process on it
		await stopStt();
		expect(logs.at(-1)).toBe('stt: the stop failed: the queue would not close');
		expect(sttService()).toBeUndefined();
		// Nothing is left to stop, and a start makes a new service
		await stopStt();
		const again = startStt(sttSettings({ STT_ENGINE: 'mock' }), { log });
		expect(again).not.toBe(service);
		await until(() => again.health().ready);
		expect((await again.handle(formRequest(makeWav()), 'a')).status).toBe(200);
	});

	test('a log that throws ends nothing: the service is let go of all the same', async () => {
		const throwing = (): void => {
			throw new Error('stdout is closed');
		};
		const service = startStt(sttSettings({ STT_ENGINE: 'mock' }), { log: throwing });
		await until(() => service.health().ready);
		const stop = service.stop.bind(service);
		service.stop = async () => {
			await stop();
			throw new Error('the queue would not close');
		};
		await stopStt();
		expect(sttService()).toBeUndefined();
	});

	/** An engine that loads for 60 ms, and says when it has started to; `close` is its close(). */
	function loadingEngine(close: () => Promise<void>): { modules: () => Promise<EngineModules>; loading: () => boolean } {
		let loading = false;
		return {
			loading: () => loading,
			modules: async () => ({
				ensureModel: async () => {},
				loadEngine: async () => {
					loading = true;
					await Bun.sleep(60);
					const loaded = new MockEngine();
					loaded.close = close;
					return loaded;
				}
			})
		};
	}

	test('while the engine still loads: the engine is closed as soon as it has', async () => {
		let closed = false;
		const slow = loadingEngine(async () => void (closed = true));
		const service = startStt(sttSettings({ STT_ENGINE: 'onnx' }), { log, modules: slow.modules });
		await until(slow.loading);
		await stopStt();
		// The stop is over only when that engine's threads have ended
		expect(closed).toBe(true);
		expect(service.health().ready).toBe(false);
		expect(logs).toEqual([]);
	});

	test('while the engine still loads, and neither the service nor that engine will stop: both in the log', async () => {
		let closing = false;
		const slow = loadingEngine(async () => {
			closing = true;
			throw new Error('a thread would not stop');
		});
		const service = startStt(sttSettings({ STT_ENGINE: 'onnx' }), { log, modules: slow.modules });
		const stop = service.stop.bind(service);
		service.stop = async () => {
			await stop();
			throw new Error('the queue would not close');
		};
		await until(slow.loading);
		await stopStt();
		// The start was still waited for, and the engine it loaded was closed, or tried to be
		expect(closing).toBe(true);
		expect(logs).toEqual([
			'stt: the stop failed: the queue would not close',
			'stt: the stop failed: a thread would not stop'
		]);
		expect(sttService()).toBeUndefined();
	});

	test('while the model is being downloaded: the download is told, and nothing is loaded or tried again', async () => {
		let told: AbortSignal | undefined;
		const downloading = async (): Promise<EngineModules> => ({
			// As model.ts's: it ends, with an error, when its signal says to
			ensureModel: (_dir, _log, signal) =>
				new Promise<void>((_, reject) => {
					told = signal;
					signal?.addEventListener('abort', () => reject(new Error('the download was stopped')));
				}),
			loadEngine: async () => {
				calls.push('loadEngine');
				return new MockEngine();
			}
		});
		const service = startStt(sttSettings({ STT_ENGINE: 'onnx' }), { log, modules: downloading });
		await until(() => told !== undefined);
		const asked = performance.now();
		await stopStt();
		expect(performance.now() - asked).toBeLessThan(1000);
		expect(told!.aborted).toBe(true);
		await Bun.sleep(20);
		expect(calls).toEqual([]);
		// Not "not started: …; trying again in 10 s"
		expect(logs).toEqual([]);
		expect(service.health().ready).toBe(false);
		expect(await service.queueFile()).toBeUndefined();
	});
});
