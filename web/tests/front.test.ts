// The front around the adapter's server: the cache rule, the charset, and the firmware folder, over real HTTP.
import { afterAll, beforeAll, describe, expect, spyOn, test } from 'bun:test';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import { encodingFor, finish, front, type ServeOptions } from '#lib/server/front.ts';

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vocakey-front-'));
const firmwareDir = path.join(dir, 'firmware');
const APP = new Uint8Array(40_000).map((_, i) => (i * 31) % 251);
const BOOT = new Uint8Array(3_000).map((_, i) => (i * 7) % 256);

let server: ReturnType<typeof Bun.serve>;
let origin: string;
/** How often the stand-in for the adapter was asked. */
let asked = 0;

/** What adapter-bun gives Bun.serve, in small: a table of files, and a handler for the rest. */
function adapter(): ServeOptions {
	const page = (request: Request): Response =>
		new Response('<h1>page</h1>', {
			headers: { 'content-type': 'text/html;charset=utf-8', etag: '"page"', 'x-url': request.url }
		});
	return {
		port: 0,
		hostname: '127.0.0.1',
		routes: {
			'/': { GET: page },
			'/docs': { GET: () => new Response(null, { status: 308, headers: { location: './docs/' } }) },
			'/favicon.svg': { GET: () => new Response('<svg/>', { headers: { 'content-type': 'image/svg+xml' } }) },
			'/_app/immutable/a.js': {
				GET: new Response('export {}', {
					headers: { 'content-type': 'text/javascript;charset=utf-8', 'cache-control': 'public,max-age=31536000,immutable' }
				})
			},
			'/moved': { GET: new Response(null, { status: 308, headers: { location: '/' } }) },
			// As if the firmware had been in static/ when the site was built
			'/firmware/app.bin': { GET: () => new Response('the adapter has an old copy') }
		},
		fetch: async (request: Request) => {
			asked++;
			const { pathname } = new URL(request.url);
			// Its lookup of the files it serves itself, which has the firmware that was in static/ when it was built
			if ((request.method === 'GET' || request.method === 'HEAD') && pathname.includes('/firmware/')) {
				return new Response('the adapter has an old copy');
			}
			if (pathname === '/v1/health') {
				return Response.json({ ready: true }, { headers: { 'cache-control': 'no-store' } });
			}
			if (pathname === '/plain') return new Response('plain', { headers: { 'content-type': 'text/plain' } });
			if (pathname === '/upstream') return fetch(`${origin}/`);
			return new Response('<h1>404</h1>', { status: 404, headers: { 'content-type': 'text/html' } });
		}
	};
}

beforeAll(() => {
	fs.mkdirSync(firmwareDir);
	fs.writeFileSync(path.join(firmwareDir, 'app.bin'), APP);
	fs.writeFileSync(path.join(firmwareDir, 'app.bin.gz'), zlib.gzipSync(APP));
	fs.writeFileSync(path.join(firmwareDir, 'app.bin.br'), zlib.brotliCompressSync(APP));
	fs.writeFileSync(path.join(firmwareDir, 'boot.bin'), BOOT);
	fs.writeFileSync(path.join(firmwareDir, 'gone.bin'), BOOT);
	// One that the tests write again under the running server
	fs.writeFileSync(path.join(firmwareDir, 'part.bin'), APP);
	fs.writeFileSync(path.join(firmwareDir, 'part.bin.gz'), zlib.gzipSync(APP));
	fs.writeFileSync(path.join(firmwareDir, 'part.bin.br'), zlib.brotliCompressSync(APP));
	for (const name of ['poison.bin', 'copied.bin']) {
		fs.writeFileSync(path.join(firmwareDir, name), APP);
		fs.writeFileSync(path.join(firmwareDir, `${name}.gz`), zlib.gzipSync(APP));
		fs.writeFileSync(path.join(firmwareDir, `${name}.br`), zlib.brotliCompressSync(APP));
	}
	fs.writeFileSync(path.join(firmwareDir, '.hidden'), 'no');
	fs.writeFileSync(path.join(firmwareDir, 'odd name.bin'), 'no');
	fs.mkdirSync(path.join(firmwareDir, 'folder.bin'));
	fs.writeFileSync(path.join(dir, 'secret.txt'), 'outside the folder');
	server = Bun.serve(front(adapter(), { base: '', firmwareDir }) as Parameters<typeof Bun.serve>[0]);
	origin = `http://127.0.0.1:${server.port}`;
});

