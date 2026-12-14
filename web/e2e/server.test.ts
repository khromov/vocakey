// The built server (`bun run build` first; `bun run e2e` does both) with the mock engine, over real HTTP: the API as
// a device and other clients use it, behind the adapter and SvelteKit, beside the site.
import { afterAll, beforeAll, describe, expect, test } from 'bun:test';
import path from 'node:path';
import { MOCK_TEXT } from '#lib/server/stt/mock-engine.ts';
import { VOCAKEY_KEY_B64 } from '#lib/server/stt/key.ts';
import { AUTH, deviceBody, KEY, makeWav, until } from '../tests/helpers.ts';
import { BUILD, form, health, serve, type Site } from './site.ts';

/** The line each transcription leaves in the log, and nothing else of it. */
const TRANSCRIBED = /^stt: \d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ transcribed \d+\.\d s of audio in \d+\.\d\d s \(waited \d+\.\d s\)$/;

const ONE_SECOND = makeWav({ seconds: 1 });

describe('the API on the built server', () => {
	let site: Site;
	beforeAll(async () => {
		site = await serve();
		await until(async () => (await health(site)).ready);
	});
	afterAll(() => site.stop());

	test("the device's request: its form byte for byte, its key, no Origin", async () => {
		const { body, contentType } = deviceBody(makeWav({ seconds: 3 }), 'en');
		const response = await fetch(site.api, { method: 'POST', body, headers: { 'content-type': contentType, ...AUTH } });
		expect(response.status).toBe(200);
		expect(response.headers.get('content-type')).toStartWith('application/json');
		expect(response.headers.get('cache-control')).toBe('no-store');
		expect(await response.json()).toEqual({ text: MOCK_TEXT });
	});

	test('the longest recording the device makes: 120 s', async () => {
		const response = await fetch(site.api, { method: 'POST', headers: AUTH, body: form(makeWav({ seconds: 120 })) });
		expect(response.status).toBe(200);
	});

	test('the response formats', async () => {
		const text = await fetch(site.api, { method: 'POST', headers: AUTH, body: form(ONE_SECOND, { response_format: 'text' }) });
		expect(text.headers.get('content-type')).toBe('text/plain; charset=utf-8');
		expect(await text.text()).toBe(`${MOCK_TEXT}\n`);
		const verbose = await fetch(site.api, {
			method: 'POST',
			headers: AUTH,
			body: form(ONE_SECOND, { response_format: 'verbose_json', language: 'de' })
		});
		expect(await verbose.json()).toEqual({ task: 'transcribe', language: 'de', duration: 1, text: MOCK_TEXT });
		const srt = await fetch(site.api, { method: 'POST', headers: AUTH, body: form(ONE_SECOND, { response_format: 'srt' }) });
		expect(srt.status).toBe(400);
	});

	test('errors in OpenAI\'s shape, by status', async () => {
		const cases: [BodyInit, number, string][] = [
			[form(new TextEncoder().encode('ID3 this is an mp3')), 400, 'unsupported_audio'],
			[form(makeWav({ seconds: 121 })), 413, 'audio_too_long'],
			// Over the API's own limit, under the server's
			[form(new Uint8Array(5 * 1024 * 1024)), 413, 'audio_too_large'],
			[new FormData(), 400, 'missing_file'],
			['{"file": "audio.wav"}', 400, 'not_multipart']
		];
		for (const [body, status, code] of cases) {
			const response = await fetch(site.api, { method: 'POST', headers: AUTH, body });
			expect([code, response.status]).toEqual([code, status]);
			const answer = (await response.json()) as { error: { message: string; type: string; code: string } };
			expect(Object.keys(answer.error)).toEqual(['message', 'type', 'code']);
			expect(answer.error.code).toBe(code);
		}
		// Over what the server reads at all: Bun's own 413, with no body
		const huge = await fetch(site.api, { method: 'POST', headers: AUTH, body: form(new Uint8Array(9 * 1024 * 1024)) }).catch(
			() => undefined
		);
		if (huge) expect(huge.status).toBe(413);
		// Nothing was left behind
		expect(await health(site)).toEqual({ ready: true, running: 0, waiting: 0 });
	});

	test('a Content-Type whose boundary could be read two ways: 400, however many fields the form has', async () => {
		/** 100 fields and the recording, framed by `boundary`: the one Bun's own parser reads in the header. */
		const framed = (boundary: string): string =>
			Array.from({ length: 100 }, (_, i) => `--${boundary}\r\nContent-Disposition: form-data; name="f${i}"\r\n\r\nx\r\n`).join('') +
			`--${boundary}\r\nContent-Disposition: form-data; name="file"; filename="a.wav"\r\n\r\n` +
			`${Buffer.from(ONE_SECOND).toString('latin1')}\r\n--${boundary}--\r\n`;
		for (const [type, boundary] of [
			['multipart/form-data; name="x;boundary=AAA"; boundary=BBB', 'BBB'],
			['multipart/form-data; boundary= xyz', ' xyz']
		]) {
			const body = Buffer.from(framed(boundary), 'latin1');
			const response = await fetch(site.api, { method: 'POST', body, headers: { ...AUTH, 'content-type': type } });
			expect([type, response.status]).toEqual([type, 400]);
			expect(await response.json()).toEqual({
				error: { message: "The form's boundary could not be read.", type: 'invalid_request_error', code: 'bad_boundary' }
			});
		}
		// The same form, framed by a boundary that can be read one way only, is refused for its fields
		const plain = await fetch(site.api, {
			method: 'POST',
			body: Buffer.from(framed('BBB'), 'latin1'),
			headers: { ...AUTH, 'content-type': 'multipart/form-data; boundary=BBB' }
		});
		expect(((await plain.json()) as { error: { code: string } }).error.code).toBe('too_many_fields');
	});

	test('an upload that does not say its length is counted as it comes: over the limit by a field nobody reads, 413', async () => {
		const { body, contentType } = deviceBody(ONE_SECOND);
		const boundary = contentType.split('boundary=')[1];
		const encode = (text: string): Uint8Array => new TextEncoder().encode(text);
		/** The device's form after a prompt of this many MiB, sent a piece at a time: no Content-Length to go by. */
		const chunked = (promptMiB: number): ReadableStream<Uint8Array> => {
			const pieces = [
				encode(`--${boundary}\r\nContent-Disposition: form-data; name="prompt"\r\n\r\n`),
				...Array.from({ length: promptMiB * 16 }, () => new Uint8Array(65536).fill(0x78)),
				encode('\r\n'),
				body
			];
			return new ReadableStream({
				pull(controller) {
					const piece = pieces.shift();
					if (piece) controller.enqueue(piece);
					else controller.close();
				}
			});
		};
		const post = (promptMiB: number): Promise<Response> =>
			fetch(site.api, { method: 'POST', body: chunked(promptMiB), headers: { 'content-type': contentType, ...AUTH } });
		// A second of audio and 5 MiB of prompt: under what the server reads at all, over the API's limit
		const large = await post(5);
		expect(large.status).toBe(413);
		expect(((await large.json()) as { error: { code: string } }).error.code).toBe('audio_too_large');
		// With 1 MiB of prompt it is under the limit, and taken
		expect((await post(1)).status).toBe(200);
		expect(await health(site)).toEqual({ ready: true, running: 0, waiting: 0 });
	});

	test('without the key: 401, whatever else is sent; the health check needs none', async () => {
		const expected = {
			error: { message: 'Update the VocaKey firmware.', type: 'invalid_request_error', code: 'invalid_api_key' }
		};
		const tries: Record<string, string>[] = [
			{},
			{ authorization: 'Bearer sk-some-other-key' },
			{ authorization: `Bearer ${VOCAKEY_KEY_B64}` },
			{ authorization: `Basic ${btoa(`vocakey:${KEY}`)}` }
		];
		for (const headers of tries) {
			const response = await fetch(site.api, { method: 'POST', headers, body: form(makeWav({ seconds: 3 })) });
			expect(response.status).toBe(401);
			expect(response.headers.get('cache-control')).toBe('no-store');
			expect(await response.json()).toEqual(expected);
		}
		// Not even a form: the key is asked for first
		const junk = await fetch(site.api, { method: 'POST', body: 'junk' });
		expect(junk.status).toBe(401);
		expect((await fetch(`${site.origin}/v1/health`)).status).toBe(200);
		expect(await health(site)).toEqual({ ready: true, running: 0, waiting: 0 });
	});

	test('whoami, with no proxy named: the connection\'s own address, whatever a header claims', async () => {
		const response = await fetch(`${site.origin}/v1/whoami`, { headers: { 'x-forwarded-for': '203.0.113.5' } });
		expect(response.status).toBe(200);
		expect(response.headers.get('cache-control')).toBe('no-store');
		const who = (await response.json()) as { address: string; forwarded_for: string | null };
		expect(Object.keys(who)).toEqual(['address', 'forwarded_for']);
		// This machine, as the connection gives it
		expect(who.address).toMatch(/^(::ffff:)?127\.0\.0\.1$/);
		// Shown as it arrived, and not believed
		expect(who.forwarded_for).toBe('203.0.113.5');
		const plain = (await (await fetch(`${site.origin}/v1/whoami`)).json()) as { forwarded_for: string | null };
		expect(plain.forwarded_for).toBeNull();
		expect((await fetch(`${site.origin}/v1/whoami`, { method: 'POST' })).status).toBe(405);
	});

	test('other methods, and the health check', async () => {
		const got = await fetch(site.api);
		expect(got.status).toBe(405);
		expect(got.headers.get('allow')).toBe('POST');
		const response = await fetch(`${site.origin}/v1/health`);
		expect(response.headers.get('cache-control')).toBe('no-store');
		expect(await response.json()).toEqual({ ready: true, running: 0, waiting: 0 });
		expect((await fetch(`${site.origin}/v1/health`, { method: 'POST' })).status).toBe(405);
	});

	test('the site is served beside it', async () => {
		const home = await fetch(`${site.origin}/`);
		expect(home.status).toBe(200);
		expect(home.headers.get('cache-control')).toBe('no-cache');
		expect(await home.text()).toContain('VocaKey');
		for (const page of ['/docs/', '/docs/hardware/', '/docs/getting-started/', '/og/', '/placeholder/']) {
			const response = await fetch(site.origin + page);
			expect([page, response.status]).toEqual([page, 200]);
			expect(response.headers.get('content-type')).toStartWith('text/html');
		}
		const moved = await fetch(`${site.origin}/docs/hardware`, { redirect: 'manual' });
		expect([moved.status, moved.headers.get('location')]).toEqual([308, './hardware/']);
		expect((await fetch(`${site.origin}/nothing-here/`)).status).toBe(404);
	});

	test('the log has a line for each transcription and nothing else of a request', async () => {
		const lines = site.log().trim().split('\n');
		expect(lines[0]).toStartWith('Listening on ');
		expect(lines[1]).toMatch(/^stt: ready after [\d.]+ s: mock engine, 1 at a time$/);
		const rest = lines.slice(2);
		expect(rest.length).toBeGreaterThan(0);
		for (const line of rest) expect(line).toMatch(TRANSCRIBED);
	});
});

