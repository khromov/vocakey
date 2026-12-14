// The transcription service with the mock engine: the form, the answers, the errors, the queue and its limit.
import { afterEach, describe, expect, test } from 'bun:test';
import { MockEngine, MOCK_TEXT, type MockEngineOptions } from '#lib/server/stt/mock-engine.ts';
import { startQueue, type JobQueueOptions } from '#lib/server/stt/queue.ts';
import { SttService, type SttConfig } from '#lib/server/stt/service.ts';
import type { Audio, Engine, TranscribeOptions } from '#lib/server/stt/types.ts';
import { acceptedKeys, VOCAKEY_KEY_B64 } from '#lib/server/stt/key.ts';
import { API, AUTH, deviceBody, deviceRequest, formRequest, KEY, makeWav, slowRequest, until } from './helpers.ts';

const logs: string[] = [];
/** The line each transcription leaves in the log, and nothing else of it. */
const TRANSCRIBED = /^stt: \d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ transcribed \d+\.\d s of audio in \d+\.\d\d s \(waited \d+\.\d s\)$/;
let service: SttService | undefined;
afterEach(async () => {
	await service?.stop();
	service = undefined;
	logs.length = 0;
});

async function start(config: Partial<SttConfig> = {}, mock: MockEngineOptions = {}): Promise<{ s: SttService; engine: MockEngine }> {
	const engine = new MockEngine({ cost: 0, ...mock });
	const s = new SttService(config, { log: (message) => logs.push(message) });
	await s.start();
	s.setEngine(engine);
	service = s;
	return { s, engine };
}

/**
 * An engine that holds every clip until the test lets it go: what waits behind a clip then waits for as long as the
 * test looks, with no clock in it. Like the real one, it gives a clip up when the clip's signal aborts, and close()
 * fails the clips under way.
 */
class HeldEngine implements Engine {
	/** Clips it was given so far, and the most it has held at once. */
	started = 0;
	peak = 0;
	#open = false;
	readonly #held: { end: (error?: unknown) => void }[] = [];

