// The share image's artboard, which scripts/og.mjs photographs into static/og.png. Nothing links to it and its robots
// meta keeps it out of search, but it is prerendered with the rest, so a preview server can serve it as well as the
// dev server.
export const prerender = true;