afterAll(async () => {
	await server.stop(true);
	fs.rmSync(dir, { recursive: true, force: true });
});

/** Without the client's own unpacking, to see what was sent. */
const ask = (at: string, pathname: string, headers: Record<string, string> = {}, method = 'GET'): Promise<Response> =>
	fetch(at + pathname, { method, headers: { 'accept-encoding': 'identity', ...headers }, redirect: 'manual', decompress: false });
const get = (pathname: string, headers: Record<string, string> = {}, method = 'GET'): Promise<Response> =>
	ask(origin, pathname, headers, method);

/** A server of its own on a folder, as if this one's had started again, while `use` runs. */
async function restarted(folder: string, use: (at: string) => Promise<void>): Promise<void> {
	const other = Bun.serve(front(adapter(), { base: '', firmwareDir: folder }) as Parameters<typeof Bun.serve>[0]);
	try {
		await use(`http://127.0.0.1:${other.port}`);
	} finally {
		await other.stop(true);
	}
}
const packers = [
	['br', 'br', zlib.brotliCompressSync, zlib.brotliDecompressSync],
	['gz', 'gzip', zlib.gzipSync, zlib.gunzipSync]
] as const;

describe('every response', () => {
	test('is asked about again before it is used from a cache, unless it says otherwise', async () => {
		for (const pathname of ['/', '/docs', '/favicon.svg', '/moved', '/plain', '/nowhere', '/upstream']) {
			expect((await get(pathname)).headers.get('cache-control')).toBe('no-cache');
		}
		expect((await get('/_app/immutable/a.js')).headers.get('cache-control')).toBe('public,max-age=31536000,immutable');
		expect((await get('/v1/health')).headers.get('cache-control')).toBe('no-store');
	});

	test('says utf-8 when it is text', async () => {
		expect((await get('/')).headers.get('content-type')).toBe('text/html;charset=utf-8');
		expect((await get('/favicon.svg')).headers.get('content-type')).toBe('image/svg+xml; charset=utf-8');
		expect((await get('/plain')).headers.get('content-type')).toBe('text/plain; charset=utf-8');
		expect((await get('/nowhere')).headers.get('content-type')).toBe('text/html; charset=utf-8');
		expect((await get('/firmware/app.bin')).headers.get('content-type')).toBe('application/octet-stream');
	});

	test('keeps its status, its body and its other headers', async () => {
		const page = await get('/');
		expect([page.status, page.headers.get('etag'), await page.text()]).toEqual([200, '"page"', '<h1>page</h1>']);
		const moved = await get('/docs');
		expect([moved.status, moved.headers.get('location')]).toEqual([308, './docs/']);
		const missing = await get('/nowhere');
		expect([missing.status, await missing.text()]).toEqual([404, '<h1>404</h1>']);
		// One whose headers cannot be changed
		const passed = await get('/upstream');
		expect([passed.status, await passed.text()]).toEqual([200, '<h1>page</h1>']);
	});

	test('names no server', async () => {
		for (const pathname of ['/', '/nowhere', '/firmware/app.bin', '/_app/immutable/a.js']) {
			const { headers } = await get(pathname);
			expect(headers.get('server')).toBeNull();
			expect(headers.get('x-powered-by')).toBeNull();
		}
	});

	test('finish leaves a response that needs nothing alone', () => {
		const response = new Response('x', { headers: { 'cache-control': 'no-store', 'content-type': 'image/png' } });
		expect(finish(response)).toBe(response);
	});
});

