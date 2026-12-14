// The built server answers as nginx did for the static site, and the API answers at all: `bun run check:server`,
// after `bun run build`, with the same BASE_PATH.
//
//   bun scripts/check-server.ts [--url http://host:port] [--firmware]
//
// It starts build/ itself, with the mock engine, on a free port; with --url it checks a server that already runs
// (started with STT_ENGINE=mock), which is how CI checks the image it is about to publish, from inside the container.
// A server that does not say where it listens in 20 s, or a request with no answer in 30 s, ends the check with exit
// 1, so that a server that hangs does not hold CI.
// Every file of the build is fetched and compared with the file on disk. What it holds the server to:
//
// - Cache-Control: no-cache on the pages, manifest.json, the firmware and every other file, so that each is asked
//   about again; "public, max-age=31536000, immutable" on /_app/immutable/ alone.
// - The .br and .gz copies: every file of a kind the build compresses has both, each is sent to a client that takes
//   it, as it is on disk, with Vary: Accept-Encoding and an ETag of its own; a client that takes neither gets the file.
// - charset=utf-8 on every text type. No Server and no X-Powered-By header on anything.
// - A page without its closing slash goes to the one with it, by a path alone: no scheme, no host.
// - A page answers 304 to its own ETag, and HEAD without a body. A path that is nothing answers 404.
// - The firmware manifest.json names, when it is in the build: sent whole, no-cache, and compressed when there are
//   copies. With --firmware (the image) every part must be there, with both copies.
// - The server's settings in the build: an idle timeout longer than a device waits, a body limit over a recording.
// - The API: /v1/health and /v1/whoami; a WAV posted as a form with no Origin header gets its transcript, with the
//   key (the first of VOCAKEY_KEYS if that is set, as the server reads it, else the built-in one) and a 401 without;
//   a file that is no WAV gets a 400 in OpenAI's shape.

import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';
import { VOCAKEY_KEY_B64 } from '../src/lib/server/stt/key.ts';

const args = process.argv.slice(2);
const flag = (name: string): boolean => args.includes(name);
const option = (name: string): string | undefined => (args.includes(name) ? args[args.indexOf(name) + 1] : undefined);

const WEB = path.resolve(import.meta.dir, '..');
const BUILD = path.join(WEB, 'build');
const BASE = process.env.BASE_PATH ?? '';
const NEED_FIRMWARE = flag('--firmware');

/** Files that are text, and must say utf-8. */
const TEXT = /\.(html|css|js|mjs|json|svg|txt|xml|md|webmanifest)$/;
/** Files the build makes .br and .gz copies of: SvelteKit's own list (builder.compress). */
const COPIED = /\.(html|js|mjs|json|css|svg|xml|wasm|txt|md|mdx)$/;
/**
 * The least the build may give a silent connection, in seconds: well over the 60 s a device waits for anything
 * (STT_TIMEOUT_MS), so that it is never the server that hangs up on an upload that has stalled (vite.config.ts).
 */
const MIN_IDLE_S = 100;
/** A recording is 3.84 MB at most; the API itself refuses over 4 MiB. */
const MIN_BODY_BYTES = 4 * 1024 * 1024;
/** How long the server started here may take to say where it listens, in seconds. */
const START_S = 20;
/** How long any one request may take, its body included, in seconds: a server that never answers must not hold CI. */
const ANSWER_S = 30;

const failures: string[] = [];
const fail = (message: string): void => {
	failures.push(message);
};
let responses = 0;

if (!fs.existsSync(path.join(BUILD, 'index.js'))) {
	console.error('check-server: no build/index.js; run bun run build first');
	process.exit(1);
}

/** Every file under a folder, as paths relative to it. */
function walk(dir: string, rel = ''): string[] {
	if (!fs.existsSync(path.join(dir, rel))) return [];
	return fs.readdirSync(path.join(dir, rel), { withFileTypes: true }).flatMap((entry) => {
		const r = path.posix.join(rel, entry.name);
		return entry.isDirectory() ? walk(dir, r) : [r];
	});
}

// --- The server: the one given, or the build started here ---------------------------------------------------------

