// See https://svelte.dev/docs/kit/types#app.d.ts
// for information about these interfaces
declare global {
	namespace App {
		// interface Error {}
		// interface Locals {}
		interface PageData {
			/** A page's own title and description, and its path from the site's root ('docs/hardware/'). Without it a
			 *  page has the home page's (+layout.svelte). */
			meta?: { title: string; description: string; path: string };
		}
		// interface PageState {}
		// interface Platform {}
	}
}

export {};