describe('the firmware', () => {
	test('is served from its folder as it is, whatever the adapter has', async () => {
		const before = asked;
		const response = await get('/firmware/app.bin');
		expect(response.status).toBe(200);
		expect(new Uint8Array(await response.arrayBuffer())).toEqual(APP);
		expect(response.headers.get('cache-control')).toBe('no-cache');
		expect(response.headers.get('content-length')).toBe(String(APP.length));
		expect(response.headers.get('content-encoding')).toBeNull();
		expect(response.headers.get('vary')).toBe('accept-encoding');
		expect(response.headers.get('etag')).toMatch(/^"[0-9a-f]{16}"$/);
		expect(response.headers.get('content-disposition')).toBe('attachment; filename="app.bin"');
		expect(Number.isFinite(Date.parse(response.headers.get('last-modified') ?? ''))).toBe(true);
		expect(asked).toBe(before);
	});

	test('compressed, when there is a copy the client takes', async () => {
		const br = await get('/firmware/app.bin', { 'accept-encoding': 'gzip, deflate, br, zstd' });
		expect(br.headers.get('content-encoding')).toBe('br');
		expect(new Uint8Array(zlib.brotliDecompressSync(await br.arrayBuffer()))).toEqual(APP);
		expect(br.headers.get('content-disposition')).toBe('attachment; filename="app.bin"');

		const gzip = await get('/firmware/app.bin', { 'accept-encoding': 'gzip' });
		expect(gzip.headers.get('content-encoding')).toBe('gzip');
		expect(new Uint8Array(zlib.gunzipSync(await gzip.arrayBuffer()))).toEqual(APP);
		// Each has its own ETag
		const tags = new Set([br, gzip, await get('/firmware/app.bin')].map((r) => r.headers.get('etag')));
		expect(tags.size).toBe(3);

		// One with no copies
		const boot = await get('/firmware/boot.bin', { 'accept-encoding': 'br, gzip' });
		expect(boot.headers.get('content-encoding')).toBeNull();
		expect(boot.headers.get('vary')).toBeNull();
		expect(new Uint8Array(await boot.arrayBuffer())).toEqual(BOOT);
	});

	test('as a browser fetches it, unpacked', async () => {
		const response = await fetch(`${origin}/firmware/app.bin`);
		expect(new Uint8Array(await response.arrayBuffer())).toEqual(APP);
	});

	test('304 when the client has it', async () => {
		const first = await get('/firmware/app.bin', { 'accept-encoding': 'br' });
		const etag = first.headers.get('etag')!;
		const again = await get('/firmware/app.bin', { 'accept-encoding': 'br', 'if-none-match': etag });
		expect(again.status).toBe(304);
		expect(again.headers.get('cache-control')).toBe('no-cache');
		expect(again.headers.get('etag')).toBe(etag);
		expect(await again.text()).toBe('');
		// Another copy's tag is not this one's
		const other = await get('/firmware/app.bin', { 'accept-encoding': 'gzip', 'if-none-match': etag });
		expect(other.status).toBe(200);
		const since = await get('/firmware/app.bin', { 'if-modified-since': first.headers.get('last-modified')! });
		expect(since.status).toBe(304);
		const old = await get('/firmware/app.bin', { 'if-modified-since': 'Thu, 01 Jan 2015 00:00:00 GMT' });
		expect(old.status).toBe(200);
		// That date and no other: a later one is not the file's either
		const later = new Date(Date.parse(first.headers.get('last-modified')!) + 86_400_000).toUTCString();
		expect((await get('/firmware/app.bin', { 'if-modified-since': later })).status).toBe(200);
	});

	test('a range of the file as it is, whatever the client takes', async () => {
		const first = await get('/firmware/app.bin');
		const part = await get('/firmware/app.bin', { range: 'bytes=100-199', 'accept-encoding': 'br, gzip' });
		expect(part.status).toBe(206);
		expect(part.headers.get('content-range')).toBe(`bytes 100-199/${APP.length}`);
		expect(part.headers.get('content-encoding')).toBeNull();
		expect(part.headers.get('etag')).toBe(first.headers.get('etag'));
		expect(part.headers.get('cache-control')).toBe('no-cache');
		expect(new Uint8Array(await part.arrayBuffer())).toEqual(APP.slice(100, 200));
	});

	test('a file written again under the server is sent with validators of its own', async () => {
		const file = path.join(firmwareDir, 'part.bin');
		const before = await get('/firmware/part.bin');
		const etag = before.headers.get('etag')!;
		const lastModified = before.headers.get('last-modified')!;
		expect(new Uint8Array(await before.arrayBuffer())).toEqual(APP);

		// The same size, other bytes, a later time: its copies are now of an earlier file
		const later = APP.map((byte) => byte ^ 0xff);
		const when = Math.trunc(Date.now() / 1000) + 60;
		fs.writeFileSync(file, later);
		fs.utimesSync(file, when, when);

		const changed = await get('/firmware/part.bin', { 'if-none-match': etag });
		expect(changed.status).toBe(200);
		expect(new Uint8Array(await changed.arrayBuffer())).toEqual(later);
		const newTag = changed.headers.get('etag')!;
		expect(newTag).toMatch(/^"[0-9a-f]{16}"$/);
		expect(newTag).not.toBe(etag);
		expect(Date.parse(changed.headers.get('last-modified')!)).toBe(when * 1000);
		expect((await get('/firmware/part.bin', { 'if-modified-since': lastModified })).status).toBe(200);
		expect((await get('/firmware/part.bin', { 'if-none-match': newTag })).status).toBe(304);

		// Not the copies, which are of the file as it was: the file, to a client that takes them
		const packed = await get('/firmware/part.bin', { 'accept-encoding': 'br, gzip' });
		expect(packed.headers.get('content-encoding')).toBeNull();
		expect(packed.headers.get('vary')).toBeNull();
		expect(new Uint8Array(await packed.arrayBuffer())).toEqual(later);

		// A range is of the bytes there now
		const range = await get('/firmware/part.bin', { range: 'bytes=0-9' });
		expect(range.status).toBe(206);
		expect(range.headers.get('etag')).toBe(newTag);
		expect(new Uint8Array(await range.arrayBuffer())).toEqual(later.slice(0, 10));

		// Copies made again, of this file, wait for the server's next start: until then nothing says what they are of
		for (const [suffix, , pack] of packers) {
			fs.writeFileSync(`${file}.${suffix}`, pack(later));
			fs.utimesSync(`${file}.${suffix}`, when, when);
		}
		const remade = await get('/firmware/part.bin', { 'accept-encoding': 'br' });
		expect(remade.headers.get('content-encoding')).toBeNull();
		expect(remade.headers.get('etag')).toBe(newTag);
		await restarted(firmwareDir, async (at) => {
			const br = await ask(at, '/firmware/part.bin', { 'accept-encoding': 'br' });
			expect(br.headers.get('content-encoding')).toBe('br');
			expect(br.headers.get('etag')).toBe(`${newTag.slice(0, -1)}-br"`);
			expect(new Uint8Array(zlib.brotliDecompressSync(await br.arrayBuffer()))).toEqual(later);
		});

		// Other bytes again, with the same size and the same time: still seen. Linux stamps a change by the clock's
		// tick, so not in the same one as the last
		await Bun.sleep(50);
		fs.writeFileSync(file, APP);
		fs.utimesSync(file, when, when);
		const again = await get('/firmware/part.bin', { 'if-none-match': newTag });
		expect(again.status).toBe(200);
		expect(again.headers.get('etag')).toBe(etag);
		expect(new Uint8Array(await again.arrayBuffer())).toEqual(APP);
	});

	test('a file put in place under an earlier time goes without the copies, old or made again', async () => {
		const file = path.join(firmwareDir, 'poison.bin');
		const tags = new Map<string, string>();
		for (const [, encoding] of packers) {
			const response = await get('/firmware/poison.bin', { 'accept-encoding': encoding });
			expect(response.headers.get('content-encoding')).toBe(encoding);
			tags.set(encoding, response.headers.get('etag')!);
		}

		// As cp -p, rsync -a or tar put a file in place: other bytes, under a time before its copies'
		const other = APP.map((byte) => (byte + 1) % 256);
		const then = 1_600_000_000;
		fs.writeFileSync(`${file}.new`, other);
		fs.utimesSync(`${file}.new`, then, then);
		fs.renameSync(`${file}.new`, file);
		let tag = '';
		for (const [, encoding] of packers) {
			const asked = { 'accept-encoding': encoding, 'if-none-match': tags.get(encoding)! };
			const response = await get('/firmware/poison.bin', asked);
			expect([encoding, response.status, response.headers.get('content-encoding')]).toEqual([encoding, 200, null]);
			expect(new Uint8Array(await response.arrayBuffer())).toEqual(other);
			tag = response.headers.get('etag')!;
			expect(tags.get(encoding)!.startsWith(tag.slice(0, -1))).toBe(false);
		}

		// Its copies made again, under the same time: not sent either, so no client gets a copy's tag for this file
		// until the server starts again, and then the copies are of what is there
		for (const [suffix, , pack] of packers) {
			fs.writeFileSync(`${file}.${suffix}`, pack(other));
			fs.utimesSync(`${file}.${suffix}`, then, then);
		}
		for (const [suffix, encoding] of packers) {
			const copyTag = `${tag.slice(0, -1)}-${suffix}"`;
			const response = await get('/firmware/poison.bin', { 'accept-encoding': encoding, 'if-none-match': copyTag });
			expect([encoding, response.status, response.headers.get('content-encoding')]).toEqual([encoding, 200, null]);
			expect(new Uint8Array(await response.arrayBuffer())).toEqual(other);
		}
		await restarted(firmwareDir, async (at) => {
			for (const [suffix, encoding, , unpack] of packers) {
				const response = await ask(at, '/firmware/poison.bin', { 'accept-encoding': encoding });
				expect(response.headers.get('content-encoding')).toBe(encoding);
				expect(response.headers.get('etag')).toBe(`${tag.slice(0, -1)}-${suffix}"`);
				expect(new Uint8Array(unpack(new Uint8Array(await response.arrayBuffer())))).toEqual(other);
			}
		});
	});

	test('a copy that changed takes the copies away from its file, which goes as it is', async () => {
		const first = await get('/firmware/copied.bin');
		fs.writeFileSync(path.join(firmwareDir, 'copied.bin.gz'), zlib.gzipSync(BOOT));
		for (const [, encoding] of packers) {
			const response = await get('/firmware/copied.bin', { 'accept-encoding': encoding });
			expect([encoding, response.headers.get('content-encoding')]).toEqual([encoding, null]);
			expect(response.headers.get('etag')).toBe(first.headers.get('etag'));
			expect(new Uint8Array(await response.arrayBuffer())).toEqual(APP);
		}
	});

	test('HEAD', async () => {
		const head = await get('/firmware/app.bin', {}, 'HEAD');
		expect(head.status).toBe(200);
		expect(head.headers.get('content-length')).toBe(String(APP.length));
		expect(head.headers.get('cache-control')).toBe('no-cache');
		expect(await head.text()).toBe('');
	});

	test('only files of the folder, by plain names', async () => {
		for (const pathname of [
			'/firmware/none.bin',
			'/firmware/app.bin.gz',
			'/firmware/app.bin.br',
			'/firmware/.hidden',
			'/firmware/odd%20name.bin',
			'/firmware/folder.bin',
			'/firmware/',
			'/firmware/..%2Fsecret.txt',
			'/firmware/%2e%2e/secret.txt',
			'/firmware/%zz'
		]) {
			const response = await get(pathname);
			// The front's, never the adapter's. The client itself sends the one with %2e%2e as /secret.txt
			const body = pathname.includes('%2e') ? '<h1>404</h1>' : 'Not found';
			expect([pathname, response.status, await response.text()]).toEqual([pathname, 404, body]);
			expect(response.headers.get('cache-control')).toBe('no-cache');
		}
		// Other methods are the adapter's to answer, which serves files to GET and HEAD alone
		const post = await get('/firmware/app.bin', {}, 'POST');
		expect([post.status, await post.text()]).toEqual([404, '<h1>404</h1>']);
	});

	test('a file gone from the folder is not there, whatever the adapter has', async () => {
		expect((await get('/firmware/gone.bin')).status).toBe(200);
		fs.rmSync(path.join(firmwareDir, 'gone.bin'));
		for (const method of ['GET', 'HEAD']) {
			const response = await get('/firmware/gone.bin', {}, method);
			expect([method, response.status]).toEqual([method, 404]);
		}
		expect(await (await get('/firmware/gone.bin')).text()).toBe('Not found');
	});

	test('under a base path', async () => {
		const options = front(adapter(), { base: '/site', firmwareDir });
		const based = Bun.serve({ ...options, port: 0 } as Parameters<typeof Bun.serve>[0]);
		try {
			const inside = await fetch(`http://127.0.0.1:${based.port}/site/firmware/boot.bin`);
			expect(new Uint8Array(await inside.arrayBuffer())).toEqual(BOOT);
			// Outside the base the adapter's own entry stands
			const outside = await fetch(`http://127.0.0.1:${based.port}/firmware/app.bin`);
			expect(await outside.text()).toBe('the adapter has an old copy');
		} finally {
			await based.stop(true);
		}
	});

	test('a file that cannot be read is not served, and is logged by name; the others are', async () => {
		const odd = path.join(dir, 'odd');
		fs.mkdirSync(odd);
		fs.writeFileSync(path.join(odd, 'good.bin'), BOOT);
		fs.writeFileSync(path.join(odd, 'good.bin.br'), zlib.brotliCompressSync(BOOT));
		fs.symlinkSync('good.bin.gz', path.join(odd, 'good.bin.gz'));
		fs.writeFileSync(path.join(odd, 'locked.bin'), BOOT);
		fs.chmodSync(path.join(odd, 'locked.bin'), 0);
		fs.symlinkSync('loop.bin', path.join(odd, 'loop.bin'));
		fs.symlinkSync('nowhere.bin', path.join(odd, 'gone.bin'));
		fs.mkdirSync(path.join(odd, 'folder.bin'));
		const logged = spyOn(console, 'error').mockImplementation(() => {});
		// Root reads a file whatever its mode
		const locked = process.getuid?.() !== 0;
		let served: ReturnType<typeof Bun.serve> | undefined;
		try {
			served = Bun.serve(front(adapter(), { base: '', firmwareDir: odd }) as Parameters<typeof Bun.serve>[0]);
			const at = (name: string): Promise<Response> => fetch(`http://127.0.0.1:${served!.port}/firmware/${name}`);
			expect(new Uint8Array(await (await at('good.bin')).arrayBuffer())).toEqual(BOOT);
			// A copy that cannot be looked at is not sent; the other one is
			const origin = `http://127.0.0.1:${served.port}`;
			const gzip = await ask(origin, '/firmware/good.bin', { 'accept-encoding': 'gzip' });
			expect([gzip.status, gzip.headers.get('content-encoding')]).toEqual([200, null]);
			expect(new Uint8Array(await gzip.arrayBuffer())).toEqual(BOOT);
			const br = await ask(origin, '/firmware/good.bin', { 'accept-encoding': 'gzip, br' });
			expect(br.headers.get('content-encoding')).toBe('br');
			const bad = ['loop.bin', 'gone.bin', 'folder.bin', ...(locked ? ['locked.bin'] : [])];
			for (let round = 0; round < 2; round++) {
				for (const name of bad) {
					const response = await at(name);
					expect([name, response.status, await response.text()]).toEqual([name, 404, 'Not found']);
				}
			}
			// Once each, however often it is asked for. A link to nothing is a file that is not there
			const lines = logged.mock.calls.map((call) => String(call[0]));
			for (const name of ['loop.bin', 'good.bin.gz', ...(locked ? ['locked.bin'] : [])]) {
				expect(lines.filter((line) => line.startsWith(`firmware: ${name} is not served: `))).toHaveLength(1);
			}
			expect(lines).toHaveLength(locked ? 3 : 2);
			expect((await at('good.bin')).status).toBe(200);
		} finally {
			logged.mockRestore();
			await served?.stop(true);
		}
	});

	test('at the start, only a copy that unpacks to the file as it is', async () => {
		const folder = path.join(dir, 'copies');
		fs.mkdirSync(folder);
		const at = (name: string) => path.join(folder, name);
		// Copies made, then another file put in place as cp -p does it, under a time before theirs
		fs.writeFileSync(at('stale.bin'), APP);
		fs.writeFileSync(at('stale.bin.gz'), zlib.gzipSync(APP));
		fs.writeFileSync(at('stale.bin.br'), zlib.brotliCompressSync(APP));
		const other = APP.map((byte) => byte ^ 0x55);
		fs.writeFileSync(at('stale.bin'), other);
		fs.utimesSync(at('stale.bin'), 1_600_000_000, 1_600_000_000);
		// One copy that is no gzip, one that cannot be read, beside a good one each
		fs.writeFileSync(at('corrupt.bin'), BOOT);
		fs.writeFileSync(at('corrupt.bin.gz'), 'not gzip');
		fs.writeFileSync(at('corrupt.bin.br'), zlib.brotliCompressSync(BOOT));
		fs.writeFileSync(at('shut.bin'), BOOT);
		fs.writeFileSync(at('shut.bin.gz'), zlib.gzipSync(BOOT));
		fs.writeFileSync(at('shut.bin.br'), zlib.brotliCompressSync(BOOT));
		fs.chmodSync(at('shut.bin.br'), 0);
		// Root reads a file whatever its mode
		const locked = process.getuid?.() !== 0;
		const logged = spyOn(console, 'error').mockImplementation(() => {});
		try {
			await restarted(folder, async (origin) => {
				for (const encoding of ['br', 'gzip']) {
					const response = await ask(origin, '/firmware/stale.bin', { 'accept-encoding': encoding });
					expect([encoding, response.status, response.headers.get('content-encoding')]).toEqual([encoding, 200, null]);
					expect(new Uint8Array(await response.arrayBuffer())).toEqual(other);
				}
				const corrupt = await ask(origin, '/firmware/corrupt.bin', { 'accept-encoding': 'gzip' });
				expect([corrupt.status, corrupt.headers.get('content-encoding')]).toEqual([200, null]);
				expect(new Uint8Array(await corrupt.arrayBuffer())).toEqual(BOOT);
				const br = await ask(origin, '/firmware/corrupt.bin', { 'accept-encoding': 'br' });
				expect(br.headers.get('content-encoding')).toBe('br');
				const shut = await ask(origin, '/firmware/shut.bin', { 'accept-encoding': 'gzip, deflate, br, zstd' });
				expect([shut.status, shut.headers.get('content-encoding')]).toEqual([200, locked ? 'gzip' : 'br']);
				const body = Buffer.from(await shut.arrayBuffer());
				expect(new Uint8Array(locked ? zlib.gunzipSync(body) : zlib.brotliDecompressSync(body))).toEqual(BOOT);
			});
			const lines = logged.mock.calls.map((call) => String(call[0]));
			const bad = ['stale.bin.br', 'stale.bin.gz', 'corrupt.bin.gz', ...(locked ? ['shut.bin.br'] : [])];
			for (const name of bad) {
				expect(lines.filter((line) => line.startsWith(`firmware: ${name} is not served: `))).toHaveLength(1);
			}
			expect(lines).toHaveLength(bad.length);
		} finally {
			logged.mockRestore();
		}
	});

	test('a folder that is not there is no firmware', async () => {
		const options = front(adapter(), { base: '', firmwareDir: path.join(dir, 'missing') });
		const bare = Bun.serve({ ...options, port: 0 } as Parameters<typeof Bun.serve>[0]);
		try {
			const none = await fetch(`http://127.0.0.1:${bare.port}/firmware/app.bin`);
			expect([none.status, await none.text()]).toEqual([404, 'Not found']);
			expect((await fetch(`http://127.0.0.1:${bare.port}/`)).headers.get('cache-control')).toBe('no-cache');
		} finally {
			await bare.stop(true);
		}
	});
});