let origin = option('--url')?.replace(/\/$/, '');
let child: ReturnType<typeof Bun.spawn> | undefined;
// SIGKILL: the server stops at SIGTERM only once it has started, and one stuck on its way would live on, holding
// CI's stderr, which it shares
const stop = (): void => {
	child?.kill('SIGKILL');
};
if (!origin) {
	child = Bun.spawn(['bun', path.join(BUILD, 'index.js')], {
		env: { ...process.env, STT_ENGINE: 'mock', STT_MOCK_COST: '0', PORT: '0', HOST: '127.0.0.1' },
		stdout: 'pipe',
		stderr: 'inherit'
	});
	const reader = (child.stdout as ReadableStream<Uint8Array>).getReader();
	const decoder = new TextDecoder();
	let log = '';
	// Each read waits only until the deadline: a server that runs and never says where would hold this script, and
	// CI's job with it, for good
	let timer: ReturnType<typeof setTimeout> | undefined;
	const expired = new Promise<'expired'>((resolve) => {
		timer = setTimeout(() => resolve('expired'), START_S * 1000);
	});
	let ended = '';
	while (!origin) {
		const next = await Promise.race([reader.read(), expired]);
		if (next === 'expired' || next.done) {
			ended = next === 'expired' ? `it did not say "Listening on" in ${START_S} s` : 'it stopped';
			break;
		}
		log += decoder.decode(next.value, { stream: true });
		origin = log.match(/Listening on (http:\/\/[^\s/]+)/)?.[1];
	}
	clearTimeout(timer);
	if (!origin) {
		// Its stderr is this script's, above
		console.error(`check-server: the server did not start: ${ended}. Its stdout:\n${log}`);
		stop();
		process.exit(1);
	}
	reader.releaseLock();
}

/** Whether a request ended at its time limit, ANSWER_S. */
const timedOut = (error: unknown): boolean => error instanceof Error && error.name === 'TimeoutError';

// A server that was only just started (the image's container) may not be listening yet
const listening = Date.now() + 20_000;
for (;;) {
	try {
		await fetch(`${origin}${BASE}/`, { redirect: 'manual', signal: AbortSignal.timeout(ANSWER_S * 1000) });
		break;
	} catch (error) {
		if (Date.now() >= listening) {
			const why = timedOut(error) ? `no answer in ${ANSWER_S} s` : error instanceof Error ? error.message : error;
			console.error(`check-server: GET ${origin}${BASE}/: ${why}`);
			stop();
			process.exit(1);
		}
		await Bun.sleep(200);
	}
}

/** The request under way: they go one at a time, so a body that stops coming is this one's. */
let asking = '';

/** One request, with the answer as it was sent: not unpacked, redirects not followed. */
async function ask(pathname: string, headers: Record<string, string> = {}, init: RequestInit = {}): Promise<Response> {
	asking = `${init.method ?? 'GET'} ${origin}${pathname}`;
	const response = await fetch(origin + pathname, {
		redirect: 'manual',
		decompress: false,
		signal: AbortSignal.timeout(ANSWER_S * 1000),
		...init,
		headers: { 'accept-encoding': 'identity', ...headers }
	} as RequestInit);
	responses++;
	for (const name of ['server', 'x-powered-by']) {
		if (response.headers.has(name)) fail(`${pathname}: a ${name} header: ${response.headers.get(name)}`);
	}
	return response;
}

const same = (a: Uint8Array, b: Uint8Array): boolean => a.length === b.length && Buffer.compare(a, b) === 0;
const bytesOf = async (response: Response): Promise<Uint8Array> => new Uint8Array(await response.arrayBuffer());

function checkCache(pathname: string, response: Response): void {
	const cache = response.headers.get('cache-control') ?? '';
	if (pathname.startsWith(`${BASE}/_app/immutable/`)) {
		const directives = cache.split(',').map((d) => d.trim().toLowerCase());
		for (const want of ['public', 'max-age=31536000', 'immutable']) {
			if (!directives.includes(want)) fail(`${pathname}: Cache-Control "${cache}" lacks ${want}`);
		}
	} else if (cache !== 'no-cache') fail(`${pathname}: Cache-Control is "${cache}", not no-cache`);
}