describe('the queue, one address and a client that leaves', () => {
	// Behind a proxy, as in production; two slots, and every transcription takes 600 ms
	let site: Site;
	beforeAll(async () => {
		site = await serve({ ADDRESS_HEADER: 'X-Forwarded-For', XFF_DEPTH: '1', STT_SLOTS: '2', STT_MOCK_COST: '0.6' });
		await until(async () => (await health(site)).ready);
	});
	afterAll(() => site.stop());

	const post = (address: string | undefined, signal?: AbortSignal): Promise<Response> =>
		fetch(site.api, {
			method: 'POST',
			body: form(ONE_SECOND),
			signal,
			headers: address ? { ...AUTH, 'x-forwarded-for': address } : AUTH
		});

	test('two at a time, the rest wait', async () => {
		const all = ['198.51.100.1', '198.51.100.2', '198.51.100.3', '198.51.100.4'].map((address) => post(address));
		await until(async () => {
			const now = await health(site);
			return now.running === 2 && now.waiting === 2;
		});
		for (const response of await Promise.all(all)) expect(response.status).toBe(200);
		expect(await health(site)).toEqual({ ready: true, running: 0, waiting: 0 });
	});

	test('one address has two in flight at most; the address is the last the proxy added', async () => {
		// What a client writes into the header itself comes first, and does not count
		const mine = [post('203.0.113.5'), post('10.0.0.1, 203.0.113.5')];
		await until(async () => (await health(site)).running === 2);
		const third = await post('10.9.9.9, 203.0.113.5');
		expect(third.status).toBe(429);
		expect(((await third.json()) as { error: { code: string } }).error.code).toBe('rate_limit_exceeded');
		const other = await post('203.0.113.6');
		expect(other.status).toBe(200);
		for (const response of await Promise.all(mine)) expect(response.status).toBe(200);
		expect((await post('203.0.113.5')).status).toBe(200);
	});

	test('a request with no address from the proxy is still served', async () => {
		expect((await post(undefined)).status).toBe(200);
	});

	test('whoami, behind the proxy: the address the proxy added, last in the header', async () => {
		const whoami = async (forwarded?: string): Promise<unknown> => {
			const response = await fetch(`${site.origin}/v1/whoami`, {
				headers: forwarded === undefined ? {} : { 'x-forwarded-for': forwarded }
			});
			expect(response.status).toBe(200);
			expect(response.headers.get('cache-control')).toBe('no-store');
			return response.json();
		};
		// As CapRover's nginx sends it: the client's address alone
		expect(await whoami('203.0.113.5')).toEqual({
			address: '203.0.113.5',
			forwarded_for: '203.0.113.5'
		});
		// What the client wrote into the header itself comes first; nginx adds the address it saw after it
		expect(await whoami('10.0.0.1, 198.51.100.9, 203.0.113.5')).toEqual({
			address: '203.0.113.5',
			forwarded_for: '10.0.0.1, 198.51.100.9, 203.0.113.5'
		});
		// The header the server is told to read is not there (the image run with no proxy): no address
		expect(await whoami()).toEqual({ address: null, forwarded_for: null });
		// It needs no key, and counts for nothing
		expect(await health(site)).toEqual({ ready: true, running: 0, waiting: 0 });
	});

	test('the log has no address in it', () => {
		for (const address of ['203.0.113.5', '198.51.100', '2001:db8', '192.0.2.']) expect(site.log()).not.toContain(address);
		for (const line of site.log().trim().split('\n').slice(2)) expect(line).toMatch(TRANSCRIBED);
	});

	test('a client that hangs up while it waits leaves the queue', async () => {
		const busy = [post('192.0.2.1'), post('192.0.2.2')];
		await until(async () => (await health(site)).running === 2);
		const leaving = new AbortController();
		const left = post('192.0.2.3', leaving.signal).catch((error: Error) => error.name);
		await until(async () => (await health(site)).waiting === 1);
		leaving.abort();
		expect(await left).toBe('AbortError');
		await until(async () => (await health(site)).waiting === 0);
		// Only the two that were under way were transcribed
		expect((await health(site)).running).toBe(2);
		for (const response of await Promise.all(busy)) expect(response.status).toBe(200);
		expect(await health(site)).toEqual({ ready: true, running: 0, waiting: 0 });
	});
});

