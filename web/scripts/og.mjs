// Renders the share image, static/og.png (1200 × 630), from the site's /og/ page (src/routes/og/), so the picture is
// the real headline type and the real 3D device rather than a hand-made mock-up. Run it again whenever the hero's
// headline, the device or the price changes, and commit the PNG.
//
// Playwright is not one of the site's dependencies (nothing else needs it), so install it without saving, once:
//
//   cd web && npm i --no-save playwright && npx playwright install chromium
//
// Then, with the dev server (npm run dev) or a preview server (npm run build && npm run preview) running:
//
//   node scripts/og.mjs http://localhost:5173/og/ [out.png]
//
// It writes static/og.png unless given another path. Headless Chromium has no GPU, so WebGL runs on SwiftShader
// (software): slow, but the same picture every time.
import { chromium } from 'playwright';
import { fileURLToPath } from 'node:url';

const W = 1200;
const H = 630;
/** SwiftShader is slow, and the screen's frames load first: be patient before calling it stuck. */
const READY_TIMEOUT_MS = 60_000;

const url = process.argv[2] ?? 'http://localhost:5173/og/';
const out = process.argv[3] ?? fileURLToPath(new URL('../static/og.png', import.meta.url));

const browser = await chromium.launch({
	args: ['--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist']
});
try {
	const page = await browser.newPage({
		viewport: { width: W, height: H },
		deviceScaleFactor: 1,
		// The page asks for the still pose and resting screen itself; this also stills anything else that moves
		reducedMotion: 'reduce'
	});
	const errors = [];
	page.on('pageerror', (e) => errors.push(e.message));
	page.on('console', (m) => {
		if (m.type() === 'error') errors.push(m.text());
	});

	await page.goto(url, { waitUntil: 'networkidle' });
	// The page sets data-ready once the device's screen shows Ready and the fonts are in
	await page.waitForSelector('[data-og][data-ready]', { timeout: READY_TIMEOUT_MS }).catch((err) => {
		throw new Error(`The device's screen never showed Ready. ${errors.join(' | ')}`, { cause: err });
	});
	// Without WebGL the stage shows its flat stand-in, which is no picture to share
	if (!(await page.$('[data-og] canvas.stage-canvas'))) {
		throw new Error('No WebGL: the stage fell back to the flat device. ' + errors.join(' | '));
	}
	if (errors.length) console.warn('The page reported:\n  ' + errors.join('\n  '));

	await page.locator('[data-og]').screenshot({ path: out, animations: 'disabled' });
	console.log(`${out} (${W} × ${H})`);
} finally {
	await browser.close();
}
