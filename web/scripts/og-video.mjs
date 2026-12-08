// Renders the share video, static/og.mp4 (1200 × 630, 30 fps, one seamless loop), from the site's /og/ page with
// ?video: the share image's artboard (src/routes/og/), the device swaying gently about the still's pose while the
// headline, the line and the sticker stay put. Its poster and fallback is static/og.png (scripts/og.mjs), whose first
// frame it is: run this again whenever og.png changes, and commit both.
//
// Playwright is not one of the site's dependencies (nothing else needs it), so install it without saving, once:
//
//   cd web && npm i --no-save playwright && npx playwright install chromium
//
// It also needs ffmpeg with libx264: $FFMPEG, else Homebrew's (/opt/homebrew/bin/ffmpeg), else the one on PATH.
// Then, with the dev server (npm run dev) or a preview server (npm run build && npm run preview) running:
//
//   node scripts/og-video.mjs http://localhost:5173/og/ [out.mp4] [frames-dir]
//
// It writes static/og.mp4 unless given another path, and keeps the frames (PNG) only if given a directory for them.
// Headless Chromium has no GPU, so WebGL runs on SwiftShader (software): far too slow to film in real time. So each
// frame is posed and rendered on request, through the page's hook (window.__ogVideo.frame(t)), and photographed:
// the same frames every time, a few minutes for the whole loop.
import { chromium } from 'playwright';
import { execFileSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, rmSync, statSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const W = 1200;
const H = 630;
const FPS = 30;
/**
 * x264's constant quality: lower is better and larger. Most of the card stands still, so even this costs only about
 * 0.7 MB for the loop, and the screen's small type and the glass look as in the frames. 20 would be 0.3 MB but softens
 * the type; below 12 only the size grows (what is left is 4:2:0's halved colour, which no CRF brings back).
 */
const CRF = 12;
/** SwiftShader is slow, and the screen's frames load first: be patient before calling it stuck. */
const READY_TIMEOUT_MS = 60_000;
const SHOT_TIMEOUT_MS = 120_000;

const url = new URL(process.argv[2] ?? 'http://localhost:5173/og/');
url.searchParams.set('video', '');
const out = process.argv[3] ?? fileURLToPath(new URL('../static/og.mp4', import.meta.url));
const keep = process.argv[4];
const ffmpeg =
	process.env.FFMPEG ?? (existsSync('/opt/homebrew/bin/ffmpeg') ? '/opt/homebrew/bin/ffmpeg' : 'ffmpeg');

const frames = keep ?? mkdtempSync(join(tmpdir(), 'og-video-'));
mkdirSync(frames, { recursive: true });

try {
	const count = await capture();
	encode();
	console.log(`${out} (${W} × ${H}, ${count} frames at ${FPS} fps, ${(statSync(out).size / 1e6).toFixed(2)} MB)`);
} finally {
	if (!keep) rmSync(frames, { recursive: true, force: true });
}

/** Photographs every frame of the loop into `frames`; returns how many. */
async function capture() {
	const browser = await chromium.launch({
		args: ['--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist']
	});
	try {
		return await captureWith(browser);
	} finally {
		await browser.close();
	}
}

async function captureWith(browser) {
	const page = await browser.newPage({
		viewport: { width: W, height: H },
		deviceScaleFactor: 1,
		// As for the still: the device holds its pose and the screen rests on Ready; the hook adds the only motion
		reducedMotion: 'reduce'
	});
	const errors = [];
	page.on('pageerror', (e) => errors.push(e.message));
	page.on('console', (m) => {
		if (m.type() === 'error') errors.push(m.text());
	});

	await page.goto(url.href, { waitUntil: 'networkidle' });
	await page.waitForSelector('[data-og][data-ready]', { timeout: READY_TIMEOUT_MS }).catch((err) => {
		throw new Error(`The device's screen never showed Ready. ${errors.join(' | ')}`, { cause: err });
	});
	if (!(await page.$('[data-og] canvas.stage-canvas'))) {
		throw new Error('No WebGL: the stage fell back to the flat device. ' + errors.join(' | '));
	}
	const loop = await page.evaluate(() => window.__ogVideo?.loop);
	if (!loop) throw new Error(`No capture hook on ${url.href}: is it the /og/ page?`);
	if (errors.length) console.warn('The page reported:\n  ' + errors.join('\n  '));

	const count = Math.round(loop * FPS);
	const artboard = page.locator('[data-og]');
	for (let i = 0; i < count; i++) {
		// Pose and render frame i, then let a frame go by so that it is what the page shows
		await page.evaluate(
			(t) =>
				new Promise((done) => {
					window.__ogVideo.frame(t);
					requestAnimationFrame(() => done());
				}),
			i / FPS
		);
		const file = join(frames, `${String(i).padStart(4, '0')}.png`);
		await artboard.screenshot({ path: file, animations: 'disabled', timeout: SHOT_TIMEOUT_MS });
		if (i % FPS === FPS - 1) console.log(`${i + 1} / ${count} frames`);
	}
	return count;
}

function encode() {
	// H.264 in MP4, the one video every network's crawler and player takes: 4:2:0, BT.709 tagged (the frames are sRGB,
	// so the transfer is tagged sRGB too and players show the paper as the PNG has it), the index first so it starts
	// playing before it has all arrived, and no sound.
	execFileSync(
		ffmpeg,
		[
			'-hide_banner',
			'-loglevel',
			'error',
			'-y',
			'-framerate',
			String(FPS),
			'-i',
			join(frames, '%04d.png'),
			'-vf',
			// Tagged on the frames (setparams): with the -color_* output options instead, ffmpeg 9.1 left the primaries
			// and the transfer untagged
			'scale=out_color_matrix=bt709:out_range=tv,format=yuv420p,' +
				'setparams=range=tv:colorspace=bt709:color_primaries=bt709:color_trc=iec61966-2-1',
			'-c:v',
			'libx264',
			'-preset',
			'veryslow',
			'-crf',
			String(CRF),
			'-profile:v',
			'high',
			// veryslow's many reference frames would make it level 5.0, which older phones' decoders refuse
			'-level:v',
			'4.0',
			'-movflags',
			'+faststart',
			'-an',
			out
		],
		{ stdio: 'inherit' }
	);
}