describe("the queue's limit, on the built server", () => {
	const busy = { error: { message: 'VocaKey server is busy. Try again soon.', type: 'server_error', code: 'server_busy' } };

	test('a burst of 30 at once: one is transcribed, 20 wait, and 9 get 503 at once', async () => {
		// Behind a proxy, as in production, and with the defaults: one slot, 20 places to wait in. A transcription
		// takes 10 s here, far longer than a burst takes to arrive: whatever is answered before that waited for none
		const site = await serve({ ADDRESS_HEADER: 'X-Forwarded-For', XFF_DEPTH: '1', STT_MOCK_COST: '10' });
		try {
			await until(async () => (await health(site)).ready);
			const post = (n: number, wav: Uint8Array<ArrayBuffer>, signal?: AbortSignal): Promise<Response> =>
				fetch(site.api, {
					method: 'POST',
					body: form(wav),
					signal,
					// Each from an address of its own
					headers: { ...AUTH, 'x-forwarded-for': `198.51.100.${n}` }
				});
			const leaving = new AbortController();
			const refused: { body: unknown; retryAfter: number }[] = [];
			const others: number[] = [];
			const all = Array.from({ length: 30 }, (_, i) =>
				post(i + 1, ONE_SECOND, leaving.signal).then(
					async (response) => {
						if (response.status !== 503) return void others.push(response.status);
						refused.push({ body: await response.json(), retryAfter: Number(response.headers.get('retry-after')) });
					},
					// Hung up, below
					() => {}
				)
			);
			await until(async () => {
				const now = await health(site);
				return refused.length === 9 && now.running === 1 && now.waiting === 20;
			}, 8000);
			// And it stays so: the other 21 are in, and none of them is answered yet
			await Bun.sleep(100);
			expect(await health(site)).toEqual({ ready: true, running: 1, waiting: 20 });
			expect(refused.length).toBe(9);
			expect(others).toEqual([]);
			for (const answer of refused) {
				expect(answer.body).toEqual(busy);
				expect(answer.retryAfter).toBeGreaterThan(0);
			}

			// The 21 hang up: the queue is empty, and a recording is taken again
			leaving.abort();
			await Promise.all(all);
			await until(async () => {
				const now = await health(site);
				return now.running === 0 && now.waiting === 0;
			});
			expect((await post(40, makeWav({ seconds: 0.05 }))).status).toBe(200);
			expect(others).toEqual([]);
			// The refusals and the hang-ups leave nothing; the one transcription its line
			const lines = site.log().trim().split('\n').slice(2);
			expect(lines.length).toBe(1);
			expect(lines[0]).toMatch(TRANSCRIBED);
		} finally {
			await site.stop();
		}
	});

	test('STT_QUEUE_MAX=0: nobody waits, and a recording is taken again when the slot is free', async () => {
		// A second of audio takes 3 s: room to ask twice while the first is at work
		const site = await serve({ STT_QUEUE_MAX: '0', STT_MOCK_COST: '3' });
		try {
			await until(async () => (await health(site)).ready);
			const post = (wav: Uint8Array<ArrayBuffer>): Promise<Response> =>
				fetch(site.api, { method: 'POST', headers: AUTH, body: form(wav) });
			const first = post(ONE_SECOND);
			await until(async () => (await health(site)).running === 1);
			const refused = await post(ONE_SECOND);
			expect(refused.status).toBe(503);
			expect(Number(refused.headers.get('retry-after'))).toBeGreaterThan(0);
			expect(await refused.json()).toEqual(busy);
			// At once: the one ahead of it is still at work
			expect(await health(site)).toEqual({ ready: true, running: 1, waiting: 0 });
			expect((await first).status).toBe(200);
			expect((await post(makeWav({ seconds: 0.05 }))).status).toBe(200);
		} finally {
			await site.stop();
		}
	});
});

