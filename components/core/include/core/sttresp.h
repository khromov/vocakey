/* The transcript out of a transcription service's answer.
 *
 * VocaKey asks for response_format=json: OpenAI's gpt-4o-transcribe and
 * gpt-4o-mini-transcribe accept nothing else, and every OpenAI-compatible
 * server knows it. The body is then a JSON object with the transcript in its
 * "text" member, among others (usage, segments, ...). A server that ignores
 * the format and answers with the plain transcript is taken at its word.
 *
 * The body comes from the network, so this assumes nothing about it: no
 * member order, any whitespace, nested values skipped, every JSON string
 * escape decoded (\uXXXX, surrogate pairs included, to UTF-8; \u0000
 * dropped, since a NUL would end the transcript).
 *
 * It reads only as far as the transcript, and is lenient on the way there:
 * what follows "text" is not checked, and a bare value before it need only
 * look like a number or a literal. A plain-text answer that happens to start
 * with '{' is read as JSON, and refused unless it is.
 *
 * Pure, so it has a host test (test/host/test_sttresp.c). */
#pragma once

#include <stddef.h>

/* Writes the transcript in body[0..len) to out, NUL-terminated, cut short at
 * a character boundary if it does not fit in cap bytes. out may be body: the
 * decoded text is never longer than the JSON it came from. Returns its length,
 * or -1 for a JSON object without a "text" string, or one broken before it
 * (out is then ""). body may be NULL for an empty answer. */
int sttresp_text(const char *body, size_t len, char *out, size_t cap);
