// Renders static/favicon.ico from static/favicon.svg: the same drawing at 16, 32 and 48 px, each a PNG in one ICO.
// It is for what asks for /favicon.ico by that name or cannot use an SVG icon (Safari before 26, for one). Run it
// again whenever favicon.svg changes, and commit both.
//
// Playwright is not one of the site's dependencies (see og.mjs), so install it without saving, once:
//
//   cd web && npm i --no-save playwright && npx playwright install chromium
//
// Then, with no server needed:
//
//   node scripts/favicon.mjs [out.ico]
import { chromium } from 'playwright';
import { readFile, writeFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';

/** The sizes in the file: tabs and bookmarks (16, and 32 at 2x), and the Windows taskbar (48). */
const SIZES = [16, 32, 48];

const svg = await readFile(new URL('../static/favicon.svg', import.meta.url));
const out = process.argv[2] ?? fileURLToPath(new URL('../static/favicon.ico', import.meta.url));
const src = `data:image/svg+xml;base64,${svg.toString('base64')}`;

const browser = await chromium.launch();
const pngs = [];
try {
	const page = await browser.newPage({ deviceScaleFactor: 1 });
	for (const size of SIZES) {
		await page.setViewportSize({ width: size, height: size });
		await page.setContent(
			`<style>html,body{margin:0;background:transparent}img{display:block}</style>` +
				`<img src="${src}" width="${size}" height="${size}">`
		);
		await page.locator('img').evaluate((img) => img.decode());
		pngs.push(await page.locator('img').screenshot({ omitBackground: true, type: 'png' }));
	}
} finally {
	await browser.close();
}

// ICONDIR, then one ICONDIRENTRY per image, then the images: PNG data as is (Windows Vista on, every browser)
const HEADER = 6;
const ENTRY = 16;
const head = Buffer.alloc(HEADER + ENTRY * pngs.length);
head.writeUInt16LE(0, 0); // reserved
head.writeUInt16LE(1, 2); // 1: an icon
head.writeUInt16LE(pngs.length, 4);
let offset = head.length;
pngs.forEach((png, i) => {
	const at = HEADER + ENTRY * i;
	head.writeUInt8(SIZES[i], at); // width (0 would mean 256)
	head.writeUInt8(SIZES[i], at + 1); // height
	head.writeUInt8(0, at + 2); // no palette
	head.writeUInt8(0, at + 3); // reserved
	head.writeUInt16LE(1, at + 4); // colour planes
	head.writeUInt16LE(32, at + 6); // bits per pixel
	head.writeUInt32LE(png.length, at + 8);
	head.writeUInt32LE(offset, at + 12);
	offset += png.length;
});
await writeFile(out, Buffer.concat([head, ...pngs]));
console.log(`${out}: ${SIZES.join(', ')} px, ${offset} bytes`);
