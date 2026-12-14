// The service's settings from the environment, and the key a client's address is counted by.
import { describe, expect, test } from 'bun:test';
import path from 'node:path';
import { clientAddress } from '#lib/server/stt/address.ts';
import { sttSettings } from '#lib/server/stt/config.ts';
import { acceptedKeys, Keys, VOCAKEY_KEY_B64 } from '#lib/server/stt/key.ts';
import { DEFAULTS } from '#lib/server/stt/service.ts';

describe('sttSettings', () => {
	test('the defaults: the model, one at a time on two threads, 20 waiting, two for an address, 64 MiB of uploads', () => {
		expect(sttSettings({})).toEqual({
			engine: 'onnx',
			modelDir: path.resolve('.model'),
			threads: 2,
			service: {
				slots: 1,
				queueMax: 20,
				perAddress: 2,
				maxAudioSeconds: 120,
				maxBodyBytes: 4 * 1024 * 1024,
				drainSeconds: 60,
				uploadSeconds: 60,
				maxUploadBytes: 64 * 1024 * 1024,
				keys: [new Uint8Array(Buffer.from(VOCAKEY_KEY_B64, 'base64'))]
			},
			mock: { cost: 0.05, text: undefined }
		});
		expect(sttSettings({}).service).toEqual(DEFAULTS);
	});

	test('the mock engine under vite dev, unless the environment says otherwise', () => {
		expect(sttSettings({}, { dev: true }).engine).toBe('mock');
		expect(sttSettings({ STT_ENGINE: 'onnx' }, { dev: true }).engine).toBe('onnx');
		expect(sttSettings({ STT_ENGINE: 'mock' }).engine).toBe('mock');
	});

	test('every setting', () => {
		const settings = sttSettings({
			STT_ENGINE: 'mock',
			MODEL_DIR: '/data/model',
			STT_THREADS: '3',
			STT_SLOTS: '2',
			STT_QUEUE_MAX: '7',
			STT_PER_IP: '3',
			STT_MOCK_COST: '0',
			STT_MOCK_TEXT: 'Hello.'
		});
		expect(settings).toMatchObject({
			engine: 'mock',
			modelDir: '/data/model',
			threads: 3,
			service: { slots: 2, queueMax: 7, perAddress: 3 },
			mock: { cost: 0, text: 'Hello.' }
		});
	});

	test('a value that cannot be used names its variable', () => {
		const bad: [string, string][] = [
			['STT_ENGINE', 'whisper'],
			['STT_SLOTS', '0'],
			['STT_SLOTS', '1.5'],
			['STT_THREADS', 'two'],
			['STT_PER_IP', '-1'],
			['STT_QUEUE_MAX', '-1'],
			['STT_QUEUE_MAX', 'NaN'],
			['STT_MOCK_COST', '-1']
		];
		for (const [name, value] of bad) expect(() => sttSettings({ [name]: value })).toThrow(`${name}=${value}`);
	});

	test('STT_QUEUE_MAX: how many recordings may wait, and 0 for none', () => {
		expect(sttSettings({}).service.queueMax).toBe(20);
		expect(sttSettings({ STT_QUEUE_MAX: '5' }).service.queueMax).toBe(5);
		expect(sttSettings({ STT_QUEUE_MAX: ' 100 ' }).service.queueMax).toBe(100);
		// No waiting at all: a recording is taken only when a slot is free
		expect(sttSettings({ STT_QUEUE_MAX: '0' }).service.queueMax).toBe(0);
		for (const bad of ['-1', '2.5', 'many', 'Infinity', '20 recordings']) {
			expect(() => sttSettings({ STT_QUEUE_MAX: bad })).toThrow(
				`STT_QUEUE_MAX=${bad}: expected a whole number of at least 0`
			);
		}
		// The slots and an address's share are settings of their own, and stay what they are beside it
		expect(sttSettings({ STT_QUEUE_MAX: '0' }).service).toMatchObject({ slots: 1, perAddress: 2 });
		expect(sttSettings({ STT_QUEUE_MAX: '3', STT_SLOTS: '2', STT_PER_IP: '1' }).service).toMatchObject({
			slots: 2,
			queueMax: 3,
			perAddress: 1
		});
	});

	test('the estimate\'s settings are gone: what is left of them in an environment is not read', () => {
		expect(sttSettings({ STT_COST_SEED: '50', STT_DEADLINE_S: '0' })).toEqual(sttSettings({}));
	});

	test('an empty value is the default', () => {
		expect(sttSettings({ STT_SLOTS: '', STT_QUEUE_MAX: ' ', STT_ENGINE: ' ', MODEL_DIR: '' })).toEqual(sttSettings({}));
	});
});

