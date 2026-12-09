import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import adapter from '@sveltejs/adapter-static';
import { sveltekit } from '@sveltejs/kit/vite';
import { defineConfig, type Plugin } from 'vite';

// The site is served from the root of its domain (https://vocakey.dev/), as are local dev and `vite preview`.
// BASE_PATH (/prefix) builds it for a host that serves it under a path instead.
const base = (process.env.BASE_PATH ?? '') as '' | `/${string}`;

// ESP Web Tools' last step after a successful install, the reset that should start the new firmware, leaves this board
// in its ROM bootloader with the screen dark. src/lib/install-reset.ts takes its place: this swaps it into
// esp-web-tools/dist/flash.js for that one call (the error paths keep ESP Web Tools' reset), in the build and in the
// dev server's prebundled copy alike. If ESP Web Tools' code there is not exactly the code replaced, the build stops;
// so does a build that takes in ESP Web Tools without the swap (a new version that moved flash.js), so that the
// replacement is checked against the new code before it ships.
const FLASH_JS = /[\\/]esp-web-tools[\\/]dist[\\/]flash\.js$/;
const INSTALL_RESET = fileURLToPath(new URL('./src/lib/install-reset.ts', import.meta.url));
const SUCCESS_RESET = `    await hardResetDevice(transport, esploader);
    console.log("DISCONNECT");`;

function espWebToolsReset(): Plugin {
	let espWebTools = false;
	let swapped = false;
	return {
		// The dev server's prebundle is kept until its config changes, plugin names included: so the name carries
		// install-reset.ts's own hash, and an edit to it makes a new prebundle
		name: `vocakey-esp-web-tools-reset-${createHash('sha256').update(readFileSync(INSTALL_RESET)).digest('hex').slice(0, 8)}`,
		buildStart() {
			espWebTools = swapped = false;
		},
		transform(code, id) {
			const file = id.split('?')[0];
			if (/[\\/]esp-web-tools[\\/]/.test(file)) espWebTools = true;
			if (!FLASH_JS.test(file)) return null;
			if (code.split(SUCCESS_RESET).length !== 2) {
				throw new Error(`${id}: the successful install's reset is not the one src/lib/install-reset.ts replaces`);
			}
			swapped = true;
			return [
				`import { startNewFirmware } from ${JSON.stringify(INSTALL_RESET)};`,
				code.replace(SUCCESS_RESET, SUCCESS_RESET.replace('hardResetDevice', 'startNewFirmware'))
			].join('\n');
		},
		buildEnd(err) {
			if (!err && espWebTools && !swapped) {
				throw new Error('esp-web-tools was bundled without src/lib/install-reset.ts: dist/flash.js was not found');
			}
		}
	};
}

export default defineConfig({
	plugins: [
		espWebToolsReset(),
		sveltekit({
			compilerOptions: {
				runes: ({ filename }) =>
					filename.split(/[/\\]/).includes('node_modules') ? undefined : true
			},
			// One prerendered page. The firmware parts that static/manifest.json points at are added by CI
			// (and tools/release.sh) after the build, so the prerenderer must not try to follow them.
			adapter: adapter({ strict: true }),
			paths: { base, relative: true },
			prerender: {
				handleHttpError: ({ path, message }) => {
					if (path.includes('/firmware/')) return;
					throw new Error(message);
				}
			}
		})
	],
	optimizeDeps: {
		rolldownOptions: { plugins: [espWebToolsReset()] }
	},
	build: {
		// three.js is one chunk of ~150 kB gzipped by itself; that is expected, not a warning.
		chunkSizeWarningLimit: 800,
		// The device placeholder's intro picture goes inline into the home page's stylesheet, so that it shows with the
		// first paint (DevicePlaceholder.svelte); every other asset over 4 kB stays a file.
		assetsInlineLimit: (file) => (file.endsWith('/stage/placeholder/intro.webp') ? true : undefined)
	}
});
