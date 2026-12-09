// The device placeholder's photo booth, which scripts/placeholder.mjs photographs into src/lib/stage/placeholder/.
// Nothing links to it and its robots meta keeps it out of search, but it is prerendered with the rest, so a preview
// server can serve it as well as the dev server.
export const prerender = true;
