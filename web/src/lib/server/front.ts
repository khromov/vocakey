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
//   adds the firmware afterwards; nor would the adapter compress a .bin. So this serves that folder itself: the files
//   that are in it when the server starts, each as it is when it is asked for, with the .gz and .br copies beside it
//   while both are as they were at the start (scripts/compress.ts makes them in the image), an ETag of the file's
//   content, and no-cache.
//
// The rest is the adapter's own, and scripts/check-server.ts holds the built server to all of it: the precompressed
// pages and assets, /docs/hardware going to /docs/hardware/ by path alone, and no Server header.

import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';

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

type Suffix = 'br' | 'gz';
const SUFFIXES: Suffix[] = ['br', 'gz'];
const ENCODING = { br: 'br', gz: 'gzip' } as const;

/** What a file is on the disk: one written again, or another put in its place, differs in one of these. */
const lookOf = (stat: fs.Stats): string => `${stat.ino}:${stat.size}:${stat.mtimeMs}:${stat.ctimeMs}`;
const hashOf = (bytes: Uint8Array): string => new Bun.CryptoHasher('sha256').update(bytes).digest('hex').slice(0, 16);
const UNPACK = { br: zlib.brotliDecompressSync, gz: zlib.gunzipSync };

/**
 * The firmware folder: its files are the ones in it when the server starts. Each is hashed then, and looked at again
 * whenever it is asked for, since Bun sends the bytes that are on the disk when it answers.
 *
 * - A copy of a file (the .gz or .br beside it) is unpacked at the start, and may go only if it is the file as it is
 *   then: its time says nothing, since a file put in place by cp -p, rsync -a or tar keeps its own. scripts/compress.ts
 *   makes the copies from these files, in the image's build. Such a copy goes, under the tag taken at the start, while
 *   it and its file are both as they were then.
 * - Once the file or one of its copies has changed (its inode, size, mtime or ctime), the file goes alone until the
 *   server restarts, under a hash of what it is now. Nothing says that a copy that changed, or one beside a file that
 *   changed, is of the file as it is: a time can be set back (cp -p, rsync -a, tar), and the old file's copy under the
 *   new file's tag would keep a client on the old firmware for good.
 * - A file that cannot be looked at or read is not served, and is logged by name. A copy that cannot be looked at,
 *   read or unpacked at the start, or that is not the file, is logged and not sent, and its file is.
 */
