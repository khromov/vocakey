// The docs' heading ids and character references (headings.js), which the docs pages and the link check share.
import { describe, expect, test } from 'bun:test';
import { anchorsIn, decodeEntities } from '#lib/server/headings.js';

/** What every object has, and NAMED must not answer for. */
const INHERITED = ['constructor', 'toString', 'valueOf', 'hasOwnProperty', 'isPrototypeOf', 'propertyIsEnumerable', 'toLocaleString'];

describe('decodeEntities', () => {
	test('decodes the named references it knows, and numeric ones', () => {
		expect(decodeEntities('Fish &amp; chips &rarr; &#38; &#x26;')).toBe('Fish & chips → & &');
	});

	test('leaves a name it does not know as it is written', () => {
		expect(decodeEntities('a &bogus; b')).toBe('a &bogus; b');
	});

	test("leaves the names of an object's own members as they are written", () => {
		for (const name of INHERITED) expect(decodeEntities(`a &${name}; b`)).toBe(`a &${name}; b`);
	});
});

describe('anchorsIn', () => {
	test("gives a heading with a reference GitHub's id", () => {
		expect([...anchorsIn('## Fish &amp; chips\n')]).toEqual(['fish--chips']);
	});

	test('reads &toString; in a heading as text, as GitHub does', () => {
		expect([...anchorsIn('## Escape &toString; now\n\n## &constructor;\n')]).toEqual(['escape-tostring-now', 'constructor']);
	});
});
