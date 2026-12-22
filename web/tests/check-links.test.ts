// The link check (scripts/check-links.mjs) on a small made-up build. The script finds the build, site.ts and
// headings.js from where it is, so each run copies it into a folder laid out as web/ is, with the build in it.
import { afterAll, describe, expect, test } from 'bun:test';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { FIRMWARE_NAME } from '#lib/server/front.ts';

const WEB = path.resolve(import.meta.dir, '..');
const roots: string[] = [];
afterAll(() => {
	for (const root of roots) fs.rmSync(root, { recursive: true, force: true });
});

function write(file: string, text: string): void {
	fs.mkdirSync(path.dirname(file), { recursive: true });
	fs.writeFileSync(file, text);
}

/**
 * The link check's exit code and output on a build of these pages (by their path in build/prerendered/; any other
 * file there as it is), with /favicon.ico beside them, and a file next to the build that no link may reach
 * (web/secret.txt).
 */
function checkLinks(pages: Record<string, string>): { code: number; out: string } {
	const root = fs.mkdtempSync(path.join(os.tmpdir(), 'vocakey-links-'));
	roots.push(root);
	const web = path.join(root, 'web');
	for (const file of ['scripts/check-links.mjs', 'src/lib/site.ts', 'src/lib/server/headings.js']) {
		write(path.join(web, file), fs.readFileSync(path.join(WEB, file), 'utf8'));
	}
	write(path.join(web, 'package.json'), JSON.stringify({ type: 'module', imports: { '#lib/*': './src/lib/*' } }));
	fs.symlinkSync(path.join(WEB, 'node_modules'), path.join(web, 'node_modules'));
	write(path.join(web, 'secret.txt'), 'not of the site');
	write(path.join(web, 'build/client/favicon.ico'), '');
	for (const [page, body] of Object.entries(pages)) {
		const text = page.endsWith('.html') ? `<!doctype html><html><body>${body}</body></html>` : body;
		write(path.join(web, 'build/prerendered', page), text);
	}
	const run = Bun.spawnSync([process.execPath, path.join(web, 'scripts/check-links.mjs')], {
		env: { ...process.env, BASE_PATH: '' }
	});
	return { code: run.exitCode, out: `${run.stdout}${run.stderr}` };
}

const a = (href: string): string => `<a href="${href}">x</a>`;

describe('check-links', () => {
	test('passes links that stay on the site and name a file, and links to other sites', () => {
		const { code, out } = checkLinks({
			'index.html': [
				'./docs/hardware/',
				'docs/hardware/#top',
				'/favicon.ico',
				'/f%61vicon.ico',
				'docs/h%61rdware/',
				// A file of a page's, which is served under its own name
				'docs/hardware/__data.json',
				// Firmware, which CI adds after the build: not looked for
				'/firmware/app.bin',
				'firmware/vocakey-1.2+3.bin',
				'/firmware/app%2ebin',
				'https://vocakey.dev/docs/hardware/',
				'https://example.com/'
			]
				.map(a)
				.join(''),
			'docs/hardware/index.html': `<h2 id="top">Top</h2>${a('../../')}${a('../../favicon.ico')}`,
			'docs/hardware/__data.json': '{}'
		});
		expect(out).toContain('check-links: 13 links on 2 pages resolve (1 to other sites, not fetched)');
		expect(code).toBe(0);
	});

	test('fails a link with no scheme that starts with //, whatever its host, naming it', () => {
		const refs = [
			'//evil.com/',
			'/\\evil.com',
			'\\/evil.com',
			'\\\\evil.com',
			'//evil.com/favicon.ico',
			'//evil.com/docs/hardware/',
			// The check's own stand-in for the site's host, which resolves to the page's origin, and the site's real one
			'//site/favicon.ico',
			'//SITE/',
			'/\\site/docs/hardware/',
			'\\\\site\\favicon.ico',
			'//site:80/favicon.ico',
			'//user@site/',
			'//site',
			'//vocakey.dev/docs/hardware/',
			// What the URL parser drops: C0 controls and spaces at the start, tabs and newlines anywhere
			' //evil.com/',
			'\u0001//evil.com/',
			'/\t/evil.com',
			'\n/\n\\evil.com'
		];
		const { code, out } = checkLinks({ 'index.html': refs.map(a).join(''), 'docs/hardware/index.html': '' });
		expect(code).toBe(1);
		expect(out).toContain(`check-links: ${refs.length} broken of ${refs.length} links on 2 pages`);
		for (const ref of refs) expect(out).toContain(`index.html: ${ref}: no link may start with // and no scheme`);
	});

	test('fails a path the server answers 404: one with an empty segment, or a page under its own name', () => {
		const refs = [
			'docs//hardware/',
			'docs/hardware//',
			'/.//docs/hardware/',
			'/docs/hardware/index.html',
			'docs/hardware/index.html#top',
			'index.html',
			'/index.html'
		];
		const { code, out } = checkLinks({
			'index.html': refs.map(a).join(''),
			'docs/hardware/index.html': '<h2 id="top">Top</h2>'
		});
		expect(code).toBe(1);
		expect(out).toContain(`check-links: ${refs.length} broken of ${refs.length} links on 2 pages`);
		for (const ref of refs) expect(out).toContain(`index.html: ${ref}: no such file`);
	});

	// The %2f rule stops each of these first, so this does not test onDisk()'s guard against a file outside the build:
	// on POSIX no link reaches it
	test('fails a path with an encoded slash, which the server does not serve', () => {
		const refs = ['%2e%2e%2f%2e%2e%2fsecret.txt', '..%2f..%2fsecret.txt', 'docs%2fhardware/', 'docs%2Fhardware/index.html'];
		const { code, out } = checkLinks({
			'index.html': refs.map(a).join(''),
			'docs/hardware/index.html': a('%2e%2e%2f%2e%2e%2f%2e%2e%2f%2e%2e%2fsecret.txt')
		});
		expect(code).toBe(1);
		for (const ref of refs) expect(out).toContain(`index.html: ${ref}: no such file`);
		expect(out).toContain('docs/hardware/index.html: %2e%2e%2f%2e%2e%2f%2e%2e%2f%2e%2e%2fsecret.txt: no such file');
	});

	test('fails a link into firmware/ with a name the server does not serve there', () => {
		const refs = [
			'firmware/..%2f..%2fsecret.txt',
			'/firmware/sub%2fapp.bin',
			'/firmware/sub/app.bin',
			'firmware//app.bin',
			'/firmware/.hidden',
			'/firmware/app.bin.gz',
			'/firmware/%zz',
			'/firmware/'
		];
		const { code, out } = checkLinks({ 'index.html': refs.map(a).join(''), 'docs/hardware/index.html': '' });
		expect(code).toBe(1);
		expect(out).toContain(`check-links: ${refs.length} broken of ${refs.length} links on 2 pages`);
		for (const ref of refs) expect(out).toContain(`index.html: ${ref}: not a name the server serves from firmware/`);
	});

	test("holds firmware names to the server's own rule (front.ts)", () => {
		const script = fs.readFileSync(path.join(WEB, 'scripts/check-links.mjs'), 'utf8');
		expect(script).toContain(`const FIRMWARE_NAME = ${FIRMWARE_NAME};`);
	});
});
