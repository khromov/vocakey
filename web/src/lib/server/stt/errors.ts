// The API's errors, in OpenAI's shape: {"error": {"message", "type", "code"}}.
//
// A device shows the message on a small screen, so each is one short sentence. It maps the status, not the code:
// 401 the request does not carry the key (key.ts), 400 a request the server cannot use, 413 a recording too long or
// too large, 408 an upload that took too long to come, 429 this address already has its share in flight, 503 busy
// or not ready yet (try again), 500 the transcription itself failed.

export type ErrorType = 'invalid_request_error' | 'rate_limit_error' | 'server_error';

export class ApiError extends Error {
	readonly status: number;
	readonly type: ErrorType;
	readonly code: string;
	/** Seconds after which trying again makes sense, for Retry-After. */
	readonly retryAfter?: number;

	constructor(status: number, type: ErrorType, code: string, message: string, retryAfter?: number) {
		super(message);
		this.status = status;
		this.type = type;
		this.code = code;
		this.retryAfter = retryAfter;
	}

	response(): Response {
		const headers: Record<string, string> = { 'cache-control': 'no-store' };
		if (this.status === 401) headers['www-authenticate'] = 'Bearer';
		if (this.retryAfter !== undefined) headers['retry-after'] = String(Math.max(1, Math.ceil(this.retryAfter)));
		return Response.json(
			{ error: { message: this.message, type: this.type, code: this.code } },
			{ status: this.status, headers }
		);
	}
}

/** No key, or not one of the server's. The device that gets this carries an old one: its firmware is out of date. */
export const noKey = (): ApiError =>
	new ApiError(401, 'invalid_request_error', 'invalid_api_key', 'Update the VocaKey firmware.');

export const badRequest = (message: string, code = 'invalid_request'): ApiError =>
	new ApiError(400, 'invalid_request_error', code, message);

export const tooLong = (seconds: number): ApiError =>
	new ApiError(413, 'invalid_request_error', 'audio_too_long', `Recording too long: ${seconds} seconds at most.`);

export const tooLarge = (bytes: number): ApiError =>
	new ApiError(
		413,
		'invalid_request_error',
		'audio_too_large',
		`Recording too large: ${(bytes / 1e6).toFixed(1)} MB at most.`
	);

/** An upload still coming after `seconds`. The device shows it as "Server error 408". */
export const tooSlow = (seconds: number): ApiError =>
	new ApiError(408, 'invalid_request_error', 'upload_timeout', `Upload too slow: ${seconds} seconds at most.`);

export const tooMany = (): ApiError =>
	new ApiError(429, 'rate_limit_error', 'rate_limit_exceeded', 'Too many recordings at once. Wait for one to finish.', 2);

export const busy = (retryAfter = 5): ApiError =>
	new ApiError(503, 'server_error', 'server_busy', 'VocaKey server is busy. Try again soon.', retryAfter);

export const notReady = (): ApiError =>
	new ApiError(503, 'server_error', 'not_ready', 'VocaKey server is starting. Try again soon.', 15);

export const failed = (): ApiError =>
	new ApiError(500, 'server_error', 'transcription_failed', 'Transcription failed. Try again.');

export const methodNotAllowed = (allow: string): Response =>
	Response.json(
		{ error: { message: `Use ${allow}.`, type: 'invalid_request_error', code: 'method_not_allowed' } },
		{ status: 405, headers: { allow, 'cache-control': 'no-store' } }
	);