describe('the settings, on the built server', () => {
	test('VOCAKEY_KEYS: the keys it names are taken, and the built-in one no longer', async () => {
		const [first, second] = ['a key for the change', 'the one after it'];
		const site = await serve({ VOCAKEY_KEYS: `${btoa(first)},${btoa(second)}` });
		try {
			await until(async () => (await health(site)).ready);
			const post = (key: string): Promise<Response> =>
				fetch(site.api, { method: 'POST', headers: { authorization: `Bearer ${key}` }, body: form(ONE_SECOND) });
			expect((await post(first)).status).toBe(200);
			expect((await post(second)).status).toBe(200);
			expect((await post(KEY)).status).toBe(401);
			// Nothing of them in the log
			for (const secret of [first, second, btoa(first), btoa(second), KEY, VOCAKEY_KEY_B64]) {
				expect(site.log()).not.toContain(secret);
			}
		} finally {
			await site.stop();
		}
	});

	test('a setting that cannot be used stops the server at its start', async () => {
		for (const [name, value] of [
			['STT_SLOTS', 'many'],
			['STT_QUEUE_MAX', '-1']
		]) {
			const child = Bun.spawn(['bun', path.join(BUILD, 'index.js')], {
				env: { ...process.env, STT_ENGINE: 'mock', [name]: value, PORT: '0', HOST: '127.0.0.1' },
				stdout: 'pipe',
				stderr: 'pipe'
			});
			const [code, errors] = await Promise.all([child.exited, new Response(child.stderr).text()]);
			expect(code).not.toBe(0);
			expect(errors).toContain(`${name}=${value}`);
		}
	});
});