describe('the keys', () => {
	const bearer = (key: string): string => `Bearer ${key}`;

	test('the built-in key, from its base64, unless VOCAKEY_KEYS names others', () => {
		const builtIn = atob(VOCAKEY_KEY_B64);
		expect(new Keys(sttSettings({}).service.keys).accepts(bearer(builtIn))).toBe(true);
		expect(new Keys(sttSettings({ VOCAKEY_KEYS: '' }).service.keys).accepts(bearer(builtIn))).toBe(true);
		expect(new Keys(sttSettings({ VOCAKEY_KEYS: ' , ' }).service.keys).accepts(bearer(builtIn))).toBe(true);

		const set = new Keys(sttSettings({ VOCAKEY_KEYS: `${btoa('one key')}, ${btoa('another')}` }).service.keys);
		expect(set.accepts(bearer('one key'))).toBe(true);
		expect(set.accepts(bearer('another'))).toBe(true);
		expect(set.accepts(bearer(builtIn))).toBe(false);
		expect(set.accepts(bearer(btoa('one key')))).toBe(false);
	});

	test('with or without the padding, and with bytes that are no text', () => {
		expect(acceptedKeys('YWI=')).toEqual(acceptedKeys('YWI'));
		const [raw] = acceptedKeys('/v8AgA==');
		expect([...raw]).toEqual([0xfe, 0xff, 0x00, 0x80]);
		// As a client sends such a key: a header is bytes
		expect(new Keys([raw]).accepts(`Bearer ${String.fromCharCode(...raw)}`)).toBe(true);
	});

	test('a key that is not base64 stops the server, and is not shown', () => {
		for (const bad of ['not base64!', 'YWI=,*', 'YQ==YQ==', '=', 'a b']) {
			let message = '';
			try {
				sttSettings({ VOCAKEY_KEYS: bad });
			} catch (error) {
				message = (error as Error).message;
			}
			expect(message).toStartWith('VOCAKEY_KEYS: key ');
			for (const part of bad.split(',')) expect(message).not.toContain(part);
		}
	});

	test('no header, no key', () => {
		const keys = new Keys(acceptedKeys(undefined));
		for (const header of [null, '', 'Bearer', 'Bearer ', 'Basic abc']) expect(keys.accepts(header)).toBe(false);
	});
});

describe('clientAddress', () => {
	test('the address the server was given, as it was given, is the key it is counted by', () => {
		expect(clientAddress(() => '203.0.113.7')).toEqual({ address: '203.0.113.7', key: '203.0.113.7' });
		expect(clientAddress(() => ' 203.0.113.7 ')).toEqual({ address: '203.0.113.7', key: '203.0.113.7' });
	});

	test('no address: the header the server reads is missing, or the connection has none', () => {
		const missing = (): string => {
			throw new Error('Address header was specified with ADDRESS_HEADER=x-forwarded-for but is absent from request');
		};
		expect(clientAddress(missing)).toEqual({ address: null, key: 'unknown' });
		expect(clientAddress(() => undefined as unknown as string)).toEqual({ address: null, key: 'unknown' });
		expect(clientAddress(() => '')).toEqual({ address: null, key: 'unknown' });
	});
});