function firmwareFolder(dir: string): (name: string) => FirmwareFile | undefined {
	let names: string[] = [];
	try {
		names = fs.readdirSync(dir);
	} catch {
		// No folder, no firmware: a site built without it
	}
	// Plain names only: the name goes into a header as it is. And only names from the folder reach the disk
	const files = new Set(
		names.filter((name) => /^[\w+-][\w.+-]*$/.test(name) && !name.endsWith('.gz') && !name.endsWith('.br'))
	);
	/** Each file's content hash, and the look it was taken at: it is taken again when the file has changed since. */
	const hashes = new Map<string, { seen: string; hash: string }>();
	/** How each file and its copies looked at the start, while none of them has changed since. */
	const unchanged = new Map<string, { seen: string; copies: [Suffix, string][] }>();
	/** Why a file is not served, as logged: it is logged once, not at every request for it. */
	const failing = new Map<string, string>();

	const report = (name: string, error: unknown): void => {
		const why = error instanceof Error ? error.message : String(error);
		if (failing.get(name) !== why) console.error(`firmware: ${name} is not served: ${why}`);
		failing.set(name, why);
	};
	/** A copy's stat, if there is one that can be looked at. */
	const statCopy = (name: string, suffix: Suffix): fs.Stats | undefined => {
		try {
			const stat = fs.statSync(path.join(dir, `${name}.${suffix}`), { throwIfNoEntry: false });
			failing.delete(`${name}.${suffix}`);
			return stat?.isFile() ? stat : undefined;
		} catch (error) {
			report(`${name}.${suffix}`, error);
			return undefined;
		}
	};
	/** The file's hash, read after it was looked at as `stat`. If it looks otherwise after the read, the look is ''. */
	const hashFile = (file: string, stat: fs.Stats): { seen: string; hash: string } => {
		const hash = hashOf(fs.readFileSync(file));
		const after = fs.statSync(file, { throwIfNoEntry: false });
		const seen = lookOf(stat);
		return { seen: after && lookOf(after) === seen ? seen : '', hash };
	};

	for (const name of files) {
		const file = path.join(dir, name);
		try {
			const stat = fs.statSync(file, { throwIfNoEntry: false });
			if (!stat?.isFile()) continue;
			const known = hashFile(file, stat);
			// One that changed while it was read has no copies
			if (!known.seen) continue;
			hashes.set(name, known);
			const copies: [Suffix, string][] = [];
			for (const suffix of SUFFIXES) {
				const copied = statCopy(name, suffix);
				if (!copied) continue;
				try {
					const content = UNPACK[suffix](fs.readFileSync(`${file}.${suffix}`));
					if (hashOf(content) !== known.hash) throw new Error(`not a copy of ${name} as it is`);
					copies.push([suffix, lookOf(copied)]);
				} catch (error) {
					report(`${name}.${suffix}`, error);
				}
			}
			unchanged.set(name, { seen: known.seen, copies });
		} catch (error) {
			report(name, error);
		}
	}

	const look = (name: string): FirmwareFile | undefined => {
		const file = path.join(dir, name);
		const stat = fs.statSync(file, { throwIfNoEntry: false });
		if (!stat?.isFile()) return undefined;
		const seen = lookOf(stat);
		let known = hashes.get(name);
		if (known?.seen !== seen) {
			known = hashFile(file, stat);
			// Not kept if the file changed while it was read: the next request reads it again
			if (known.seen) hashes.set(name, known);
		}
		const found: FirmwareFile = {
			name,
			identity: { file: Bun.file(file), etag: `"${known.hash}"` },
			lastModified: new Date(stat.mtimeMs).toUTCString(),
			mtime: Math.trunc(stat.mtimeMs / 1000)
		};
		const start = unchanged.get(name);
		if (start) {
			const same =
				start.seen === seen &&
				start.copies.every(([suffix, was]) => {
					const copied = statCopy(name, suffix);
					return copied !== undefined && lookOf(copied) === was;
				});
			// Its copies, under the tag taken at the start, which is still the file's; or none until a restart
			if (same) {
				for (const [suffix] of start.copies) {
					const variant = { file: Bun.file(`${file}.${suffix}`), etag: `"${known.hash}-${suffix}"` };
					found[ENCODING[suffix]] = { ...variant, encoding: ENCODING[suffix] };
				}
			} else unchanged.delete(name);
		}
		return found;
	};

	return (name) => {
		if (!files.has(name)) return undefined;
		try {
			const found = look(name);
			failing.delete(name);
			return found;
		} catch (error) {
			report(name, error);
			return undefined;
		}
	};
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
	// The date it was sent with, and no other, as nginx's "if_modified_since exact": a file put back under an earlier
	// time is other bytes
	const since = Date.parse(request.headers.get('if-modified-since') ?? '');
	return Number.isFinite(since) && mtime === Math.trunc(since / 1000);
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
	const firmware = firmwareFolder(firmwareDir);
	const prefix = `${base}/firmware/`;

	const routes: Record<string, unknown> = {};
	for (const [pathname, route] of Object.entries(options.routes ?? {})) {
		// Firmware that was in static/ when the site was built is in the adapter's table too, and in its own lookup
		// for the files it serves: it is served below, like any other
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
				const file = firmware(name);
				if (file) return serveFirmware(request, file);
				// Never the adapter's: what it has under firmware/ is as it was when the site was built, with the
				// headers of then, which would answer 304 for a file that is gone, or fail to send it
				return finish(new Response('Not found', { status: 404 }));
			}
		}
		return inner ? finishLater(inner(request, server)) : finish(new Response('Not found', { status: 404 }));
	};

	return { ...options, routes, fetch };
}
