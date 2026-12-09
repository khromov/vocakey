// Renders the device placeholder (src/lib/stage/placeholder/): the picture the home page shows where the 3D device
// goes until the stage has drawn its first frame, which is the same picture. It is photographed from the site's
// /placeholder/ page (src/routes/placeholder/), which renders the real stage. Run it again, and commit what it writes,
// whenever the stage's first frame changes: the device's model or materials, the hero pose, the intro's first pose,
// the camera (INTRO_DISTANCE, ELEVATION, the framing rule), the lights or reflections, or the idle float.
//
// Playwright is not one of the site's dependencies (nothing else needs it), so install it without saving, once:
//
//   cd web && npm i --no-save playwright && npx playwright install chromium
//
// Then, with the dev server (npm run dev) or a preview server (npm run build && npm run preview) running:
//
//   node scripts/placeholder.mjs http://localhost:5173/placeholder/
//
// It writes, in src/lib/stage/placeholder/: intro.webp, the intro's first frame, and rest.webp, the hero pose at rest
// (the first frame with reduced motion), both with the screen on Ready, and box.json, the images' size in device
// heights and in px. Run it again too when boot's still changes (tools/site_screens.py).
// Headless Chromium has no GPU, so WebGL runs on SwiftShader (software): slow, but the same picture every time.
import { chromium } from 'playwright';
import { mkdirSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { join } from 'node:path';

/** SwiftShader is slow at the booth's size: be patient before calling it stuck. */
const READY_TIMEOUT_MS = 120_000;

const url = process.argv[2] ?? 'http://localhost:5173/placeholder/';
const outDir = fileURLToPath(new URL('../src/lib/stage/placeholder/', import.meta.url));

const browser = await chromium.launch({
	args: ['--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist']
});
try {
	// One canvas pixel per CSS pixel: the page checks it got that
	const page = await browser.newPage({ viewport: { width: 1280, height: 800 }, deviceScaleFactor: 1 });
	const errors = [];
	page.on('pageerror', (e) => errors.push(e.message));
	page.on('console', (m) => {
		if (m.type() === 'error') errors.push(m.text());
	});

	await page.goto(url, { waitUntil: 'networkidle' });
	await page
		.waitForFunction(() => window.__placeholder || window.__placeholderError, null, { timeout: READY_TIMEOUT_MS })
		.catch((err) => {
			throw new Error(`The booth never finished. ${errors.join(' | ')}`, { cause: err });
		});
	const failed = await page.evaluate(() => window.__placeholderError);
	if (failed) throw new Error(`The booth could not take the pictures: ${failed}. ${errors.join(' | ')}`);
	if (errors.length) console.warn('The page reported:\n  ' + errors.join('\n  '));

	const { box, images } = await page.evaluate(() => window.__placeholder);
	mkdirSync(outDir, { recursive: true });
	for (const [pose, dataUrl] of Object.entries(images)) {
		const [head, data] = dataUrl.split(',');
		if (head !== 'data:image/webp;base64') throw new Error(`The browser did not encode WebP (${head})`);
		const file = join(outDir, `${pose}.webp`);
		const bytes = Buffer.from(data, 'base64');
		writeFileSync(file, bytes);
		console.log(`${file} (${(bytes.length / 1024).toFixed(1)} kB)`);
	}
	writeFileSync(join(outDir, 'box.json'), JSON.stringify(box, null, '\t') + '\n');
	console.log(`box: ${box.w} × ${box.h} device heights, ${box.width} × ${box.height} px`);
} finally {
	await browser.close();
}
