// `bun run build`: main/settings_page.html, from frontend/ (scripts/page.ts says how). The file is not in git:
// tools/idf.sh runs this before every firmware build, and CI in a job of its own, whose page both firmware builds
// take.
import { buildPage, PageError, writePage } from './page.ts';

try {
  const { page, report } = await buildPage();
  console.log(`main/settings_page.html${writePage(page) ? '' : ' (unchanged)'}: ${report}`);
} catch (e) {
  if (!(e instanceof PageError)) throw e;
  console.error(`error: ${e.message}`);
  process.exit(1);
}