	async transcribe(_audio: Audio, options?: TranscribeOptions): Promise<string> {
		this.started++;
		this.peak = Math.max(this.peak, this.#held.length + 1);
		if (this.#open) return 'Held.';
		const { promise, resolve, reject } = Promise.withResolvers<void>();
		const clip = { end: (error?: unknown): void => (error === undefined ? resolve() : reject(error)) };
		this.#held.push(clip);
		const aborted = (): void => clip.end(options?.signal?.reason ?? new Error('the clip was given up'));
		options?.signal?.addEventListener('abort', aborted, { once: true });
		try {
			await promise;
			return 'Held.';
		} finally {
			options?.signal?.removeEventListener('abort', aborted);
			this.#held.splice(this.#held.indexOf(clip), 1);
		}
	}

	/** Lets the oldest clip it holds end. */
	finish(): void {
		this.#held[0]?.end();
	}

	/** Lets every clip end, those still to come too. */
	open(): void {
		this.#open = true;
		for (const clip of [...this.#held]) clip.end();
	}

	async close(): Promise<void> {
		for (const clip of [...this.#held]) clip.end(new Error('the speech engine is closed'));
	}
}

/** The service with an engine that holds its clips. */
async function startHeld(config: Partial<SttConfig> = {}): Promise<{ s: SttService; engine: HeldEngine }> {
	const engine = new HeldEngine();
	const s = new SttService(config, { log: (message) => logs.push(message) });
	await s.start();
	s.setEngine(engine);
	service = s;
	return { s, engine };
}

const ONE_SECOND = makeWav({ seconds: 1 });

/** The error a response carries, with its status. */
async function errorOf(response: Response): Promise<{ status: number; message: string; type: string; code: string }> {
	expect(response.headers.get('content-type')).toStartWith('application/json');
	expect(response.headers.get('cache-control')).toBe('no-store');
	const body = (await response.json()) as { error: Record<string, string> };
	expect(Object.keys(body)).toEqual(['error']);
	expect(Object.keys(body.error)).toEqual(['message', 'type', 'code']);
	for (const value of Object.values(body.error)) expect(typeof value).toBe('string');
	// The device shows it on a small screen
	expect(body.error.message.length).toBeLessThanOrEqual(60);
	return { status: response.status, ...(body.error as { message: string; type: string; code: string }) };
}

describe('the answer', () => {
	test("the device's own request, byte for byte", async () => {
		const seen: { samples: number; options?: TranscribeOptions }[] = [];
		const { s } = await start({}, { onStart: (pcm, options) => seen.push({ samples: pcm.length, options }) });
		const response = await s.handle(deviceRequest(makeWav({ seconds: 2 }), 'de'), '192.0.2.1');
		expect(response.status).toBe(200);
		expect(response.headers.get('content-type')).toStartWith('application/json');
		expect(response.headers.get('cache-control')).toBe('no-store');
		expect(await response.json()).toEqual({ text: MOCK_TEXT });
		expect(seen.length).toBe(1);
		expect(seen[0].samples).toBe(32000);
		expect(seen[0].options?.language).toBe('de');
	});

	test('json is the default; model, prompt and temperature are ignored', async () => {
		const { s } = await start({}, { text: 'Hello there.' });
		const fields = { model: 'gpt-4o-transcribe', prompt: 'VocaKey', temperature: '0.3', stream: 'false' };
		const response = await s.handle(formRequest(ONE_SECOND, fields), 'a');
		expect(response.status).toBe(200);
		expect(await response.json()).toEqual({ text: 'Hello there.' });
	});

	test("the firmware's model, vocakey, is this server's own model, as is any other name", async () => {
		// The firmware sends `vocakey` for a VocaKey profile: whatever this server runs. Any other name is taken the
		// same way, so the server can change its model without a firmware update
		const { s } = await start({}, { text: 'Hello there.' });
		for (const model of ['vocakey', 'cohere-transcribe-2.0-nano', 'whisper-1', '']) {
			const response = await s.handle(formRequest(ONE_SECOND, { model }), 'a');
			expect(response.status).toBe(200);
			expect(await response.json()).toEqual({ text: 'Hello there.' });
		}
	});

	test('text', async () => {
		const { s } = await start({}, { text: 'Hello there.' });
		const response = await s.handle(formRequest(ONE_SECOND, { response_format: 'text' }), 'a');
		expect(response.status).toBe(200);
		expect(response.headers.get('content-type')).toBe('text/plain; charset=utf-8');
		expect(await response.text()).toBe('Hello there.\n');
	});

	test('verbose_json has the length, and the language when it was given', async () => {
		const { s } = await start({}, { text: 'Bonjour.' });
		const wav = makeWav({ seconds: 1.5 });
		const fields = { response_format: 'verbose_json' };
		const plain = await s.handle(formRequest(wav, fields), 'a');
		expect(await plain.json()).toEqual({ task: 'transcribe', duration: 1.5, text: 'Bonjour.' });
		const french = await s.handle(formRequest(wav, { ...fields, language: 'fr' }), 'a');
		expect(await french.json()).toEqual({ task: 'transcribe', language: 'fr', duration: 1.5, text: 'Bonjour.' });
	});

	test('the language goes to the engine when it is one of its own, and is left out otherwise', async () => {
		const seen: (string | undefined)[] = [];
		const { s } = await start({}, { onStart: (_, options) => seen.push(options?.language) });
		for (const language of ['en', 'PT', 'en-US', 'zh_CN', ' ja ', 'sv', 'auto', 'english', '']) {
			const response = await s.handle(formRequest(ONE_SECOND, { language }), 'a');
			expect(response.status).toBe(200);
		}
		expect(seen).toEqual(['en', 'pt', 'en', 'zh', 'ja', undefined, undefined, undefined, undefined]);
	});

	test('the recording goes to the engine as it was uploaded: converting it is the engine\'s work, on its threads', async () => {
		const s = new SttService({}, { log: (message) => logs.push(message) });
		service = s;
		await s.start();
		const given: unknown[] = [];
		s.setEngine({
			transcribe: async (audio) => {
				given.push(audio);
				return 'Heard.';
			},
			close: async () => {}
		});
		// A second at 44.1 kHz in stereo: 61 ms to make 16 kHz mono of it, were it done here
		const wav = makeWav({ rate: 44100, channels: 2, seconds: 1 });
		const response = await s.handle(formRequest(wav), 'a');
		expect(await response.json()).toEqual({ text: 'Heard.' });
		expect(given.length).toBe(1);
		const { bytes, wav: header } = given[0] as { bytes: Uint8Array; wav: Record<string, number> };
		expect(bytes).toEqual(wav);
		expect(header).toMatchObject({ sampleRate: 44100, channels: 2, frames: 44100 });
	});

	test('any PCM WAV: it reaches the engine as 16 kHz mono', async () => {
		const seen: number[] = [];
		const { s } = await start({}, { onStart: (pcm) => seen.push(pcm.length) });
		const wavs = [
			makeWav({ rate: 44100, channels: 2, bits: 24, seconds: 1, extensible: true }),
			makeWav({ rate: 8000, bits: 8, seconds: 1 }),
			makeWav({ rate: 48000, float: true, channels: 2, seconds: 0.5 })
		];
		for (const wav of wavs) expect((await s.handle(formRequest(wav), 'a')).status).toBe(200);
		expect(seen).toEqual([16000, 16000, 8000]);
	});
});

describe('errors', () => {
	test('before the model is loaded: 503', async () => {
		const s = new SttService({}, { log: () => {} });
		service = s;
		expect(s.health()).toEqual({ ready: false, running: 0, waiting: 0 });
		const early = await s.handle(formRequest(ONE_SECOND), 'a');
		expect(await errorOf(early)).toEqual({
			status: 503,
			message: 'VocaKey server is starting. Try again soon.',
			type: 'server_error',
			code: 'not_ready'
		});
		expect(early.headers.get('retry-after')).toBe('15');
		// The queue alone is not enough
		await s.start();
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(503);
		s.setEngine(new MockEngine({ cost: 0 }));
		expect(s.health().ready).toBe(true);
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(200);
	});

	test('not a form', async () => {
		const { s } = await start();
		const json = new Request(API, { method: 'POST', body: '{"file":"x"}', headers: { ...AUTH, 'content-type': 'application/json' } });
		expect(await errorOf(await s.handle(json, 'a'))).toMatchObject({
			status: 400,
			type: 'invalid_request_error',
			code: 'not_multipart'
		});
		const bare = new Request(API, { method: 'POST', body: ONE_SECOND, headers: { ...AUTH, 'content-type': 'audio/wav' } });
		expect((await errorOf(await s.handle(bare, 'a'))).status).toBe(400);
		const none = new Request(API, { method: 'POST', headers: AUTH });
		expect((await errorOf(await s.handle(none, 'a'))).status).toBe(400);
	});

	test('a form that cannot be read', async () => {
		const { s } = await start();
		const broken = new Request(API, {
			method: 'POST',
			body: 'this is no multipart body',
			headers: { ...AUTH, 'content-type': 'multipart/form-data; boundary=xyz' }
		});
		expect(await errorOf(await s.handle(broken, 'a'))).toMatchObject({ status: 400, type: 'invalid_request_error' });
	});

	test('no file, or a file that is a text field', async () => {
		const { s } = await start();
		expect(await errorOf(await s.handle(formRequest(null, { model: 'x' }), 'a'))).toMatchObject({
			status: 400,
			code: 'missing_file'
		});
		expect(await errorOf(await s.handle(formRequest(null, { file: 'RIFF' }), 'a'))).toMatchObject({
			status: 400,
			code: 'unsupported_audio'
		});
	});

	test('not a WAV: 400, and it says that only WAV is accepted', async () => {
		const { s, engine } = await start();
		const mp3 = new Uint8Array([0x49, 0x44, 0x33, 3, 0, 0, 0, 0, 0, 0, 0xff, 0xfb, 0x90, 0x00, 1, 2, 3, 4]);
		const ogg = new TextEncoder().encode('OggS\u0000\u0002\u0000\u0000\u0000\u0000\u0000\u0000 opus');
		for (const bytes of [mp3, ogg, new Uint8Array(0)]) {
			const error = await errorOf(await s.handle(formRequest(bytes, {}, { filename: 'audio.mp3' }), 'a'));
			expect(error).toEqual({
				status: 400,
				message: 'Only WAV audio is accepted.',
				type: 'invalid_request_error',
				code: 'unsupported_audio'
			});
		}
		const adpcm = makeWav();
		new DataView(adpcm.buffer).setUint16(20, 2, true);
		const compressed = await errorOf(await s.handle(formRequest(adpcm), 'a'));
		expect(compressed).toMatchObject({ status: 400, message: 'Only uncompressed PCM WAV audio is accepted.' });
		expect(engine.peak).toBe(0);
	});

	test('a WAV at a rate that is not taken: 400, which says the rates that are', async () => {
		const { s, engine } = await start();
		for (const rate of [4000, 96000, 383_999]) {
			const wav = makeWav({ seconds: 0.01 });
			new DataView(wav.buffer).setUint32(24, rate, true);
			expect(await errorOf(await s.handle(formRequest(wav), 'a'))).toEqual({
				status: 400,
				message: "The WAV file's sample rate must be 8 to 48 kHz.",
				type: 'invalid_request_error',
				code: 'unsupported_audio'
			});
		}
		expect(engine.peak).toBe(0);
	});

	test('a WAV with no audio in it', async () => {
		const { s } = await start();
		const error = await errorOf(await s.handle(formRequest(makeWav({ seconds: 0 })), 'a'));
		expect(error).toMatchObject({ status: 400, code: 'empty_audio' });
	});

	test('a response_format it does not have', async () => {
		const { s, engine } = await start();
		for (const response_format of ['srt', 'vtt', 'diarized_json', 'JSON']) {
			const error = await errorOf(await s.handle(formRequest(ONE_SECOND, { response_format }), 'a'));
			expect(error).toMatchObject({ status: 400, code: 'unsupported_response_format' });
		}
		expect(engine.peak).toBe(0);
	});

	test('a recording too long: 413', async () => {
		const { s, engine } = await start();
		// The longest the device records is let in
		expect((await s.handle(formRequest(makeWav({ seconds: 120 })), 'a')).status).toBe(200);
		const error = await errorOf(await s.handle(formRequest(makeWav({ seconds: 120.5 })), 'a'));
		expect(error).toEqual({
			status: 413,
			message: 'Recording too long: 120 seconds at most.',
			type: 'invalid_request_error',
			code: 'audio_too_long'
		});
		// A low rate gets many seconds into few bytes
		const slow = await s.handle(formRequest(makeWav({ rate: 8000, bits: 8, seconds: 130 })), 'a');
		expect(slow.status).toBe(413);
		expect(engine.peak).toBe(1);
	});

	test('an upload too large: 413, by its Content-Length unseen, or by its size', async () => {
		const { s } = await start({ maxBodyBytes: 100_000 });
		// By what it says its length is: the body is not even looked at, or this one would be a form that cannot be read
		const said = new Request(API, {
			method: 'POST',
			body: new Uint8Array(128_000),
			headers: { ...AUTH, 'content-type': 'multipart/form-data; boundary=x', 'content-length': '128000' }
		});
		expect(await errorOf(await s.handle(said, 'a'))).toEqual({
			status: 413,
			message: 'Recording too large: 0.1 MB at most.',
			type: 'invalid_request_error',
			code: 'audio_too_large'
		});
		// It was read to its end all the same, and thrown away: the answer must not cut a client off mid-upload
		expect(said.bodyUsed).toBe(true);
		// No Content-Length (a chunked upload)
		const unsaid = await s.handle(formRequest(makeWav({ seconds: 4 })), 'a');
		expect((await errorOf(unsaid)).code).toBe('audio_too_large');
		expect((await s.handle(formRequest(makeWav({ seconds: 3 })), 'a')).status).toBe(200);
	});

	test('an upload too large by what is not the recording: 413 all the same', async () => {
		const { s, engine } = await start({ maxBodyBytes: 5000 });
		// The recording is 3,244 bytes. A field nobody reads makes the upload 9,000, with no Content-Length to say so
		const small = makeWav({ seconds: 0.1 });
		const padded = await s.handle(formRequest(small, { prompt: 'x'.repeat(6000) }), 'a');
		expect((await errorOf(padded)).code).toBe('audio_too_large');
		expect(engine.peak).toBe(0);
		expect((await s.handle(formRequest(small, { prompt: 'x'.repeat(600) }), 'a')).status).toBe(200);
	});

	test('a form with more fields than any client sends: 400, before it is taken apart', async () => {
		const { s, engine } = await start();
		const many = Object.fromEntries(Array.from({ length: 40 }, (_, i) => [`field${i}`, 'x']));
		expect(await errorOf(await s.handle(formRequest(ONE_SECOND, many), 'a'))).toEqual({
			status: 400,
			message: 'The form has too many fields.',
			type: 'invalid_request_error',
			code: 'too_many_fields'
		});
		expect(engine.peak).toBe(0);
		// Every field OpenAI's request has, and then some, is few enough
		const all = Object.fromEntries(
			['model', 'language', 'prompt', 'response_format', 'temperature', 'stream', 'chunking_strategy', 'include[]']
				.concat(Array.from({ length: 20 }, (_, i) => `known_speaker_names[${i}]`))
				.map((name) => [name, name === 'response_format' ? 'json' : 'x'])
		);
		expect((await s.handle(formRequest(ONE_SECOND, all), 'a')).status).toBe(200);
		// The boundary may be in quotes
		const { body, contentType } = deviceBody(ONE_SECOND);
		const quoted = contentType.replace(/boundary=(.+)$/, 'boundary="$1"');
		const request = new Request(API, { method: 'POST', body, headers: { ...AUTH, 'content-type': quoted } });
		expect((await s.handle(request, 'a')).status).toBe(200);
	});

	/** The device's form, framed by `boundary` (bytes as written, one to a character), after `fields` small fields. */
	function framed(boundary: string, fields = 0): Uint8Array<ArrayBuffer> {
		const { body, contentType } = deviceBody(ONE_SECOND);
		const own = `--${contentType.split('boundary=')[1]}`;
		const extra = Array.from({ length: fields }, (_, i) => `--${boundary}\r\nContent-Disposition: form-data; name="f${i}"\r\n\r\nx\r\n`);
		const form = extra.join('') + Buffer.from(body).toString('latin1').replaceAll(own, `--${boundary}`);
		return new Uint8Array(Buffer.from(form, 'latin1'));
	}
	const post = (body: Uint8Array<ArrayBuffer>, type: string): Request =>
		new Request(API, { method: 'POST', body, headers: { ...AUTH, 'content-type': type } });

	test('a Content-Type whose boundary could be read more than one way: 400, before the form is looked at', async () => {
		const { s, engine } = await start();
		const expected = {
			status: 400,
			message: "The form's boundary could not be read.",
			type: 'invalid_request_error',
			code: 'bad_boundary'
		};
		// Each with 100 fields, framed by the boundary Bun's parser reads in it (Bun 1.4.5), where the parts were
		// counted by another or by none: the form was taken apart, and the recording transcribed
		const twoWays: [string, string][] = [
			['multipart/form-data; name="x;boundary=AAA"; boundary=BBB', 'BBB'],
			['multipart/form-data; boundary= xyz', ' xyz']
		];
		for (const [type, boundary] of twoWays) {
			const upload = post(framed(boundary, 100), type);
			expect([type, await errorOf(await s.handle(upload, 'a'))]).toEqual([type, expected]);
			// Read to its end all the same, and thrown away
			expect(upload.bodyUsed).toBe(true);
		}
		// And every other shape that is not one boundary, plainly
		const others = [
			'multipart/form-data',
			'multipart/form-data; boundary=',
			'multipart/form-data; boundary=""',
			'multipart/form-data; boundary=AAA; boundary=BBB',
			'multipart/form-data; charset=utf-8',
			'multipart/form-data; charset=utf-8; boundary=BBB; charset=utf-8',
			'multipart/form-data; boundary=BBB; name=x',
			'multipart/form-data; name=x; charset=utf-8; boundary=BBB',
			'multipart/form-data; charset=utf 8; boundary=BBB',
			'multipart/form-data; charset="utf-8; boundary=BBB"',
			'multipart/form-data; boundary=BBB;',
			'multipart/form-data; boundary =BBB',
			'multipart/form-data ; boundary=BBB',
			'multipart/form-data, boundary=BBB',
			'multipart/form-data; boundary="B\\"B"',
			'multipart/form-data; boundary="BBB "',
			'multipart/form-data; boundary=B B',
			'multipart/form-data; boundary=BÃB',
			'multipart/form-data; boundary=B;B',
			`multipart/form-data; boundary=${'B'.repeat(71)}`,
			`multipart/form-data; boundary="${'B'.repeat(71)}"`
		];
		for (const type of others) {
			expect([type, await errorOf(await s.handle(post(framed('BBB'), type), 'a'))]).toEqual([type, expected]);
		}
		expect(engine.peak).toBe(0);
	});

	test('the boundaries clients send are read, quoted or not, in any case', async () => {
		const { s } = await start({}, { text: 'Heard.' });
		const boundaries = [
			// The firmware's, curl's, Python's requests and httpx's, Node's fetch (the openai package), Chrome's and
			// Safari's, Firefox's, npm's form-data, Go's
			'----vocakey0123abcd4567ef89',
			'------------------------wtGdubj4u41nbVzYlvP3eb',
			'f0fdacfc5e434168d1db4479cf893823',
			'----formdata-undici-074891524112',
			'----WebKitFormBoundary7MA4YWxkTrZu0gW',
			'---------------------------974767299852498929531610575',
			'----geckoformboundary9c5b1d0e4f7a2c3b8d6e1f0a2b4c6d8e',
			'--------------------------515890814546601021194782',
			'3c4e7d1f9a0b2c5d6e8f1a3b5c7d9e0f2a4b6c8d0e1f3a5b7c9d1e3f5a7b',
			// Every character RFC 2046 has for one, and its longest
			"a'()+_,-./:=?b",
			'x'.repeat(70)
		];
		for (const boundary of boundaries) {
			for (const type of [`multipart/form-data; boundary=${boundary}`, `multipart/form-data; boundary="${boundary}"`]) {
				const response = await s.handle(post(framed(boundary), type), 'a');
				expect([type, response.status]).toEqual([type, 200]);
				expect(await response.json()).toEqual({ text: 'Heard.' });
			}
		}
		// .NET's quotes a GUID; Apache HttpClient 5 (and so openai-java) puts a charset before the boundary, and
		// HttpClient 4 and feign-form one after or before it; a space is a boundary's only in quotes; the type and the
		// names in any case, with or without a space after the semicolon
		const more: [string, string][] = [
			['multipart/form-data; boundary="5b6e3f2e-8b2a-4c1e-9f0d-3a7c2b1e4d5f"', '5b6e3f2e-8b2a-4c1e-9f0d-3a7c2b1e4d5f'],
			['multipart/form-data; charset=ISO-8859-1; boundary=gQA8Xod0dxbUn7y_NinIByKl2k7j6M', 'gQA8Xod0dxbUn7y_NinIByKl2k7j6M'],
			['multipart/form-data; boundary=Q6Znd5Y50TwnB3LiPIMv16_OZBN4olN; charset=UTF-8', 'Q6Znd5Y50TwnB3LiPIMv16_OZBN4olN'],
			['multipart/form-data; charset=UTF-8; boundary=19b1f6a3c2e', '19b1f6a3c2e'],
			['multipart/form-data; charset="utf-8"; boundary="a b"', 'a b'],
			['multipart/form-data;Boundary=abc;CHARSET=utf-8', 'abc'],
			['multipart/form-data; boundary="a b c"', 'a b c'],
			['Multipart/Form-Data;Boundary=abc', 'abc'],
			['MULTIPART/FORM-DATA;\tBOUNDARY="abc"', 'abc']
		];
		for (const [type, boundary] of more) {
			expect([type, (await s.handle(post(framed(boundary), type), 'a')).status]).toEqual([type, 200]);
		}
		// The count goes by it too
		expect((await errorOf(await s.handle(post(framed('a b c', 40), 'multipart/form-data; boundary="a b c"'), 'a'))).code).toBe(
			'too_many_fields'
		);
	});

	test('the engine fails: 500, once, and the next request is served', async () => {
		let calls = 0;
		const { s } = await start(
			{},
			{
				onStart: () => {
					if (++calls === 1) throw new Error('the engine fell over');
				}
			}
		);
		const error = await errorOf(await s.handle(formRequest(ONE_SECOND), 'a'));
		expect(error).toEqual({
			status: 500,
			message: 'Transcription failed. Try again.',
			type: 'server_error',
			code: 'transcription_failed'
		});
		expect(calls).toBe(1);
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(200);
		expect(calls).toBe(2);
		expect(s.health()).toEqual({ ready: true, running: 0, waiting: 0 });
		expect(logs.length).toBe(2);
		expect(logs[0]).toBe('stt: a transcription failed: the engine fell over');
		expect(logs[1]).toMatch(TRANSCRIBED);
	});
});

describe('the queue', () => {
	test('two at a time, the rest wait, in the order they came', async () => {
		const order: number[] = [];
		const { s, engine } = await start({ slots: 2 }, { minMs: 250, onStart: (pcm) => order.push(pcm.length) });
		// Each of a different length, to tell them apart, and each from another address
		const lengths = [0.5, 0.6, 0.7, 0.8, 0.9, 1.0];
		const responses: Promise<Response>[] = [];
		for (const [i, seconds] of lengths.entries()) {
			responses.push(s.handle(formRequest(makeWav({ seconds })), `client-${i}`));
			await Bun.sleep(1);
		}
		await until(() => s.health().running === 2 && s.health().waiting === 4);
		expect(engine.running).toBe(2);
		for (const response of await Promise.all(responses)) expect(response.status).toBe(200);
		expect(order).toEqual(lengths.map((seconds) => seconds * 16000));
		expect(engine.peak).toBe(2);
		expect(s.health()).toEqual({ ready: true, running: 0, waiting: 0 });
	});

	test('as many at a time as it has slots', async () => {
		const { s, engine } = await start({ slots: 3 }, { minMs: 40 });
		const responses = Array.from({ length: 7 }, (_, i) => s.handle(formRequest(ONE_SECOND), `client-${i}`));
		for (const response of await Promise.all(responses)) expect(response.status).toBe(200);
		expect(engine.peak).toBe(3);
	});

	test('is kept in memory', async () => {
		const { s } = await start();
		expect(await s.queueFile()).toBe('');
	});
});

describe('one address', () => {
	test('has two requests in flight at most: the third gets 429', async () => {
		const { s, engine } = await start({ slots: 2 }, { minMs: 80 });
		const first = s.handle(formRequest(ONE_SECOND), '198.51.100.7');
		const second = s.handle(formRequest(ONE_SECOND), '198.51.100.7');
		const third = await s.handle(formRequest(ONE_SECOND), '198.51.100.7');
		expect(await errorOf(third)).toEqual({
			status: 429,
			message: 'Too many recordings at once. Wait for one to finish.',
			type: 'rate_limit_error',
			code: 'rate_limit_exceeded'
		});
		expect(third.headers.get('retry-after')).toBe('2');
		// Another address is not held back by it
		const other = s.handle(formRequest(ONE_SECOND), '198.51.100.8');
		expect((await first).status).toBe(200);
		expect((await second).status).toBe(200);
		expect((await other).status).toBe(200);
		// And once its own are done, it is welcome again
		expect((await s.handle(formRequest(ONE_SECOND), '198.51.100.7')).status).toBe(200);
		expect(engine.peak).toBe(2);
	});

	test('the limit can be changed, and counts a request that is refused for only as long as it takes', async () => {
		const { s } = await start({ perAddress: 1 }, { minMs: 50 });
		const first = s.handle(formRequest(ONE_SECOND), 'a');
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(429);
		expect((await first).status).toBe(200);
		// A bad request held its place only until it was answered
		expect((await s.handle(formRequest(null), 'a')).status).toBe(400);
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(200);
	});

	test('a client that leaves while its recording is transcribed: the engine gives it up, and its place is free', async () => {
		const { s, engine } = await start({ perAddress: 1 }, { minMs: 400 });
		const leaving = new AbortController();
		const asked = performance.now();
		const left = s.handle(formRequest(ONE_SECOND, {}, { signal: leaving.signal }), 'a');
		await until(() => engine.running === 1);
		leaving.abort();
		expect((await left).status).toBe(499);
		// Given up at once, not at the end of the 400 ms the engine would have taken
		await until(() => s.health().running === 0 && engine.running === 0);
		expect(performance.now() - asked).toBeLessThan(300);
		// Its address is free again, and what it left behind is not a failure
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(200);
		// Only the transcription that was done is in the log
		expect(logs.length).toBe(1);
		expect(logs[0]).toMatch(TRANSCRIBED);
		expect(engine.peak).toBe(1);
	});

	test('the engine is given the request\'s signal', async () => {
		const seen: (AbortSignal | undefined)[] = [];
		const { s } = await start({}, { onStart: (_, options) => seen.push(options?.signal) });
		const request = formRequest(ONE_SECOND, { language: 'en' });
		expect((await s.handle(request, 'a')).status).toBe(200);
		expect(seen).toEqual([request.signal]);
	});
});

describe('a client that goes away', () => {
	test('while it waits: its job leaves the queue and is never started', async () => {
		const started: number[] = [];
		const { s } = await start({ slots: 1 }, { minMs: 300, onStart: (pcm) => started.push(pcm.length) });
		const first = s.handle(formRequest(makeWav({ seconds: 1 })), 'a');
		await until(() => s.health().running === 1);
		const leaving = new AbortController();
		const second = s.handle(formRequest(makeWav({ seconds: 2 }), {}, { signal: leaving.signal }), 'b');
		const third = s.handle(formRequest(makeWav({ seconds: 3 })), 'c');
		await until(() => s.health().waiting === 2);
		leaving.abort();
		expect((await second).status).toBe(499);
		expect(s.health()).toEqual({ ready: true, running: 1, waiting: 1 });
		// Its address is free again at once
		const again = s.handle(formRequest(makeWav({ seconds: 4 })), 'b');
		for (const response of [await first, await third, await again]) expect(response.status).toBe(200);
		expect(started).toEqual([16000, 48000, 64000]);
	});

	test('while its recording is transcribed: the job keeps its slot and its address until the engine has let go', async () => {
		// The engine takes 600 ms to let go of a clip, as the real one does that is in the middle of a model run
		const started: number[] = [];
		const { s, engine } = await start(
			{ slots: 1, perAddress: 1 },
			{ cost: 0.05, letGoMs: 600, onStart: () => started.push(performance.now()) }
		);
		const leaving = new AbortController();
		const left = s.handle(formRequest(makeWav({ seconds: 20 }), {}, { signal: leaving.signal }), 'a');
		await until(() => engine.running === 1);
		const gone = performance.now();
		leaving.abort();
		// The client is answered at once (nobody reads it)
		expect((await left).status).toBe(499);
		expect(performance.now() - gone).toBeLessThan(300);
		// but the job is still there, and so is its address's place
		expect(s.health()).toEqual({ ready: true, running: 1, waiting: 0 });
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(429);
		// The next job waits in the queue, where it is seen, and starts when the engine has let go
		const next = s.handle(formRequest(ONE_SECOND), 'b');
		await until(() => s.health().waiting === 1);
		expect(s.health().running).toBe(1);
		expect((await next).status).toBe(200);
		expect(started.length).toBe(2);
		expect(started[1] - gone).toBeGreaterThan(550);
		expect(engine.peak).toBe(1);
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(200);
		// What the next job took is its own 50 ms, not the 600 ms before it: each of the two that were transcribed
		// took about 0.05 s, where the wait counted in would make one of them 0.6
		expect(logs.length).toBe(2);
		for (const line of logs) {
			expect(line).toMatch(TRANSCRIBED);
			expect(Number(line.match(/ in ([\d.]+) s/)?.[1])).toBeLessThanOrEqual(0.2);
		}
	});

	test('before it has sent its form', async () => {
		const { s, engine } = await start();
		const leaving = new AbortController();
		leaving.abort();
		const response = await s.handle(formRequest(ONE_SECOND, {}, { signal: leaving.signal }), 'a');
		expect(response.status).toBe(499);
		expect(engine.peak).toBe(0);
		expect(s.health()).toEqual({ ready: true, running: 0, waiting: 0 });
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(200);
	});
});

describe("the queue's limit", () => {
	const busy = {
		status: 503,
		message: 'VocaKey server is busy. Try again soon.',
		type: 'server_error',
		code: 'server_busy'
	};
	const ask = (s: SttService, address: string): Promise<Response> => s.handle(formRequest(ONE_SECOND), address);

	test('20 wait while one is transcribed; the 21st gets 503 at once, until one is done', async () => {
		// The defaults: one slot, and 20 places to wait in
		const { s, engine } = await startHeld();
		const first = ask(s, 'client-0');
		await until(() => s.health().running === 1);
		const waiting = Array.from({ length: 20 }, (_, i) => ask(s, `client-${i + 1}`));
		await until(() => s.health().waiting === 20);
		expect(s.health()).toEqual({ ready: true, running: 1, waiting: 20 });

		// At once: the engine lets go of nothing until it is told to, so this answer waited for none of them
		const refused = await ask(s, 'client-21');
		expect(await errorOf(refused)).toEqual(busy);
		expect(refused.headers.get('retry-after')).toBe('5');
		expect(s.health()).toEqual({ ready: true, running: 1, waiting: 20 });
		expect(engine.started).toBe(1);

		// One is done: the first of those waiting takes the slot, and leaves one place in the queue
		engine.finish();
		expect((await first).status).toBe(200);
		await until(() => s.health().running === 1 && s.health().waiting === 19);
		const next = ask(s, 'client-22');
		await until(() => s.health().waiting === 20);
		expect(await errorOf(await ask(s, 'client-23'))).toEqual(busy);

		engine.open();
		for (const response of await Promise.all([...waiting, next])) expect(response.status).toBe(200);
		expect(engine.started).toBe(22);
		expect(engine.peak).toBe(1);
		expect(s.health()).toEqual({ ready: true, running: 0, waiting: 0 });
	});

	test('a burst of 30 at the same moment: one is transcribed, 20 wait, and 9 get 503 at once', async () => {
		const { s, engine } = await startHeld();
		const answered: number[] = [];
		const all = Array.from({ length: 30 }, (_, i) =>
			ask(s, `client-${i}`).then((response) => {
				answered.push(response.status);
				return response;
			})
		);
		await until(() => answered.length === 9 && s.health().running === 1 && s.health().waiting === 20);
		// The engine still holds its one clip, and nobody else is answered: the nine waited for nothing
		await Bun.sleep(50);
		expect(answered).toEqual(new Array<number>(9).fill(503));
		expect(s.health()).toEqual({ ready: true, running: 1, waiting: 20 });
		expect(engine.started).toBe(1);

		engine.open();
		const responses = await Promise.all(all);
		expect(responses.map((response) => response.status).sort()).toEqual([
			...new Array<number>(21).fill(200),
			...new Array<number>(9).fill(503)
		]);
		for (const response of responses) if (response.status === 503) expect(await errorOf(response)).toEqual(busy);
		expect(engine.started).toBe(21);
		expect(engine.peak).toBe(1);
	});

	test('uploads that end at the same moment are counted one by one: no two are let in on the same place', async () => {
		const { s, engine } = await startHeld({ queueMax: 3 });
		// All eight begin while the queue is empty, and the rest of every upload comes at once
		const { promise: rest, resolve: send } = Promise.withResolvers<void>();
		const all = Array.from({ length: 8 }, (_, i) => s.handle(slowRequest(ONE_SECOND, rest), `client-${i}`));
		await Bun.sleep(20);
		expect(s.health()).toEqual({ ready: true, running: 0, waiting: 0 });
		send();
		await until(() => s.health().running === 1 && s.health().waiting === 3);
		engine.open();
		const statuses = (await Promise.all(all)).map((response) => response.status).sort();
		expect(statuses).toEqual([200, 200, 200, 200, 503, 503, 503, 503]);
		expect(engine.started).toBe(4);
	});

	test('the places are for those that wait, whatever the slots: two slots and three places take five', async () => {
		const { s, engine } = await startHeld({ slots: 2, queueMax: 3 });
		const all = Array.from({ length: 10 }, (_, i) => ask(s, `client-${i}`));
		await until(() => s.health().running === 2 && s.health().waiting === 3);
		engine.open();
		const statuses = (await Promise.all(all)).map((response) => response.status).sort();
		expect(statuses).toEqual([200, 200, 200, 200, 200, 503, 503, 503, 503, 503]);
		expect(engine.peak).toBe(2);
	});

	test('with no places at all, a recording is taken only when a slot is free', async () => {
		const { s, engine } = await startHeld({ slots: 2, queueMax: 0 });
		const two = [ask(s, 'a'), ask(s, 'b')];
		await until(() => s.health().running === 2);
		expect(await errorOf(await ask(s, 'c'))).toEqual(busy);
		expect(s.health()).toEqual({ ready: true, running: 2, waiting: 0 });
		engine.finish();
		await until(() => s.health().running === 1);
		const third = ask(s, 'c');
		await until(() => s.health().running === 2);
		expect(await errorOf(await ask(s, 'd'))).toEqual(busy);
		engine.open();
		for (const response of await Promise.all([...two, third])) expect(response.status).toBe(200);
		expect(engine.started).toBe(3);
		expect(engine.peak).toBe(2);
	});

	test('a waiting job whose client hangs up leaves its place to the next', async () => {
		const { s, engine } = await startHeld({ queueMax: 2 });
		const first = ask(s, 'a');
		await until(() => s.health().running === 1);
		const leaving = new AbortController();
		const second = s.handle(formRequest(ONE_SECOND, {}, { signal: leaving.signal }), 'b');
		const third = ask(s, 'c');
		await until(() => s.health().waiting === 2);
		expect(await errorOf(await ask(s, 'd'))).toEqual(busy);

		leaving.abort();
		expect((await second).status).toBe(499);
		expect(s.health()).toEqual({ ready: true, running: 1, waiting: 1 });
		// The place it had is free, and only that one
		const fourth = ask(s, 'd');
		await until(() => s.health().waiting === 2);
		expect(await errorOf(await ask(s, 'e'))).toEqual(busy);

		engine.open();
		for (const response of [await first, await third, await fourth]) expect(response.status).toBe(200);
		// The one that left was never transcribed
		expect(engine.started).toBe(3);
	});

	test('a full queue answers before the upload is looked at, and still reads it to its end', async () => {
		const { s, engine } = await startHeld({ queueMax: 0 });
		const underWay = ask(s, 'a');
		await until(() => s.health().running === 1);
		// Not a form that can be read: had it been looked at, the answer would be 400
		const noForm = (): Request =>
			new Request(API, {
				method: 'POST',
				body: 'no form at all',
				headers: { ...AUTH, 'content-type': 'multipart/form-data; boundary=x' }
			});
		const upload = noForm();
		expect(await errorOf(await s.handle(upload, 'b'))).toEqual(busy);
		// Read to its end and thrown away, so that the client is not cut off while it sends
		expect(upload.bodyUsed).toBe(true);
		engine.open();
		expect((await underWay).status).toBe(200);
		// With a slot free it is looked at
		expect((await s.handle(noForm(), 'b')).status).toBe(400);
	});

	test("an address's share still holds beside it, and is looked at first", async () => {
		const { s, engine } = await startHeld({ queueMax: 2 });
		// One address has the slot and a place in the queue: the two it may have
		const mine = [ask(s, 'a')];
		await until(() => s.health().running === 1);
		mine.push(ask(s, 'a'));
		await until(() => s.health().waiting === 1);
		// Its third is over its share, though a place is free
		expect((await errorOf(await ask(s, 'a'))).status).toBe(429);
		// Another address takes that place, and a third finds the queue full
		const other = ask(s, 'b');
		await until(() => s.health().waiting === 2);
		expect(await errorOf(await ask(s, 'c'))).toEqual(busy);
		// The first address is still told of its share, not of the queue
		expect((await errorOf(await ask(s, 'a'))).status).toBe(429);
		// A refusal holds none of an address's share once it is answered: each of these is the address's only one
		expect(await errorOf(await ask(s, 'c'))).toEqual(busy);
		expect(await errorOf(await ask(s, 'c'))).toEqual(busy);

		engine.open();
		for (const response of await Promise.all([...mine, other])) expect(response.status).toBe(200);
		expect((await ask(s, 'c')).status).toBe(200);
		// The four transcriptions, one line each; the refusals leave none
		expect(logs.length).toBe(4);
		for (const line of logs) expect(line).toMatch(TRANSCRIBED);
	});
});

/**
 * An upload the test sends a piece at a time, with no Content-Length: send() a piece, end() it, or leave(): the
 * client goes away, as Bun has it, with the request's signal aborted and its body ended in an error.
 */
function piecewise(type: string): {
	request: Request;
	send: (bytes: Uint8Array) => void;
	end: () => void;
	leave: () => void;
} {
	let controller!: ReadableStreamDefaultController<Uint8Array>;
	const leaving = new AbortController();
	const stream = new ReadableStream<Uint8Array>({ start: (c) => void (controller = c) });
	const headers = { ...AUTH, 'content-type': type };
	const request = new Request(API, { method: 'POST', body: stream, signal: leaving.signal, headers, duplex: 'half' } as RequestInit);
	return {
		request,
		send: (bytes) => controller.enqueue(bytes),
		end: () => controller.close(),
		leave: () => {
			leaving.abort();
			controller.error(new Error('the client went away'));
		}
	};
}

describe('the uploads being read', () => {
	const busy = {
		status: 503,
		message: 'VocaKey server is busy. Try again soon.',
		type: 'server_error',
		code: 'server_busy'
	};
	/** The device's form, small: a hundredth of a second of audio. */
	const small = deviceBody(makeWav({ seconds: 0.01 }));
	/** Not a form that can be read: had it been looked at, the answer would be 400. */
	const noForm = (): Request =>
		new Request(API, { method: 'POST', body: 'no form at all', headers: { ...AUTH, 'content-type': 'multipart/form-data; boundary=x' } });

	test('hold so many bytes at most: past them 503, before the upload is read or as it comes', async () => {
		const size = small.body.length;
		// Room for one whole form and 200 bytes more, and uploads of that size at most
		const { s, engine } = await start({ maxUploadBytes: size + 200, maxBodyBytes: size + 200 });
		// Two uploads under way, each from an address of its own: 300 bytes of one, all but 100 of the other's form.
		// Each holds what has come of it, and no more
		const a = piecewise(small.contentType);
		const b = piecewise(small.contentType);
		const answers = [s.handle(a.request, 'a'), s.handle(b.request, 'b')];
		a.send(small.body.slice(0, 300));
		b.send(small.body.slice(0, size - 100));
		await until(() => s.uploadBytes() === size + 200);

		// At the budget: a third address, whose share is untouched, and a queue with every place free, is answered at
		// once, and its upload read to its end and thrown away, so that the client is not cut off while it sends.
		// Its one piece is over the size limit, which is looked at before the budget: had any of it been read for its
		// form, the answer would be 413
		const upload = new Request(API, {
			method: 'POST',
			body: new Uint8Array(2 * size),
			headers: { ...AUTH, 'content-type': small.contentType }
		});
		const refused = await s.handle(upload, 'c');
		expect(await errorOf(refused)).toEqual(busy);
		expect(refused.headers.get('retry-after')).toBe('5');
		expect(upload.bodyUsed).toBe(true);
		expect(s.health()).toEqual({ ready: true, running: 0, waiting: 0 });

		// One more byte of the first would take them past it: that upload is answered so (once the rest of it has
		// come and been thrown away), and lets go of what it had
		a.send(new Uint8Array(1));
		await until(() => s.uploadBytes() === size - 100);
		a.send(new Uint8Array(1000));
		a.end();
		expect(await errorOf(await answers[0])).toEqual(busy);
		expect(s.uploadBytes()).toBe(size - 100);
		// and the rest of the second fits
		b.send(small.body.slice(size - 100));
		b.end();
		expect((await answers[1]).status).toBe(200);
		expect(s.uploadBytes()).toBe(0);
		expect(engine.peak).toBe(1);
		// The one transcription, its line; the refusals leave none
		expect(logs.length).toBe(1);
		expect(logs[0]).toMatch(TRANSCRIBED);
	});

	test('a slow upload holds what has come of it, and nobody else is turned away', async () => {
		// The production budget, and 32 uploads that have sent a little and go no further
		const { s } = await start({ perAddress: 32 });
		const slow = Array.from({ length: 32 }, () => piecewise(small.contentType));
		const answers = slow.map((upload) => s.handle(upload.request, 'slow'));
		for (const upload of slow) upload.send(small.body.slice(0, 100));
		await until(() => s.uploadBytes() === 32 * 100);
		expect((await s.handle(formRequest(ONE_SECOND), 'another')).status).toBe(200);
		for (const upload of slow) upload.leave();
		for (const response of await Promise.all(answers)) expect(response.status).toBe(499);
		expect(s.uploadBytes()).toBe(0);
	});

	test('an upload still coming after uploadSeconds: 408, however it trickles, and what it held is let go of', async () => {
		const { s } = await start({ uploadSeconds: 0.2 });
		const slow = piecewise(small.contentType);
		const asked = performance.now();
		const answer = s.handle(slow.request, 'a');
		// A byte every 20 ms: each would start Bun's idle timeout again
		slow.send(small.body.slice(0, 100));
		let at = 100;
		const trickle = setInterval(() => {
			try {
				slow.send(small.body.slice(at, ++at));
			} catch {
				// Let go of by the server: the stream takes no more
			}
		}, 20);
		try {
			expect(await errorOf(await answer)).toEqual({
				status: 408,
				message: 'Upload too slow: 0.2 seconds at most.',
				type: 'invalid_request_error',
				code: 'upload_timeout'
			});
		} finally {
			clearInterval(trickle);
		}
		expect(performance.now() - asked).toBeLessThan(1000);
		expect(s.uploadBytes()).toBe(0);
	});

	test('what an upload holds is let go of however it ends', async () => {
		const { s, engine } = await startHeld({ maxBodyBytes: 20_000 });
		const nothingHeld = (): void => expect(s.uploadBytes()).toBe(0);
		// Read, and a job: being transcribed, and waiting. The job holds its recording, and the uploads nothing
		const two = [s.handle(formRequest(makeWav({ seconds: 0.2 })), 'a')];
		await until(() => s.health().running === 1);
		two.push(s.handle(formRequest(makeWav({ seconds: 0.2 })), 'b'));
		await until(() => s.health().waiting === 1);
		nothingHeld();
		// Not a WAV: 400
		expect((await s.handle(formRequest(new TextEncoder().encode('not audio')), 'c')).status).toBe(400);
		nothingHeld();
		// Too large by the bytes that came, with no Content-Length to say so: 413 once 20,000 have passed
		const large = piecewise(small.contentType);
		const tooLarge = s.handle(large.request, 'c');
		large.send(new Uint8Array(15_000));
		await until(() => s.uploadBytes() === 15_000);
		large.send(new Uint8Array(15_000));
		large.end();
		expect((await errorOf(await tooLarge)).code).toBe('audio_too_large');
		nothingHeld();
		// A client that hangs up halfway through its upload
		const leaving = piecewise(small.contentType);
		const left = s.handle(leaving.request, 'c');
		leaving.send(small.body.slice(0, 300));
		await until(() => s.uploadBytes() === 300);
		leaving.leave();
		expect((await left).status).toBe(499);
		nothingHeld();
		engine.open();
		for (const response of await Promise.all(two)) expect(response.status).toBe(200);
		nothingHeld();
	});
});

describe('the log', () => {
	test('gets a line for each transcription, and nothing else of any request', async () => {
		const transcript = 'Meet me at the old bridge at nine.';
		const address = '203.0.113.77';
		const { s } = await start({ perAddress: 1 }, { text: transcript, minMs: 20 });
		const ask = (wav: Uint8Array<ArrayBuffer> | null, headers?: Record<string, string>): Promise<Response> =>
			s.handle(formRequest(wav, { language: 'en', prompt: 'the bridge' }, { headers }), address);
		const first = ask(ONE_SECOND);
		expect((await ask(ONE_SECOND)).status).toBe(429);
		expect((await first).status).toBe(200);
		expect((await ask(makeWav({ seconds: 3 }))).status).toBe(200);
		expect((await ask(null)).status).toBe(400);
		expect((await ask(new TextEncoder().encode('not audio'))).status).toBe(400);
		const guess = 'sk-a-guess-at-the-key';
		expect((await ask(ONE_SECOND, { authorization: `Bearer ${guess}` })).status).toBe(401);

		// The two transcriptions, each in its line; the 429, the 400s and the 401 leave none
		expect(logs.length).toBe(2);
		for (const line of logs) expect(line).toMatch(TRANSCRIBED);
		expect(logs[0]).toContain(' transcribed 1.0 s of audio in ');
		expect(logs[1]).toContain(' transcribed 3.0 s of audio in ');
		for (const secret of [transcript, address, KEY, guess, 'Bearer', 'bridge', 'audio.wav', 'en']) {
			for (const line of logs) expect(line.replace(/^stt: \S+ /, '')).not.toContain(secret);
		}
	});
});

describe('stopping', () => {
	test('answers whoever waits and whoever is being transcribed 503, and logs nothing', async () => {
		const { s, engine } = await start({ slots: 1 }, { minMs: 400 });
		const first = s.handle(formRequest(ONE_SECOND), 'a');
		await until(() => s.health().running === 1);
		const second = s.handle(formRequest(ONE_SECOND), 'b');
		await until(() => s.health().waiting === 1);
		const asked = performance.now();
		await s.stop();
		service = undefined;
		for (const response of [await first, await second]) {
			expect(await errorOf(response)).toMatchObject({ status: 503, code: 'server_busy' });
		}
		// At once: the engine's close() fails the clip under way, it is not waited for
		expect(performance.now() - asked).toBeLessThan(300);
		expect(engine.running).toBe(0);
		expect(logs).toEqual([]);
		expect(s.health()).toEqual({ ready: false, running: 0, waiting: 0 });
		// And a request that comes after
		expect((await s.handle(formRequest(ONE_SECOND), 'c')).status).toBe(503);
	});
});

describe('an upload that does not end', () => {
	/** A request whose body is these bytes and then nothing, for ever; `cancelled` says when it was let go of. */
	function endless(headers: Record<string, string>): { request: Request; cancelled: () => boolean } {
		let cancelled = false;
		const stream = new ReadableStream<Uint8Array>({
			start(controller) {
				controller.enqueue(new Uint8Array(100));
			},
			cancel() {
				cancelled = true;
			}
		});
		const request = new Request(API, { method: 'POST', body: stream, headers, duplex: 'half' } as RequestInit);
		return { request, cancelled: () => cancelled };
	}
	const type = { 'content-type': 'multipart/form-data; boundary=x' };

	test('without the key: the 401 waits for it only so long, and then lets go of it', async () => {
		const { s } = await start({ drainSeconds: 0.2 });
		const { request, cancelled } = endless(type);
		const asked = performance.now();
		const response = await s.handle(request, 'a');
		const waited = performance.now() - asked;
		expect(response.status).toBe(401);
		// It waited for the upload, as it does for a device that is still sending, but not for ever
		expect(waited).toBeGreaterThan(150);
		expect(waited).toBeLessThan(1500);
		expect(cancelled()).toBe(true);
	});

	test('so does every other answer that is ready before the upload has come', async () => {
		const { s } = await start({ drainSeconds: 0.1, maxBodyBytes: 1000 });
		const { request, cancelled } = endless({ ...AUTH, ...type, 'content-length': '5000' });
		expect((await s.handle(request, 'a')).status).toBe(413);
		expect(cancelled()).toBe(true);
		// An upload that does end is read to its end, and never cut short
		const { promise: rest, resolve: send } = Promise.withResolvers<void>();
		const slow = slowRequest(ONE_SECOND, rest, { authorization: '' });
		const answered = s.handle(slow, 'a');
		setTimeout(send, 30);
		expect((await answered).status).toBe(401);
		expect(slow.bodyUsed).toBe(true);
		expect(await slow.body!.getReader().read()).toEqual({ done: true, value: undefined });
	});
});

describe('stopping, at an awkward moment', () => {
	test('while an upload is still coming: 503 when it has come, not 500, and nothing in the log', async () => {
		const { s } = await start();
		const { promise: rest, resolve: send } = Promise.withResolvers<void>();
		const response = s.handle(slowRequest(ONE_SECOND, rest), 'a');
		await Bun.sleep(20);
		await s.stop();
		send();
		expect(await errorOf(await response)).toMatchObject({ status: 503, code: 'server_busy' });
		expect(logs).toEqual([]);
	});

	test('while the queue is still starting: none is left behind', async () => {
		const s = new SttService({}, { log: (message) => logs.push(message) });
		service = s;
		const starting = s.start();
		await s.stop();
		await starting;
		// (a queue that is there says '' for where it is kept)
		expect(await s.queueFile()).toBeUndefined();
		// and a stopped service does not start again
		await s.start();
		expect(await s.queueFile()).toBeUndefined();
		expect(s.health().ready).toBe(false);
		expect(logs).toEqual([]);
	});

	test('twice: the second call waits for the same end', async () => {
		const { s, engine } = await start({}, { minMs: 300 });
		let closed = false;
		const close = engine.close.bind(engine);
		engine.close = async () => {
			await close();
			await Bun.sleep(60);
			closed = true;
		};
		const first = s.stop();
		await s.stop();
		expect(closed).toBe(true);
		await first;
		expect(logs).toEqual([]);
	});

	/** The real queue, whose stop() stops it and then fails. */
	const failingQueue = async (options: JobQueueOptions): ReturnType<typeof startQueue> => {
		const queue = await startQueue(options);
		return {
			...queue,
			stop: async () => {
				await queue.stop();
				throw new Error('the queue would not close\nand a second line that is not for the log');
			}
		};
	};

	test('when neither the engine nor the queue will close: each says so in the log, and the stop goes on', async () => {
		const s = new SttService({}, { log: (message) => logs.push(message), startQueue: failingQueue });
		await s.start();
		const engine = new MockEngine({ cost: 0 });
		const close = engine.close.bind(engine);
		engine.close = async () => {
			await close();
			throw new Error('a thread would not stop');
		};
		s.setEngine(engine);
		expect(await s.queueFile()).toBe('');
		// Not a rejection: the one would hide the other, and the caller is a signal's handler
		await s.stop();
		expect(logs).toEqual(['stt: the stop failed: a thread would not stop', 'stt: the stop failed: the queue would not close']);
		// (a queue that is there says '' for where it is kept)
		expect(await s.queueFile()).toBeUndefined();
		expect(s.health().ready).toBe(false);
	});

	test('when the queue was still starting, and will not close: it says so in the log, once', async () => {
		const s = new SttService({}, { log: (message) => logs.push(message), startQueue: failingQueue });
		const starting = s.start();
		await s.stop();
		await starting;
		expect(logs).toEqual(['stt: the stop failed: the queue would not close']);
		expect(await s.queueFile()).toBeUndefined();
	});

	test('a log that throws stops nothing', async () => {
		const log = (): void => {
			throw new Error('stdout is closed');
		};
		const s = new SttService({}, { log, startQueue: failingQueue });
		await s.start();
		await s.stop();
		expect(await s.queueFile()).toBeUndefined();
	});
});

describe('the key', () => {
	const expected = {
		status: 401,
		message: 'Update the VocaKey firmware.',
		type: 'invalid_request_error',
		code: 'invalid_api_key'
	};
	/** Base64 of a key that is not the built-in one. */
	const other = (text: string): string => btoa(text);

	test('the key the firmware carries is taken', async () => {
		const { s } = await start();
		const response = await s.handle(formRequest(ONE_SECOND, {}, { headers: { authorization: `Bearer ${KEY}` } }), 'a');
		expect(response.status).toBe(200);
		// However the scheme is spelled
		for (const authorization of [`bearer ${KEY}`, `BEARER   ${KEY}`]) {
			expect((await s.handle(formRequest(ONE_SECOND, {}, { headers: { authorization } }), 'a')).status).toBe(200);
		}
	});

	test('no key: 401, which tells a device to update', async () => {
		const { s, engine } = await start();
		const response = await s.handle(formRequest(ONE_SECOND, {}, { headers: {} }), 'a');
		expect(await errorOf(response)).toEqual(expected);
		expect(response.headers.get('www-authenticate')).toBe('Bearer');
		expect(engine.peak).toBe(0);
	});

	test('a wrong key, in any form: 401', async () => {
		const { s, engine } = await start();
		const wrong = [
			'Bearer sk-not-the-key',
			`Bearer ${KEY}x`,
			`Bearer ${KEY.slice(0, -1)}`,
			`Bearer ${KEY.toUpperCase()}`,
			// The base64 is not the key
			`Bearer ${VOCAKEY_KEY_B64}`,
			`Basic ${btoa(`vocakey:${KEY}`)}`,
			KEY,
			'Bearer',
			'Bearer ',
			''
		];
		for (const authorization of wrong) {
			const response = await s.handle(formRequest(ONE_SECOND, {}, { headers: { authorization } }), 'a');
			expect(await errorOf(response)).toEqual(expected);
		}
		expect(engine.peak).toBe(0);
	});

	test('with two keys set, both are taken, and the built-in one no longer', async () => {
		const [first, second] = ['the first of two', 'and the second'];
		const keys = acceptedKeys(`${other(first)}, ${other(second)}`);
		const { s } = await start({ keys });
		for (const key of [first, second]) {
			const response = await s.handle(formRequest(ONE_SECOND, {}, { headers: { authorization: `Bearer ${key}` } }), 'a');
			expect(response.status).toBe(200);
		}
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(401);
		// The old key beside a new one: a change of key without cutting anyone off
		const both = await start({ keys: acceptedKeys(`${other('a new key')},${VOCAKEY_KEY_B64}`) });
		expect((await both.s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(200);
		const fresh = formRequest(ONE_SECOND, {}, { headers: { authorization: 'Bearer a new key' } });
		expect((await both.s.handle(fresh, 'a')).status).toBe(200);
		await s.stop();
	});

	test('comes before everything else: not ready', async () => {
		const s = new SttService({}, { log: () => {} });
		service = s;
		expect((await s.handle(formRequest(ONE_SECOND, {}, { headers: {} }), 'a')).status).toBe(401);
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(503);
	});

	test("comes before everything else: the address's share, which a request without the key takes none of", async () => {
		const { s } = await start({ perAddress: 1 }, { minMs: 100 });
		const mine = s.handle(formRequest(ONE_SECOND), 'a');
		await until(() => s.health().running === 1);
		// At its limit: with the key 429, without it 401
		expect((await s.handle(formRequest(ONE_SECOND), 'a')).status).toBe(429);
		expect((await s.handle(formRequest(ONE_SECOND, {}, { headers: {} }), 'a')).status).toBe(401);
		expect((await mine).status).toBe(200);
		// And any number of them leave the address free
		const without = Array.from({ length: 5 }, () => s.handle(formRequest(ONE_SECOND, {}, { headers: {} }), 'b'));
		const withKey = s.handle(formRequest(ONE_SECOND), 'b');
		for (const response of await Promise.all(without)) expect(response.status).toBe(401);
		expect((await withKey).status).toBe(200);
	});

	test('comes before everything else: a queue that is full', async () => {
		// No place to wait in, and the one slot at work
		const { s, engine } = await startHeld({ queueMax: 0 });
		const underWay = s.handle(formRequest(ONE_SECOND), 'a');
		await until(() => s.health().running === 1);
		expect((await s.handle(formRequest(ONE_SECOND), 'b')).status).toBe(503);
		expect((await s.handle(formRequest(ONE_SECOND, {}, { headers: {} }), 'b')).status).toBe(401);
		engine.open();
		expect((await underWay).status).toBe(200);
	});

	test('comes before the upload is looked at', async () => {
		const { s, engine } = await start();
		// None of these would get past the form, the size or the WAV check
		const bodies: [BodyInit, Record<string, string>][] = [
			['no form at all', { 'content-type': 'multipart/form-data; boundary=x' }],
			['{"file":"x"}', { 'content-type': 'application/json' }],
			[new Uint8Array(64), { 'content-type': 'multipart/form-data; boundary=x', 'content-length': '99999999' }]
		];
		for (const [body, headers] of bodies) {
			const response = await s.handle(new Request(API, { method: 'POST', body, headers }), 'a');
			expect(await errorOf(response)).toEqual(expected);
		}
		const mp3 = formRequest(new TextEncoder().encode('ID3 an mp3'), { response_format: 'srt' }, { headers: {} });
		expect((await s.handle(mp3, 'a')).status).toBe(401);
		expect(engine.peak).toBe(0);
		expect(s.health()).toEqual({ ready: true, running: 0, waiting: 0 });
	});
});
