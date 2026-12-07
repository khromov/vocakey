// For svelte-check (the build passes the same option to bun-plugin-svelte in scripts/page.ts). Svelte 5 reads the
// components' TypeScript itself: no preprocessing.
export default {
  compilerOptions: { runes: true },
};