describe('encodingFor', () => {
	const both = { br: true, gzip: true };
	test('brotli before gzip, unless the client weighs gzip higher', () => {
		expect(encodingFor('gzip, deflate, br', both)).toBe('br');
		expect(encodingFor('br;q=0.5, gzip;q=0.9', both)).toBe('gzip');
		expect(encodingFor('gzip', both)).toBe('gzip');
		expect(encodingFor('*', both)).toBe('br');
		expect(encodingFor('br;q=0, gzip', both)).toBe('gzip');
	});
	test('a weight that is none counts as a refusal, and nothing is sent at no weight', () => {
		// "br;q=-1" once made gzip, at no weight at all, the higher of the two
		expect(encodingFor('br;q=-1', both)).toBeUndefined();
		expect(encodingFor('br;q=-1', { br: true, gzip: false })).toBeUndefined();
		expect(encodingFor('gzip;q=-0.5, br;q=x', both)).toBeUndefined();
		expect(encodingFor('br;q=-1, gzip;q=0.1', both)).toBe('gzip');
		expect(encodingFor('gzip;q=abc, br', both)).toBe('br');
		// Over 1 is 1
		expect(encodingFor('gzip;q=5, br;q=1', both)).toBe('br');
	});

	test('only what there is, and what the client takes', () => {
		expect(encodingFor('br, gzip', { br: false, gzip: true })).toBe('gzip');
		expect(encodingFor('br', { br: false, gzip: true })).toBeUndefined();
		expect(encodingFor('identity', both)).toBeUndefined();
		expect(encodingFor('gzip;q=0, br;q=0', both)).toBeUndefined();
		expect(encodingFor(null, both)).toBeUndefined();
		expect(encodingFor('', both)).toBeUndefined();
	});
});
