// POST /v1/audio/transcriptions: OpenAI's transcription request, answered by the engine on this server. Free, and
// best effort: a few transcriptions at a time (`slots`), a fixed number of recordings waiting in a queue
// (`queueMax`), and a request that finds the queue full is refused at once.
//
// What a request goes through, in order:
// 0. The key every VocaKey firmware carries (key.ts: a speed bump, not a secret), as `Authorization: Bearer`. Without
//    one of the server's keys: 401, before anything else is looked at, so that such a request takes no place in the
//    queue and none of its address's share. It is not free: its upload is still read to its end and thrown away, as
//    every early answer's is (handle()), for a minute at most.
// 1. Not ready (the model is still loading): 503.
// 2. Its address already has `perAddress` requests in flight, uploading, waiting or being transcribed: 429.
// 3. The queue is full, `queueMax` recordings waiting and every slot at work, or the uploads being read hold
//    `maxUploadBytes` already, from every address together: 503, at once, with the upload left unparsed. An upload
//    that would take them past it as it comes gets the same 503 then.
// 4. The form: multipart with `file`, a PCM WAV (wav.ts), and optionally `language` and `response_format`. `model`,
//    `prompt`, `temperature` and anything else are accepted and ignored (the firmware's `model` is `vocakey`: this
//    server's own model, whatever it is). Not a WAV, a bad field, a Content-Type whose boundary could be read more
//    than one way (boundaryOf()), or more parts than any client sends: 400. Over `maxAudioSeconds` of audio, or an
//    upload over `maxBodyBytes`, counted as it comes: 413. An upload still coming after `uploadSeconds`: 408. Of the
//    recording only the header is read here; the engine converts it, on its own threads.
// 5. Is there still a place? The queue may have filled while the upload came: 503 then. If not, the job is counted
//    in that same step, with nothing awaited between the look and the count: requests whose uploads end together
//    are let in one by one, and a burst gets the places there are and no more.
// 6. Into the queue (queue.ts). The request waits for its own job, for as long as the jobs ahead of it take: the
//    limit is on how many wait, and the server sets no time on the wait. A client does (the device stops waiting
//    after 60 s), so behind a full queue of long recordings a recording can still be waiting when its client gives
//    up. If the client goes away, the job leaves the queue and its place is free; one that is being transcribed is
//    given up: the engine gets the request's signal, and stops at its next step. Either way no work is done for
//    an answer nobody will read. A job that is given up is still a job, in its slot and counted for its address,
//    until the engine has let go of it (some seconds at most, engine.ts): the next job starts when the slot is
//    really free.
// 7. Its turn comes, and it is transcribed. A job that has started and still has its client runs to its end.
//
// Nothing of a request is kept. The recording lives in this module's memory until its job ends; the transcript goes
// into the response and nowhere else; an address is remembered only while it has a request in flight. The log gets
// counts and timings, summed over all requests, and never an address, a recording, a transcript or a header.

import { ApiError, badRequest, busy, failed, noKey, notReady, tooLarge, tooLong, tooMany, tooSlow } from './errors.ts';
import { acceptedKeys, Keys } from './key.ts';
import { startQueue, type JobQueue } from './queue.ts';
import { LANGUAGES, type Engine, type WavClip } from './types.ts';
import { parseWav, wavSeconds, WavError, type WavFormat } from './wav.ts';

export interface SttConfig {
	/** Transcriptions at a time. */
	slots: number;
	/** Recordings that may wait for a slot, not counting those being transcribed. 0: none waits. */
	queueMax: number;
	/** Requests one address may have in flight. */
	perAddress: number;
	/** The longest recording, in seconds of audio. */
	maxAudioSeconds: number;
	/** The largest upload, in bytes: the whole form, of which the recording is nearly all. */
	maxBodyBytes: number;
	/** An answer that was ready before its upload had come waits this many seconds at most for the rest of it. */
	drainSeconds: number;
	/** An upload has this many seconds to come, from the moment it is read. */
	uploadSeconds: number;
	/** Bytes of the uploads being read, held in memory at once, from every address together. */
	maxUploadBytes: number;
	/** The keys a request may carry, decoded (key.ts). */
	keys: Uint8Array[];
}