/** One file of the site: as it is, and as each of its compressed copies. */
async function checkFile(
	pathname: string,
	file: string,
	options: { text?: boolean; needCopies?: boolean } = {}
): Promise<void> {
	const text = options.text ?? TEXT.test(file);
	const needCopies = options.needCopies ?? COPIED.test(file);
	const disk = new Uint8Array(fs.readFileSync(file));
	const plain = await ask(pathname);
	if (plain.status !== 200) return fail(`${pathname}: ${plain.status}`);
	if (plain.headers.has('content-encoding')) fail(`${pathname}: compressed for a client that did not ask for it`);
	if (!same(await bytesOf(plain), disk)) fail(`${pathname}: not the bytes of ${path.relative(WEB, file)}`);
	checkCache(pathname, plain);
	if (!plain.headers.get('etag')) fail(`${pathname}: no ETag`);
	const type = plain.headers.get('content-type') ?? '';
	if (text && !/charset=utf-8/i.test(type)) fail(`${pathname}: Content-Type "${type}" has no charset=utf-8`);

	for (const [suffix, encoding] of [['br', 'br'], ['gz', 'gzip']] as const) {
		const copy = `${file}.${suffix}`;
		if (!fs.existsSync(copy)) {
			if (needCopies) fail(`${pathname}: no .${suffix} copy in the build`);
			continue;
		}
		const packed = await ask(pathname, { 'accept-encoding': encoding });
		if (packed.headers.get('content-encoding') !== encoding) {
			fail(`${pathname}: not sent as ${encoding} to a client that takes it`);
			continue;
		}
		if (!same(await bytesOf(packed), new Uint8Array(fs.readFileSync(copy)))) fail(`${pathname}: not its .${suffix} copy`);
		if (!/accept-encoding/i.test(packed.headers.get('vary') ?? '')) fail(`${pathname}: ${encoding} without Vary: Accept-Encoding`);
		if (packed.headers.get('etag') === plain.headers.get('etag')) fail(`${pathname}: ${encoding} has the plain file's ETag`);
		checkCache(pathname, packed);
		const unpack = suffix === 'br' ? zlib.brotliDecompressSync : zlib.gunzipSync;
		if (!same(new Uint8Array(unpack(fs.readFileSync(copy))), disk)) fail(`${pathname}: its .${suffix} copy is not the file`);
	}
}

