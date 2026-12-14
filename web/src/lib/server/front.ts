// What nginx did in front of this site, now that Bun serves it: the cache rule, the charset, and the firmware.
//
// adapter-bun gives Bun.serve a table of the built files (`routes`) and a handler for everything else (`fetch`), and
// answers a file before SvelteKit, its hooks included, sees the request. front() wraps both, so that it holds for
// every response of the server:
//
// - Cache-Control: no-cache on whatever does not say otherwise. The pages, manifest.json and the firmware parts keep
//   their names from one release to the next, so each is asked about again before it is used: an install never writes
//   the last release's firmware from a cache. Only /_app/immutable/, which SvelteKit names after its content, says
//   otherwise (the adapter's "public, max-age=31536000, immutable"), and the API ("no-store").
// - charset=utf-8 on every text type that lacks it (the adapter leaves it off SVG, SvelteKit off its error pages).
// - The firmware (firmware/*.bin beside manifest.json). The adapter's table is made when the site is built, and CI
//   adds the firmware afterwards; nor would the adapter compress a .bin. So this serves that folder itself, as it is
//   when the server starts: with the .gz and .br copies beside each file, if there are any (scripts/compress.ts makes
//   them in the image), an ETag of the file's content, and no-cache.
//
// The rest is the adapter's own, and scripts/check-server.ts holds the built server to all of it: the precompressed
// pages and assets, /docs/hardware going to /docs/hardware/ by path alone, and no Server header.

import fs from 'node:fs';
import path from 'node:path';

type Handler = (request: Request, server: unknown) => Response | Promise<Response>;

/** The part of Bun.serve's options this touches; the rest passes through. */
export interface ServeOptions {
	fetch?: Handler;
	routes?: Record<string, unknown>;
	[option: string]: unknown;
}

export interface FrontOptions {
	/** The site's base path: '' at a domain's root, else '/prefix'. */
	base: string;
	/** The firmware's folder on disk: <build>/client/firmware. It may be missing. */
	firmwareDir: string;
}

const NO_CACHE = 'no-cache';
/** nginx's charset_types, and text/html. */
const TEXT = /^(text\/|application\/(javascript|json|xml|manifest\+json)\b|image\/svg\+xml)/i;
/** The names of the firmware folder's files that are served: plain ones, as a name goes into a header as it is. */
export const FIRMWARE_NAME = /^[\w+-][\w.+-]*$/;

/** A response with the headers every response has. */
export function finish(response: Response): Response {
	const headers = response.headers;
	const cache = headers.has('cache-control') ? undefined : NO_CACHE;
	const type = headers.get('content-type');
	const charset = type !== null && TEXT.test(type) && !/charset=/i.test(type) ? `${type}; charset=utf-8` : undefined;
	if (cache === undefined && charset === undefined) return response;
	try {
		if (cache !== undefined) headers.set('cache-control', cache);
		if (charset !== undefined) headers.set('content-type', charset);
		return response;
	} catch {
		// Headers that cannot be changed (a response passed on from fetch()): a copy with them
		const copy = new Headers(headers);
		if (cache !== undefined) copy.set('cache-control', cache);
		if (charset !== undefined) copy.set('content-type', charset);
		return new Response(response.body, { status: response.status, statusText: response.statusText, headers: copy });
	}
}

const finishLater = (response: Response | Promise<Response>): Response | Promise<Response> =>
	response instanceof Response ? finish(response) : response.then(finish);

/** One entry of the adapter's table, with finish() on what it answers. */
function wrapRoute(route: unknown): unknown {
	if (typeof route === 'function') {
		return (request: Request, server: unknown) => finishLater((route as Handler)(request, server));
	}
	if (route instanceof Response) {
		// Bun serves a Response in the table by itself. One that says how it is cached stays as it is (the adapter's
		// immutable files); any other goes through finish() on a copy each time
		if (route.headers.has('cache-control')) return route;
		return () => finish(route.clone());
	}
	if (route !== null && typeof route === 'object') {
		// By method: { GET: … }
		return Object.fromEntries(Object.entries(route).map(([method, handler]) => [method, wrapRoute(handler)]));
	}
	return route;
}

interface Variant {
	file: ReturnType<typeof Bun.file>;
	etag: string;
	encoding?: 'br' | 'gzip';
}

interface FirmwareFile {
	name: string;
	identity: Variant;
	br?: Variant;
	gzip?: Variant;
	lastModified: string;
	/** Whole seconds, as an HTTP date has them. */
	mtime: number;
}

