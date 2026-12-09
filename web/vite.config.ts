import adapter from '@sveltejs/adapter-static';
import { sveltekit } from '@sveltejs/kit/vite';
import { defineConfig } from 'vite';

// The site is served from the root of its domain (https://vocakey.dev/), as are local dev and `vite preview`.
// BASE_PATH (/prefix) builds it for a host that serves it under a path instead.
const base = (process.env.BASE_PATH ?? '') as '' | `/${string}`;

export default defineConfig({
	plugins: [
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
	build: {
		// three.js is one chunk of ~150 kB gzipped by itself; that is expected, not a warning.
		chunkSizeWarningLimit: 800,
		// The device placeholder's intro picture goes inline into the home page's stylesheet, so that it shows with the
		// first paint (DevicePlaceholder.svelte); every other asset over 4 kB stays a file.
		assetsInlineLimit: (file) => (file.endsWith('/stage/placeholder/intro.webp') ? true : undefined)
	}
});