try {
	// --- The build's settings ----------------------------------------------------------------------------------------
	const handoff = fs.readFileSync(path.join(BUILD, 'adapter-bun.js'), 'utf8');
	const settings = JSON.parse(handoff.match(/^export const server_options = (.*);$/m)?.[1] ?? '{}');
	if (!(settings.idleTimeout >= MIN_IDLE_S)) {
		fail(`the build's idleTimeout is ${settings.idleTimeout}: under ${MIN_IDLE_S} s Bun may hang up on a slow upload`);
	}
	if (!(settings.maxRequestBodySize >= MIN_BODY_BYTES)) {
		fail(`the build's maxRequestBodySize is ${settings.maxRequestBodySize}: less than a recording`);
	}

	// --- Every file -------------------------------------------------------------------------------------------------
	const copies = /\.(br|gz)$/;
	const pages: string[] = [];
	let files = 0;
	for (const rel of walk(path.join(BUILD, 'prerendered')).filter((f) => !copies.test(f))) {
		const isPage = rel === 'index.html' || rel.endsWith('/index.html');
		const pathname = `${BASE}/${isPage ? rel.slice(0, -'index.html'.length) : rel}`;
		if (isPage) pages.push(pathname);
		await checkFile(pathname, path.join(BUILD, 'prerendered', rel));
		files++;
	}
	let immutable = 0;
	for (const rel of walk(path.join(BUILD, 'client')).filter((f) => !copies.test(f) && !f.startsWith('firmware/'))) {
		await checkFile(`${BASE}/${rel}`, path.join(BUILD, 'client', rel));
		files++;
		if (rel.startsWith('_app/immutable/')) immutable++;
	}
	if (!pages.includes(`${BASE}/`)) fail('no home page in build/prerendered');
	if (immutable === 0) fail('no files under /_app/immutable/');

	// --- Pages ------------------------------------------------------------------------------------------------------
	for (const page of pages) {
		const first = await ask(page);
		const etag = first.headers.get('etag') ?? '';
		const again = await ask(page, { 'if-none-match': etag });
		if (again.status !== 304) fail(`${page}: ${again.status} to its own ETag, not 304`);
		else checkCache(page, again);
		const head = await ask(page, {}, { method: 'HEAD' });
		if (head.status !== 200 || (await head.arrayBuffer()).byteLength !== 0) fail(`${page}: HEAD is not a 200 without a body`);
		checkCache(page, head);

		if (page === `${BASE}/`) continue;
		// /docs/hardware -> /docs/hardware/, and the query stays
		const bare = page.slice(0, -1);
		for (const query of ['', '?a=1']) {
			const moved = await ask(bare + query);
			const location = moved.headers.get('location') ?? '';
			if (![301, 308].includes(moved.status)) {
				fail(`${bare}${query}: ${moved.status}, not a redirect to ${page}`);
				continue;
			}
			if (/^[a-z][a-z0-9+.-]*:|^\/\//i.test(location)) fail(`${bare}: redirects to "${location}", which names a scheme or a host`);
			const target = new URL(location, `http://site${bare}`);
			if (target.host !== 'site' || target.pathname !== page || target.search !== query) {
				fail(`${bare}${query}: redirects to "${location}", not ${page}${query}`);
			}
			checkCache(bare, moved);
		}
	}

	const nothing = await ask(`${BASE}/no-such-page-${Date.now()}/`);
	if (nothing.status !== 404) fail(`a path that is nothing: ${nothing.status}, not 404`);
	if (!/charset=utf-8/i.test(nothing.headers.get('content-type') ?? '')) fail('the 404 page has no charset=utf-8');
	checkCache('the 404 page', nothing);

	// --- The firmware -----------------------------------------------------------------------------------------------
	const manifestFile = path.join(BUILD, 'client', 'manifest.json');
	const manifest = JSON.parse(fs.readFileSync(manifestFile, 'utf8')) as { builds: { parts: { path: string }[] }[] };
	const parts = manifest.builds.flatMap((build) => build.parts.map((part) => part.path));
	const firmwareDir = path.join(BUILD, 'client', 'firmware');
	const others = walk(firmwareDir)
		.filter((f) => !copies.test(f))
		.map((f) => `firmware/${f}`)
		.filter((f) => !parts.includes(f));
	let firmware = 0;
	for (const part of [...parts, ...others]) {
		const file = path.join(BUILD, 'client', part);
		if (!fs.existsSync(file)) {
			if (NEED_FIRMWARE) fail(`${part}: manifest.json names it, and it is not in the build`);
			continue;
		}
		await checkFile(`${BASE}/${part}`, file, { text: false, needCopies: NEED_FIRMWARE });
		const response = await ask(`${BASE}/${part}`);
		const type = response.headers.get('content-type');
		if (type !== 'application/octet-stream') fail(`${part}: Content-Type is ${type}`);
		firmware++;
	}

	// --- The API ----------------------------------------------------------------------------------------------------
	let health: Record<string, unknown> = {};
	for (let i = 0; i < 100; i++) {
		const response = await ask(`${BASE}/v1/health`);
		if (response.status !== 200) {
			fail(`/v1/health: ${response.status}`);
			break;
		}
		if (response.headers.get('cache-control') !== 'no-store') fail('/v1/health: not Cache-Control: no-store');
		health = (await response.json()) as Record<string, unknown>;
		if (health.ready === true) break;
		await Bun.sleep(100);
	}
	if (Object.keys(health).sort().join() !== 'ready,running,waiting') fail(`/v1/health: ${JSON.stringify(health)}`);
	if (health.ready !== true) fail('/v1/health: not ready: was the server started with STT_ENGINE=mock?');

	// What the server takes this request's address to be: only that it answers, in its shape, to anyone
	const whoami = await ask(`${BASE}/v1/whoami`);
	const who = whoami.status === 200 ? ((await whoami.json()) as Record<string, unknown>) : {};
	if (Object.keys(who).join() !== 'address,forwarded_for') {
		fail(`/v1/whoami: ${whoami.status} ${JSON.stringify(who)}`);
	}
	if (whoami.headers.get('cache-control') !== 'no-store') fail('/v1/whoami: not Cache-Control: no-store');

	// One second of silence, as the device sends it: 16 kHz, mono, 16 bits
	const wav = new Uint8Array(44 + 32000);
	const view = new DataView(wav.buffer);
	wav.set(new TextEncoder().encode('RIFF'), 0);
	view.setUint32(4, 36 + 32000, true);
	wav.set(new TextEncoder().encode('WAVEfmt '), 8);
	view.setUint32(16, 16, true);
	view.setUint16(20, 1, true);
	view.setUint16(22, 1, true);
	view.setUint32(24, 16000, true);
	view.setUint32(28, 32000, true);
	view.setUint16(32, 2, true);
	view.setUint16(34, 16, true);
	wav.set(new TextEncoder().encode('data'), 36);
	view.setUint32(40, 32000, true);

	const form = (file: Uint8Array<ArrayBuffer>, fields: Record<string, string> = {}): FormData => {
		const data = new FormData();
		data.set('model', 'whisper-1');
		for (const [name, value] of Object.entries(fields)) data.set(name, value);
		data.set('file', new File([file], 'audio.wav', { type: 'audio/wav' }));
		return data;
	};
	const api = `${BASE}/v1/audio/transcriptions`;
	// The key, decoded here as the firmware decodes it
	const key = Buffer.from(process.env.VOCAKEY_KEYS?.split(',')[0]?.trim() || VOCAKEY_KEY_B64, 'base64').toString('latin1');
	const auth = { authorization: `Bearer ${key}` };
	// No Origin header
	const answered = await ask(api, auth, { method: 'POST', body: form(wav) });
	const transcript = answered.status === 200 ? ((await answered.json()) as { text?: unknown }) : {};
	if (answered.status !== 200 || typeof transcript.text !== 'string') {
		fail(`POST ${api}: ${answered.status} ${JSON.stringify(transcript)}, not a transcript`);
	}
	if (answered.headers.get('cache-control') !== 'no-store') fail(`POST ${api}: not Cache-Control: no-store`);
	const asText = await ask(api, auth, { method: 'POST', body: form(wav, { response_format: 'text' }) });
	if (!/^text\/plain;\s*charset=utf-8$/i.test(asText.headers.get('content-type') ?? '')) {
		fail(`POST ${api} response_format=text: Content-Type is ${asText.headers.get('content-type')}`);
	}
	const refused = await ask(api, auth, { method: 'POST', body: form(new TextEncoder().encode('ID3 not a wav')) });
	const error = ((await refused.json().catch(() => ({}))) as { error?: Record<string, unknown> }).error ?? {};
	if (refused.status !== 400 || Object.keys(error).join() !== 'message,type,code') {
		fail(`POST ${api} with no WAV: ${refused.status} ${JSON.stringify(error)}, not a 400 with message, type and code`);
	}
	const keyless = await ask(api, {}, { method: 'POST', body: form(wav) });
	if (keyless.status !== 401) fail(`POST ${api} without the key: ${keyless.status}, not 401`);
	const got = await ask(api);
	if (got.status !== 405) fail(`GET ${api}: ${got.status}, not 405`);

	if (failures.length) {
		console.error(`check-server: ${failures.length} wrong in ${responses} responses from ${origin}:`);
		for (const failure of failures) console.error(`  ${failure}`);
		process.exitCode = 1;
	} else {
		const firmwareNote = firmware
			? `${firmware} firmware files`
			: 'no firmware in this build (CI adds it; the image is checked with --firmware)';
		console.log(
			`check-server: ${responses} responses from ${origin} are right: ${files} files (${pages.length} pages, ` +
				`${immutable} immutable), ${firmwareNote}, the API`
		);
	}
} catch (error) {
	// One request with no answer in time ends the check: the next would most likely wait as long
	if (!timedOut(error)) throw error;
	console.error(`check-server: ${asking}: no answer in ${ANSWER_S} s`);
	for (const failure of failures) console.error(`  ${failure}`);
	process.exitCode = 1;
} finally {
	stop();
}
