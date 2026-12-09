import { fileURLToPath } from 'node:url';
import adapter from '@sveltejs/adapter-static';
import { sveltekit } from '@sveltejs/kit/vite';
import { defineConfig, type Plugin } from 'vite';

// The site is served from the root of its domain (https://vocakey.dev/), as are local dev and `vite preview`.
// BASE_PATH (/prefix) builds it for a host that serves it under a path instead.
const base = (process.env.BASE_PATH ?? '') as '' | `/${string}`;

// ESP Web Tools' last step, the reset that should start the new firmware, leaves this board in its ROM bootloader with
// the screen dark. src/lib/install-reset.ts takes its place: this puts it into esp-web-tools/dist/flash.js, in the
// build and in the dev server's prebundled copy alike. If ESP Web Tools' function is not exactly the one replaced (a
// new version), the build stops, so the replacement is checked against the new code before it ships.
const FLASH_JS = /[\\/]esp-web-tools[\\/]dist[\\/]flash\.js$/;
const INSTALL_RESET = fileURLToPath(new URL('./src/lib/install-reset.ts', import.meta.url));
const HARD_RESET_DEVICE = `const hardResetDevice = async (transport, esploader) => {
    await transport.setRTS(true);
    await sleep(100);
    await esploader.after();
};`;

function espWebToolsReset(): Plugin {
	return {
		name: 'vocakey-esp-web-tools-reset',
		transform(code, id) {
			if (!FLASH_JS.test(id.split('?')[0])) return null;
			if (code.split(HARD_RESET_DEVICE).length !== 2) {
				throw new Error(`${id}: hardResetDevice is not the one src/lib/install-reset.ts replaces`);
			}
			return code.replace(HARD_RESET_DEVICE, `import { hardResetDevice } from ${JSON.stringify(INSTALL_RESET)};`);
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
		chunkSizeWarningLimit: 800
	}
});