export const DEFAULTS: SttConfig = {
	// One transcription at a time, on two threads (STT_THREADS, config.ts): one copy of the model in memory
	slots: 1,
	// The owner's figure. It is a count, and says nothing of how long the wait is: 20 short dictations are through
	// in well under a minute, 20 long ones are not (AGENTS.md has the speeds)
	queueMax: 20,
	perAddress: 2,
	maxAudioSeconds: 120,
	// 120 s of 16 kHz mono 16-bit PCM is 3.84 MB
	maxBodyBytes: 4 * 1024 * 1024,
	// As long as a device waits for its answer at all (STT_TIMEOUT_MS)
	drainSeconds: 60,
	// The same: a device's upload takes some seconds (PERF_REPORT.md), and Bun's own idle timeout starts again at
	// every byte, so without this an upload that trickled would be read, and what came of it held, for as long as it
	// liked. Past it the upload is let go of and answered 408; the connection stays, as after drain()'s end
	uploadSeconds: 60,
	// An upload takes about 3.5 times its size at its peak, while it is read and taken apart (measured on Bun
	// 1.4.5): 64 MiB of them, 16 recordings of 4 MiB at once, take some 220 MiB, in the process that also serves the
	// site. Counted as they come, so a slow upload holds next to none of it
	maxUploadBytes: 64 * 1024 * 1024,
	keys: acceptedKeys(undefined)
};

const FORMATS = ['json', 'text', 'verbose_json'] as const;
/**
 * A form has this many parts at most. OpenAI's request has a dozen fields; a part costs the server far more than
 * its bytes, and 4 MiB of empty ones would be some 80,000.
 */
const MAX_FORM_PARTS = 32;
type Format = (typeof FORMATS)[number];

type Outcome = { text: string } | ApiError;

interface Job {
	id: string;
	/** The recording, as it was uploaded; let go of as soon as the engine has it, or the job leaves. */
	audio: WavClip | undefined;
	language: string | undefined;
	/** Seconds of audio. */
	seconds: number;
	state: 'waiting' | 'running' | 'done';
	/** performance.now() at each */
	arrived: number;
	started: number;
	/** The request's: aborted when the client has gone. */
	signal: AbortSignal;
	finish: (outcome: Outcome) => void;
	/** Set once the request is gone while the job still runs: called when it ends. */
	onEnd?: () => void;
}

/** The request's client went away: there is nobody to answer. */
const GONE = Symbol('gone');

export interface SttServiceOptions {
	/** Where the lines for the log go. */
	log?: (message: string) => void;
	/** In place of queue.ts's: for the tests. */
	startQueue?: typeof startQueue;
}

export class SttService {
	readonly config: SttConfig;
	readonly #log: (message: string) => void;
	readonly #newQueue: typeof startQueue;
	readonly #keys: Keys;
	/** Every job that waits or runs, in the order they arrived. */
	readonly #jobs = new Map<string, Job>();
	/** Requests in flight, by address. An address with none is not in it. */
	readonly #held = new Map<string, number>();
	/** Bytes of the uploads being read now, from every address together: what has come of each. */
	#uploadBytes = 0;
	#queue: JobQueue | undefined;
	#engine: Engine | undefined;
	/** stop() was called: what still runs is answered 503, not 500. */
	#stopping = false;
	/** start() and stop() under way: each is one thing, however often it is asked for. */
	#starting: Promise<void> | undefined;
	#stopped: Promise<void> | undefined;

	constructor(config: Partial<SttConfig> = {}, options: SttServiceOptions = {}) {
		this.config = { ...DEFAULTS, ...config };
		this.#log = options.log ?? ((message) => console.log(message));
		this.#newQueue = options.startQueue ?? startQueue;
		this.#keys = new Keys(this.config.keys);
	}