/** The firmware folder's files, by name, as they are now. The .gz and .br beside a file are its copies, not files. */
export function readFirmware(dir: string): Map<string, FirmwareFile> {
	const files = new Map<string, FirmwareFile>();
	let names: string[];
	try {
		names = fs.readdirSync(dir);
	} catch {
		return files;
	}
	for (const name of names) {
		if (!FIRMWARE_NAME.test(name) || name.endsWith('.gz') || name.endsWith('.br')) continue;
		const file = path.join(dir, name);
		const stat = fs.statSync(file);
		if (!stat.isFile()) continue;
		const hash = new Bun.CryptoHasher('sha256').update(fs.readFileSync(file)).digest('hex').slice(0, 16);
		const variant = (suffix: 'br' | 'gz'): Variant | undefined =>
			fs.existsSync(`${file}.${suffix}`)
				? { file: Bun.file(`${file}.${suffix}`), etag: `"${hash}-${suffix}"`, encoding: suffix === 'gz' ? 'gzip' : 'br' }
				: undefined;
		files.set(name, {
			name,
			identity: { file: Bun.file(file), etag: `"${hash}"` },
			br: variant('br'),
			gzip: variant('gz'),
			lastModified: new Date(stat.mtimeMs).toUTCString(),
			mtime: Math.trunc(stat.mtimeMs / 1000)
		});
	}
	return files;
}

/** Which of the copies there are the client takes, from its Accept-Encoding: brotli before gzip, unless it weighs
 *  gzip higher. */
export function encodingFor(accept: string | null, has: { br: boolean; gzip: boolean }): 'br' | 'gzip' | undefined {
	if (!accept) return undefined;
	const weights = new Map<string, number>();
	for (const part of accept.toLowerCase().split(',')) {
		const [coding, ...params] = part.split(';');
		let weight = 1;
		for (const param of params) {
			const [name, value] = param.split('=');
			if (name.trim() !== 'q') continue;
			// From 0 to 1. Anything else is not a weight, and counts as a refusal: a negative one would make a
			// coding the client did not name at all, at weight 0, the higher of the two
			const q = Number.parseFloat(value);
			weight = q > 0 ? Math.min(q, 1) : 0;
		}
		weights.set(coding.trim(), weight);
	}
	const weight = (coding: string): number => weights.get(coding) ?? weights.get('*') ?? 0;
	const br = has.br ? weight('br') : 0;
	const gzip = has.gzip ? weight('gzip') : 0;
	if (gzip > br) return 'gzip';
	return br > 0 ? 'br' : undefined;
}

/** Whether the client's copy is still good: If-None-Match before If-Modified-Since. */
function fresh(request: Request, etag: string, mtime: number): boolean {
	const match = request.headers.get('if-none-match');
	if (match !== null) {
		return match.split(',').some((value) => {
			const tag = value.trim();
			return tag === etag || tag === `W/${etag}` || tag === '*';
		});
	}
	const since = Date.parse(request.headers.get('if-modified-since') ?? '');
	return Number.isFinite(since) && mtime <= Math.trunc(since / 1000);
}

function serveFirmware(request: Request, firmware: FirmwareFile): Response {
	const compressed = Boolean(firmware.br || firmware.gzip);
	// A range is of the file as it is
	const encoding =
		compressed && request.headers.get('range') === null
			? encodingFor(request.headers.get('accept-encoding'), { br: Boolean(firmware.br), gzip: Boolean(firmware.gzip) })
			: undefined;
	const variant = (encoding && firmware[encoding]) || firmware.identity;
	const headers: Record<string, string> = {
		'content-type': 'application/octet-stream',
		'last-modified': firmware.lastModified,
		etag: variant.etag,
		'cache-control': NO_CACHE,
		// Bun names a file it sends after the file on disk, which for a compressed copy is the wrong name
		'content-disposition': `attachment; filename="${firmware.name}"`
	};
	if (compressed) headers.vary = 'accept-encoding';
	if (fresh(request, variant.etag, firmware.mtime)) return new Response(null, { status: 304, headers });
	if (variant.encoding) headers['content-encoding'] = variant.encoding;
	return new Response(variant.file, { headers });
}

/** The options Bun.serve gets, with the front around the adapter's. */
export function front<T extends ServeOptions>(options: T, { base, firmwareDir }: FrontOptions): T {
	const firmware = readFirmware(firmwareDir);
	const prefix = `${base}/firmware/`;

	const routes: Record<string, unknown> = {};
	for (const [pathname, route] of Object.entries(options.routes ?? {})) {
		// Firmware that was in static/ when the site was built is in the adapter's table too: it is served below,
		// like any other
		if (!pathname.startsWith(prefix)) routes[pathname] = wrapRoute(route);
	}

	const inner = options.fetch;
	const fetch: Handler = (request, server) => {
		if (request.method === 'GET' || request.method === 'HEAD') {
			const pathname = URL.parse(request.url)?.pathname;
			if (pathname?.startsWith(prefix)) {
				let name = pathname.slice(prefix.length);
				try {
					name = decodeURIComponent(name);
				} catch {
					// looked up as sent
				}
				const file = firmware.get(name);
				if (file) return serveFirmware(request, file);
			}
		}
		return inner ? finishLater(inner(request, server)) : finish(new Response('Not found', { status: 404 }));
	};

	return { ...options, routes, fetch };
}