	/** Starts the queue. The service answers 503 until it also has an engine. Once stopped, it starts nothing. */
	async start(): Promise<void> {
		if (this.#queue || this.#stopping) return;
		this.#starting ??= this.#startQueue().finally(() => {
			this.#starting = undefined;
		});
		await this.#starting;
	}

	async #startQueue(): Promise<void> {
		const queue = await this.#newQueue({
			concurrency: this.config.slots,
			run: (id) => this.#run(id),
			// Long after any recording should be done: over twice the longest one's own length, where the engine
			// takes a quarter of it at the slowest it was measured
			expireSeconds: Math.ceil(this.config.maxAudioSeconds * 2 + 30),
			onError: (error) => this.#log(`stt: queue: ${firstLine(error)}`)
		});
		// stop() came while the queue was starting and found none to stop. This one is not kept: its timers
		// would hold the process up for good
		if (this.#stopping) {
			try {
				await queue.stop();
			} catch (error) {
				this.#stopFailed(error);
			}
			return;
		}
		this.#queue = queue;
	}

	/** The engine is loaded: from now on requests are taken. */
	setEngine(engine: Engine): void {
		this.#engine = engine;
	}

	/**
	 * Stops the service, for good. Whoever waits is answered 503 now, and so is whoever is being transcribed: the
	 * engine's close() fails its clips at once. It then waits for the engine's threads to end, which the process
	 * must do before it exits (engine.ts): up to some seconds when one is in the middle of a model run. Every call
	 * waits for that same end. It never rejects: a step that fails is logged, and the next is taken all the same.
	 */
	stop(): Promise<void> {
		this.#stopped ??= this.#stop();
		return this.#stopped;
	}

	async #stop(): Promise<void> {
		this.#stopping = true;
		for (const job of [...this.#jobs.values()]) {
			if (job.state !== 'waiting') continue;
			this.#end(job);
			job.finish(busy());
		}
		const engine = this.#engine;
		this.#engine = undefined;
		try {
			await engine?.close();
		} catch (error) {
			this.#stopFailed(error);
		}
		// A queue that is still starting stops by itself when it has started (#startQueue)
		await this.#starting?.catch(() => {});
		const queue = this.#queue;
		this.#queue = undefined;
		try {
			await queue?.stop();
		} catch (error) {
			this.#stopFailed(error);
		}
	}

	/** A step of the stop failed: it goes in the log, and the stop goes on. Never throws, not even for the log. */
	#stopFailed(error: unknown): void {
		try {
			this.#log(`stt: the stop failed: ${firstLine(error)}`);
		} catch {
			// Nowhere to say it
		}
	}

	/** GET /v1/health: whether requests are taken, and how many are being transcribed and waiting. Nothing else. */
	health(): { ready: boolean; running: number; waiting: number } {
		let running = 0;
		let waiting = 0;
		for (const job of this.#jobs.values()) {
			if (job.state === 'running') running++;
			else if (job.state === 'waiting') waiting++;
		}
		return { ready: this.#engine !== undefined && this.#queue !== undefined, running, waiting };
	}

	/** Bytes of the uploads being read now. For the tests. */
	uploadBytes(): number {
		return this.#uploadBytes;
	}

	/** Where the queue is kept: '' for memory. For the tests. */
	async queueFile(): Promise<string | undefined> {
		return this.#queue?.file();
	}

	/** One request. `address` is the client's, only to count its requests in flight. */
	async handle(request: Request, address: string): Promise<Response> {
		const response = await this.#respond(request, address);
		// An answer that was ready before the upload was read (401, 429, 503, a 413 by the upload's length, stated
		// or counted) still waits for the upload to end, and throws it away as it comes, unparsed and unkept. Bun
		// would otherwise close the connection under a client that is still sending: a device, which reads the
		// answer only after it has sent everything, would see a broken connection in place of the status, and so
		// would the proxy in front of this server (a 502). That matters most for the 401: its message is for a
		// device to show. The wait has an end (drainSeconds): an upload that goes on past it is not a device's.
		await drain(request, this.config.drainSeconds * 1000);
		return response;
	}

	async #respond(request: Request, address: string): Promise<Response> {
		const arrived = performance.now();
		// First, and from the header alone. The header is never logged
		if (!this.#keys.accepts(request.headers.get('authorization'))) return noKey().response();
		if (!this.#engine || !this.#queue) return notReady().response();
		const held = this.#held.get(address) ?? 0;
		if (held >= this.config.perAddress) return tooMany().response();
		this.#held.set(address, held + 1);
		let released = false;
		const release = (): void => {
			if (released) return;
			released = true;
			const left = (this.#held.get(address) ?? 1) - 1;
			if (left > 0) this.#held.set(address, left);
			else this.#held.delete(address);
		};

		const mine: { job?: Job } = {};
		try {
			return await this.#transcribe(request, arrived, mine);
		} catch (error) {
			if (error === GONE) {
				// Nobody reads this
				return new Response(null, { status: 499 });
			}
			if (error instanceof ApiError) return error.response();
			// Whatever went wrong under a service that is stopping (its queue is closed) is the stop, not a failure
			if (this.#stopping) return busy().response();
			this.#log(`stt: a request failed: ${firstLine(error)}`);
			return failed().response();
		} finally {
			// A transcription whose request is over (its client went away) is given up by the engine: its address
			// stays counted for as long as that takes, as the job itself does (#run)
			if (mine.job?.state === 'running') mine.job.onEnd = release;
			else release();
		}
	}

	async #transcribe(request: Request, arrived: number, mine: { job?: Job }): Promise<Response> {
		const queue = this.#queue!;
		// Before the upload is read: a queue that is full already answers at once, and the upload is not looked at.
		// So does a server whose uploads hold all the memory they may: until it is a job, an upload takes memory in the
		// process that also serves the site, and an address's share alone would let many addresses take any amount
		const budget = this.config.maxUploadBytes;
		if (this.#full() || this.#uploadBytes >= budget) throw busy();
		const upload = { bytes: 0 };
		/** Counts a piece of the upload as it comes, or answers 503 for one that would take the uploads past it. */
		const hold = (bytes: number): void => {
			if (this.#uploadBytes + bytes > budget) throw busy();
			this.#uploadBytes += bytes;
			upload.bytes += bytes;
		};
		const { audio, seconds, format, language } = await this.#take(request, hold).finally(() => {
			this.#uploadBytes -= upload.bytes;
		});
		// An upload takes its time, and the service may have been stopped meanwhile: its queue takes no more jobs
		if (this.#stopping) throw busy();

		// Again, now that the upload is here, and in one step with being counted (below, with nothing awaited
		// between): requests whose uploads end at the same moment would otherwise all be let in on the same count,
		// each as if the last place were its own
		if (this.#full()) throw busy();
		const { promise, resolve } = Promise.withResolvers<Outcome>();
		const job: Job = {
			id: crypto.randomUUID(),
			audio,
			language,
			seconds,
			state: 'waiting',
			arrived,
			started: 0,
			signal: request.signal,
			finish: resolve
		};
		this.#jobs.set(job.id, job);
		mine.job = job;

		const signal = request.signal;
		const { promise: gone, resolve: leave } = Promise.withResolvers<typeof GONE>();
		const onAbort = (): void => leave(GONE);
		if (signal.aborted) onAbort();
		else signal.addEventListener('abort', onAbort, { once: true });

		try {
			await queue.add(job.id);
			// For as long as its turn takes to come: the client is the one that gives up waiting, not the server
			const outcome = await Promise.race([promise, gone]);
			// The engine gives a clip up on the same signal: whichever of the two was told first, the client is gone
			if (outcome === GONE || signal.aborted) throw GONE;
			if (outcome instanceof ApiError) throw outcome;
			return answer(format, outcome.text, language, seconds);
		} finally {
			signal.removeEventListener('abort', onAbort);
			if (job.state === 'waiting') {
				this.#end(job);
				queue.remove(job.id).catch((error) => this.#log(`stt: queue: ${firstLine(error)}`));
			}
		}
	}

	/**
	 * Reads a request's upload: its recording, or an error. Only the WAV file's header is read here. The recording
	 * is converted by the engine, on the thread that transcribes it, when the job's turn has come: that is work
	 * (wav.ts), and this thread also serves the website.
	 */
	async #take(
		request: Request,
		hold: (bytes: number) => void
	): Promise<{ audio: WavClip; seconds: number; format: Format; language: string | undefined }> {
		const config = this.config;
		const { file, format, language } = await readForm(request, config, hold);
		const bytes = new Uint8Array(await file.arrayBuffer());
		let wav: WavFormat;
		try {
			wav = parseWav(bytes);
		} catch (error) {
			if (error instanceof WavError) throw badRequest(error.message, 'unsupported_audio');
			throw error;
		}
		const seconds = wavSeconds(wav);
		if (seconds > config.maxAudioSeconds) throw tooLong(config.maxAudioSeconds);
		if (wav.frames === 0) throw badRequest('The recording is empty.', 'empty_audio');
		if (request.signal.aborted) throw GONE;
		return { audio: { bytes, wav }, seconds, format, language };
	}

	/**
	 * Whether there is no place for one more job: every slot is taken, and `queueMax` jobs wait. Every job is counted,
	 * against the slots and the places together, and not the waiting ones against the places alone: a job waits from
	 * the moment it is let in until a worker has it, some milliseconds later, even when a slot is free for it. Counted
	 * apart, a burst at an idle server would get one place fewer than there are, and with no places at all nothing
	 * would ever be let in.
	 */
	#full(): boolean {
		return this.#jobs.size >= this.config.slots + this.config.queueMax;
	}

	/** The queue's worker: a job's turn has come. Never throws. */
	async #run(id: string): Promise<void> {
		const job = this.#jobs.get(id);
		// Gone from the queue meanwhile: its request answered already, or left
		if (!job || job.state !== 'waiting') return;
		const engine = this.#engine;
		const audio = job.audio;
		if (!engine || !audio) {
			this.#end(job);
			job.finish(busy());
			return;
		}
		job.state = 'running';
		job.started = performance.now();
		job.audio = undefined;

		let outcome: Outcome;
		try {
			// With the request's signal: the engine gives the clip up when the client has gone, and says so here
			// only when its thread has let go of the clip. Until then this job keeps its slot: the next job's work
			// is then its own, and not the wait for a thread that is still busy
			const options = { signal: job.signal, ...(job.language ? { language: job.language } : {}) };
			const text = await engine.transcribe(audio, options);
			// One line for each transcription: when, how much audio, how long it waited and took. Never the address,
			// the language, the text or anything of the request beyond those
			const waited = (job.started - job.arrived) / 1000;
			const took = (performance.now() - job.started) / 1000;
			this.#log(
				`stt: ${new Date().toISOString().slice(0, 19)}Z transcribed ${job.seconds.toFixed(1)} s of audio in ` +
					`${took.toFixed(2)} s (waited ${waited.toFixed(1)} s)`
			);
			outcome = { text };
		} catch (error) {
			// Given up, because the client went away or the server is stopping: not a failure, and nothing to log
			if (job.signal.aborted || this.#stopping) outcome = busy();
			else {
				this.#log(`stt: a transcription failed: ${firstLine(error)}`);
				outcome = failed();
			}
		}
		this.#end(job);
		job.finish(outcome);
	}

	/** A job is over, however it went: its recording is let go of, and it is forgotten. */
	#end(job: Job): void {
		job.state = 'done';
		job.audio = undefined;
		this.#jobs.delete(job.id);
		job.onEnd?.();
	}
}

/**
 * Reads what is left of a request's upload and keeps none of it, for `ms` at most. An upload that is still coming
 * then is let go of, and the answer goes out. Bun keeps the connection all the same, and throws away whatever more
 * comes on it without holding any of it (memory stayed flat, on Bun 1.4.5), until the client closes it or is silent
 * for Bun's idle timeout. Without that end, a client that sent a byte now and then would have its request read, and
 * its answer held back, for as long as it liked, and one without the key at no cost at all: such a request takes
 * none of its address's share.
 */
async function drain(request: Request, ms: number): Promise<void> {
	const body = request.body;
	if (!body || body.locked) return;
	const reader = body.getReader();
	const timer = setTimeout(() => void reader.cancel().catch(() => {}), ms);
	try {
		while (!(await reader.read()).done);
	} catch {
		// The client left, or sent more than the server reads at all: either way there is nothing more to wait for
	} finally {
		clearTimeout(timer);
		reader.releaseLock();
	}
}

/**
 * A request's body, whole, if it is no more than `max` bytes. It is counted as it comes: a body that says nothing
 * of its length (a chunked upload) is refused at the byte that makes it too large, and not once all of it is in
 * memory, which could be twice the limit (Bun itself stops at 8 MiB). What has come by then is let go of; the rest
 * is for drain() to throw away. Each piece is also counted by `hold`, which throws to refuse it. A body still coming
 * after `seconds` is let go of, and answered 408: as after drain()'s end, Bun keeps the connection, and throws away
 * what more comes on it.
 */
async function readBody(
	request: Request,
	max: number,
	seconds: number,
	hold: (bytes: number) => void
): Promise<Uint8Array<ArrayBuffer>> {
	const chunks: Uint8Array[] = [];
	let size = 0;
	const reader = request.body?.getReader();
	let late = false;
	const timer = setTimeout(() => {
		late = true;
		void reader?.cancel().catch(() => {});
	}, seconds * 1000);
	try {
		for (;;) {
			const { done, value } = (await reader?.read()) ?? { done: true, value: undefined };
			// Let go of: the read that was waiting ends as if the body had
			if (late) throw tooSlow(seconds);
			if (done) break;
			size += value.byteLength;
			if (size > max) throw tooLarge(max);
			hold(value.byteLength);
			chunks.push(value);
		}
	} catch (error) {
		if (error instanceof ApiError) throw error;
		if (late) throw tooSlow(seconds);
		if (request.signal.aborted) throw GONE;
		throw badRequest('The form could not be read.', 'bad_form');
	} finally {
		clearTimeout(timer);
		reader?.releaseLock();
	}
	const body = new Uint8Array(size);
	let at = 0;
	for (const chunk of chunks) {
		body.set(chunk, at);
		at += chunk.byteLength;
	}
	return body;
}

/** A boundary: RFC 2046's characters, 1 to 70 of them, in quotes or not (a space only in quotes, and not last). */
const BOUNDARY = /^boundary=(?:"([\w'()+,\-./:=? ]{0,69}[\w'()+,\-./:=?])"|([\w'()+,\-./:=?]{1,70}))$/i;
/** A charset, which Apache HttpClient (and so openai-java) and feign-form send beside the boundary. */
const CHARSET = /^charset=(?:[\w.:+-]{1,40}|"[\w.:+-]{1,40}")$/i;

/**
 * The boundary of a request's Content-Type, or undefined: multipart/form-data with one boundary (BOUNDARY), and a
 * charset at most (CHARSET), before or after it. The parts are counted by that boundary and the parser is handed it
 * alone, so the two cannot read the header differently. Any other header is refused, and not guessed at: another
 * parameter, a quote in a quoted value or a space by the `=` is where parsers part ways, and one that reads a
 * boundary the count did not would take apart a form of any number of parts. No value either parameter may have
 * holds a semicolon, so a header is cut at each, and a quoted value that held one fails as its pieces.
 */
function boundaryOf(type: string): string | undefined {
	const [media, ...parameters] = type.split(';');
	if (media.toLowerCase() !== 'multipart/form-data') return undefined;
	let boundary: string | undefined;
	let charset = false;
	for (const parameter of parameters.map((text) => text.replace(/^[ \t]+/, ''))) {
		const match = BOUNDARY.exec(parameter);
		if (match && boundary === undefined) boundary = match[1] ?? match[2];
		else if (CHARSET.test(parameter) && !charset) charset = true;
		else return undefined;
	}
	return boundary;
}

/** How many parts a multipart body has, counted up to `limit` + 1: its boundary lines, less the closing one. */
function countParts(body: Uint8Array, boundary: string, limit: number): number {
	const bytes = Buffer.from(body.buffer, body.byteOffset, body.byteLength);
	// ASCII, by BOUNDARY: as a string it is searched for as the very bytes it is
	const line = `--${boundary}`;
	let lines = 0;
	for (let at = bytes.indexOf(line); at >= 0 && lines <= limit + 1; at = bytes.indexOf(line, at + line.length)) lines++;
	return lines - 1;
}

/** The form's fields, checked. The upload is read here, whole, and each piece of it counted by `hold`. */
async function readForm(
	request: Request,
	{ maxBodyBytes, uploadSeconds }: SttConfig,
	hold: (bytes: number) => void
): Promise<{ file: Blob; format: Format; language: string | undefined }> {
	const type = request.headers.get('content-type') ?? '';
	if (!type.toLowerCase().startsWith('multipart/form-data')) {
		throw badRequest('Send the recording as multipart/form-data.', 'not_multipart');
	}
	const boundary = boundaryOf(type);
	if (boundary === undefined) throw badRequest("The form's boundary could not be read.", 'bad_boundary');
	// By what the upload says its length is, before any of it is read
	const length = request.headers.get('content-length');
	if (length !== null && Number(length) > maxBodyBytes) throw tooLarge(maxBodyBytes);
	// And by what really comes. The limit is on the whole upload, whatever is in it: fields that nobody reads
	// take the server's memory like the recording does
	const body = await readBody(request, maxBodyBytes, uploadSeconds, hold);
	// Before the form is taken apart, which is where its parts cost
	if (countParts(body, boundary, MAX_FORM_PARTS) > MAX_FORM_PARTS) {
		throw badRequest('The form has too many fields.', 'too_many_fields');
	}

	let form: FormData;
	try {
		// By the boundary the parts were counted by, and not by the header as it came
		const counted = `multipart/form-data; boundary="${boundary}"`;
		form = await new Response(body, { headers: { 'content-type': counted } }).formData();
	} catch {
		throw badRequest('The form could not be read.', 'bad_form');
	}

	const format = text(form, 'response_format') ?? 'json';
	if (!(FORMATS as readonly string[]).includes(format)) {
		throw badRequest('response_format must be json, text or verbose_json.', 'unsupported_response_format');
	}
	const file = form.get('file');
	if (file === null) throw badRequest('The recording is missing: send it as "file".', 'missing_file');
	if (typeof file === 'string') throw badRequest('"file" must be a WAV file.', 'unsupported_audio');

	return { file, format: format as Format, language: languageOf(text(form, 'language')) };
}

const text = (form: FormData, name: string): string | undefined => {
	const value = form.get(name);
	return typeof value === 'string' && value.trim() !== '' ? value.trim() : undefined;
};

/**
 * `language` as the engine takes it: one of its own (ISO 639-1; "en-US" counts as "en"), or none, which lets it
 * detect the language. A language it does not know is not an error: the device sends whatever its settings say.
 */
function languageOf(value: string | undefined): string | undefined {
	const code = value?.toLowerCase().split(/[-_]/)[0];
	return (LANGUAGES as readonly string[]).includes(code ?? '') ? code : undefined;
}

function answer(format: Format, transcript: string, language: string | undefined, seconds: number): Response {
	const headers = { 'cache-control': 'no-store' };
	if (format === 'text') {
		return new Response(`${transcript}\n`, { headers: { ...headers, 'content-type': 'text/plain; charset=utf-8' } });
	}
	if (format === 'verbose_json') {
		return Response.json(
			{ task: 'transcribe', ...(language ? { language } : {}), duration: Math.round(seconds * 1000) / 1000, text: transcript },
			{ headers }
		);
	}
	return Response.json({ text: transcript }, { headers });
}

/** An error as one short line for the log. */
function firstLine(error: unknown): string {
	const message = error instanceof Error ? error.message : String(error);
	return message.split('\n')[0].slice(0, 200);
}
