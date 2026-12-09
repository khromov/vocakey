// The settings page on the setup hotspot: no PIN, a fresh device, the networks the device found.
import { describe, expect, test } from 'bun:test';
import {
  AP,
  attr,
  catchDownloads,
  choose,
  chooseFile,
  device,
  downloaded,
  focused,
  open,
  page,
  posted,
  posts,
  prop,
  retype,
  settingsFile,
  setup,
  set,
  stored,
  text,
  until,
  untilText,
  untilVisible,
  value,
  visible,
} from './harness';

const URL0 = 'https://api.openai.com/v1/audio/transcriptions';
const EMPTY_PHRASES = Array.from({ length: 10 }, (_, i) => `ph${i}=`).join('&');

/** What the mock device on the hotspot stores after a save of `body` (straight to it, not through the page). */
async function saveDirect(body: string) {
  const r = await fetch(`${AP}/save`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body,
  });
  if (!r.ok) throw new Error(`save: ${r.status} ${await r.text()}`);
}

/** Loaded, with the stored settings filled in (the phrases' bar shows once they have arrived). */
async function load() {
  await open(AP);
  await untilVisible('#ubt');
}

setup();

describe('hotspot', () => {
  test('a fresh device: titles, the defaults, nothing stored', async () => {
    await load();
    expect(await page.title()).toBe('VocaKey setup');
    expect(await text('h1')).toBe('VocaKey setup');
    expect(await visible('#gate')).toBe(false);
    expect(await visible('#set')).toBe(true);
    expect(await text('#set .sub')).toBe('Connect it to your Wi-Fi and to a transcription service.');
    expect(await text('#sb')).toBe('Save and connect');
    expect(await value('#url')).toBe(URL0);
    expect(await value('#model')).toBe('gpt-transcribe');
    expect(await visible('#ru')).toBe(false);
    expect(await visible('#rm')).toBe(false);
    expect(await value('#ssid')).toBe('');
    expect(await value('#pass')).toBe('');
    expect(await value('#key')).toBe('');
    expect(await text('#kh')).toBe('Not needed by most local servers.');
    expect(await value('#layout')).toBe('us');
    expect(await value('#sendkey')).toBe('0');
    expect(await value('#orient')).toBe('0');
    expect(await text('#fw')).toBe('Firmware preview');
    expect(await visible('#fp')).toBe(false);
    expect(await visible('#ao')).toBe(true);
    expect(await visible('#advs')).toBe(false);
    expect(await text('#ubt')).toBe('0% of the space for phrases used.');
    expect(await visible('#pa')).toBe(true);
    expect(await visible('#ph0')).toBe(false);
    expect(await text('#set > .n')).toBe(
      'The API key and endpoint are stored unencrypted. Anyone with this device and a USB cable can read them. Erase them before you lend it.',
    );
  });

  test('the fields keep the limits the firmware has', async () => {
    await load();
    const max: Record<string, number> = { ssid: 32, pass: 64, url: 255, model: 63, lang: 15, key: 255, ph0: 4000, ph9: 4000 };
    for (const [id, n] of Object.entries(max)) expect(await prop<number>(`#${id}`, 'maxLength')).toBe(n);
    expect(await prop<boolean>('#ssid', 'required')).toBe(true);
    expect(await prop<boolean>('#url', 'required')).toBe(true);
    expect(await prop<boolean>('#model', 'required')).toBe(true);
    expect(await attr('#url', 'pattern')).toBe('https?://[!-?A-~]+');
    expect(await attr('#ssid', 'autocomplete')).toBe('username');
    expect(await attr('#pass', 'autocomplete')).toBe('current-password');
    expect(await attr('#lang', 'placeholder')).toBe('Detected from speech');
    const layouts = await page.$$eval('#layout option', (o) => o.map((x) => (x as HTMLOptionElement).value));
    expect(layouts).toEqual(['us', 'uk', 'us-intl', 'de', 'es', 'es-la', 'fr', 'it', 'abnt2', 'pt', 'se', 'ua', 'se-mac', 'ua-mac']);
    const labels = await page.$$eval('#layout option', (o) => o.map((x) => x.textContent));
    expect(labels[0]).toBe('English (US) — any computer');
    expect(labels).toContain('Español — Latinoamérica');
    expect(labels).toContain('Українська (Ukrainian)');
    const groups = await page.$$eval('#layout optgroup', (o) => o.map((x) => (x as HTMLOptGroupElement).label));
    expect(groups).toEqual(['Windows / Linux', 'macOS']);
  });

  test('nearby networks are text, never markup, and picking one fills the name', async () => {
    await load();
    await untilVisible('#nb');
    const names = await page.$$eval('#netsel option', (o) => o.map((x) => x.textContent));
    expect(names).toEqual([
      'Choose a network',
      '<img src=x onerror="window.__xss=1"> 🔒',
      'quote"net\\path',
      'Café ☕ 🔒',
      'HomeWiFi-5G 🔒',
      'openguest',
    ]);
    expect(await page.evaluate(() => (window as any).__xss)).toBeUndefined();
    await choose('#netsel', 'HomeWiFi-5G');
    expect(await value('#ssid')).toBe('HomeWiFi-5G');
    expect(await focused()).toBe('pass');
  });

  test('the endpoint and model reset buttons, and the certificate switch', async () => {
    await load();
    await page.click('#adv');
    expect(await visible('#advs')).toBe(true);
    expect(await prop<boolean>('#ins', 'disabled')).toBe(false);
    await page.click('#ins');
    expect(await prop<boolean>('#ins', 'checked')).toBe(true);
    // Another host turns the switch off. (Set at once: typed a letter at a time, the host changes with each.)
    await set('#url', 'https://example.com/v1/audio/transcriptions');
    expect(await prop<boolean>('#ins', 'checked')).toBe(false);
    expect(await visible('#ru')).toBe(true);
    expect(await attr('#ru', 'title')).toBe(`Reset to ${URL0}`);
    await page.click('#ins');
    // The same host keeps it.
    await set('#url', 'https://example.com/other');
    expect(await prop<boolean>('#ins', 'checked')).toBe(true);
    // No longer https:// turns it off, and disables it.
    await set('#url', 'http://example.com/v1/audio/transcriptions');
    expect(await prop<boolean>('#ins', 'checked')).toBe(false);
    expect(await prop<boolean>('#ins', 'disabled')).toBe(true);
    expect(await attr('#ib', 'class')).toBe('o off');
    await set('#url', 'https://example.com/v1/audio/transcriptions');
    expect(await prop<boolean>('#ins', 'disabled')).toBe(false);
    expect(await attr('#ib', 'class')).toBe('o');
    await page.click('#ins');
    // The reset puts the default back, and turns the switch off with it.
    await page.click('#ru');
    expect(await value('#url')).toBe(URL0);
    expect(await prop<boolean>('#ins', 'checked')).toBe(false);
    expect(await visible('#ru')).toBe(false);
    expect(await focused()).toBe('url');
    await retype('#model', 'whisper-1');
    expect(await visible('#rm')).toBe(true);
    await page.click('#rm');
    expect(await value('#model')).toBe('gpt-transcribe');
    expect(await visible('#rm')).toBe(false);
    await page.click('#adv');
    expect(await visible('#advs')).toBe(false);
  });

  test('Show and Hide', async () => {
    await load();
    for (const [btn, field, label] of [
      ['#tp', '#pass', 'Show password'],
      ['#tk', '#key', 'Show API key'],
    ]) {
      expect(await attr(field, 'type')).toBe('password');
      expect(await text(btn)).toBe('Show');
      expect(await attr(btn, 'aria-pressed')).toBe('false');
      expect(await attr(btn, 'aria-label')).toBe(label);
      await page.click(btn);
      expect(await attr(field, 'type')).toBe('text');
      expect(await text(btn)).toBe('Hide');
      expect(await attr(btn, 'aria-pressed')).toBe('true');
      await page.click(btn);
      expect(await attr(field, 'type')).toBe('password');
      expect(await text(btn)).toBe('Show');
    }
  });

  test('phrases: add, remove, the shared space', async () => {
    await load();
    await page.click('#pa');
    expect(await visible('#ph0')).toBe(true);
    expect(await focused()).toBe('ph0');
    await page.type('#ph0', 'Hello');
    expect(await text('#ubt')).toBe('1% of the space for phrases used.');
    await page.click('#pa');
    await page.type('#ph1', 'World');
    await page.click('#pa');
    await page.type('#ph2', 'Third');
    // The x moves the ones under it up.
    await page.click('#ph0 ~ .rx');
    expect(await value('#ph0')).toBe('World');
    expect(await value('#ph1')).toBe('Third');
    expect(await visible('#ph2')).toBe(false);
    // A focused x whose field goes hands the focus to Add phrase.
    await page.focus('#ph1 ~ .rx');
    await page.keyboard.press('Enter');
    expect(await visible('#ph1')).toBe(false);
    expect(await focused()).toBe('pa');
    for (let i = 1; i < 10; i++) await page.click('#pa');
    expect(await visible('#ph9')).toBe(true);
    expect(await visible('#pa')).toBe(false);
    // Over the space: the bar turns red and says so, and Save sends nothing.
    await set('#ph0', 'a'.repeat(2500));
    await set('#ph1', 'b'.repeat(2500));
    expect(await text('#ubt')).toBe('126% of the space for phrases: shorten them to save.');
    expect(await attr('#ubt', 'class')).toBe('h warn');
    expect(await attr('#ub', 'class')).toBe('ub over');
    await set('#ssid', 'Net');
    await page.click('#sb');
    await untilText('#se', 'The phrases are too long together. Shorten them to save.');
    expect(posts.filter((p) => p.path == '/save')).toEqual([]);
    // Counted as the device counts: tidied, in bytes of UTF-8, one between each two.
    await set('#ph1', '');
    await set('#ph0', '  ä  \n b ');
    expect(await text('#ubt')).toBe('1% of the space for phrases used.');
  });

  test('Save sends the form as the device reads it, and shows its answer', async () => {
    await load();
    await page.type('#ssid', 'MyNet');
    await page.type('#pass', ' secret pw ');
    await page.type('#key', '  sk-abc  ');
    await page.type('#lang', 'sv');
    await choose('#layout', 'de');
    await choose('#sendkey', '2');
    await choose('#orient', '4');
    await page.click('#pa');
    await page.type('#ph0', 'Hi & bye');
    await page.click('#adv');
    await page.click('#ins');
    await page.click('#sb');
    const body = await posted('/save');
    expect(body).toBe(
      'ssid=MyNet&pass=%20secret%20pw%20&url=https%3A%2F%2Fapi.openai.com%2Fv1%2Faudio%2Ftranscriptions' +
        '&model=gpt-transcribe&lang=sv&key=sk-abc&insecure=1&layout=de&sendkey=2' +
        '&ph0=Hi%20%26%20bye&' +
        EMPTY_PHRASES.replace('ph0=&', '') +
        '&orient=4',
    );
    await untilText('h1', 'Saved');
    const c = await stored(AP);
    expect(c).toMatchObject({ ssid: 'MyNet', pass: ' secret pw ', key: 'sk-abc', lang: 'sv', layout: 'de', sendkey: 2, orient: 4, insecure: 1, phrases: ['Hi & bye'] });
  });

  test('a stored configuration fills the form, and the certificate switch opens Advanced', async () => {
    await load();
    await page.type('#ssid', 'MyNet');
    await page.type('#key', 'sk-1');
    await page.click('#adv');
    await page.click('#ins');
    await page.click('#pa');
    await page.type('#ph0', 'One');
    await page.click('#pa');
    await page.type('#ph1', 'Two');
    await page.click('#sb');
    await untilText('h1', 'Saved');
    await load();
    expect(await value('#ssid')).toBe('MyNet');
    expect(await value('#key')).toBe('sk-1');
    expect(await text('#kh')).toBe('Clear the field to delete the stored key.');
    expect(await prop<boolean>('#adv', 'checked')).toBe(true);
    expect(await visible('#advs')).toBe(true);
    expect(await prop<boolean>('#ins', 'checked')).toBe(true);
    expect(await visible('#ph1')).toBe(true);
    expect(await visible('#ph2')).toBe(false);
    expect(await value('#ph1')).toBe('Two');
    // Emptying the key asks the device to delete it.
    await retype('#key', '');
    posts.length = 0;
    await page.click('#sb');
    expect(await posted('/save')).toContain('&clearkey=1&key=&');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).has_key).toBe(0);
  });

  test('Update firmware without asking: off unless switched on, a warning when it is, and Advanced opens for it', async () => {
    await load();
    await page.click('#adv');
    expect(await visible('#ua')).toBe(true);
    expect(await prop<boolean>('#una', 'checked')).toBe(false);
    expect(await text('#uah')).toBe('When a computer installs firmware, the device asks first, and you tap Restart on it.');
    expect(await attr('#uah', 'class')).toBe('h');
    await page.click('#una');
    expect(await text('#uah')).toBe(
      'Any computer this keyboard is plugged into can install firmware on it, with no tap on the device.',
    );
    expect(await attr('#uah', 'class')).toBe('h warn');
    await page.type('#ssid', 'Net');
    await page.click('#sb');
    expect(await posted('/save')).toContain('&key=&unasked=1&layout=us&');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).unasked).toBe(1);
    await load();
    expect(await prop<boolean>('#adv', 'checked')).toBe(true);
    expect(await prop<boolean>('#una', 'checked')).toBe(true);
    // Switched off here, it is sent as off
    await page.click('#una');
    posts.length = 0;
    await page.click('#sb');
    expect(await posted('/save')).toContain('&unasked=0&');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).unasked).toBe(0);
  });

  test('a page opened before the device changed "without asking" does not change it back', async () => {
    await load();
    await page.type('#ssid', 'Net');
    await page.click('#adv');
    await page.click('#una');
    await page.click('#sb');
    await untilText('h1', 'Saved');
    await load(); // on, as this page shows it
    expect(await prop<boolean>('#una', 'checked')).toBe(true);
    // Meanwhile it is switched off elsewhere (the device's own switch; here the mock, as a save would)
    await fetch(`${AP}/save`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
      body: 'ssid=Net&url=https%3A%2F%2Fapi.openai.com%2Fv1%2Faudio%2Ftranscriptions&model=gpt-transcribe&unasked=0',
    });
    expect((await stored(AP)).unasked).toBe(0);
    // A save from the old page, about something else, leaves it off: the field is not sent
    posts.length = 0;
    await retype('#lang', 'sv');
    await page.click('#sb');
    expect(await posted('/save')).not.toContain('unasked');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).unasked).toBe(0);
  });

  test('the browser checks the form before it goes', async () => {
    await load();
    await page.click('#sb');
    await Bun.sleep(300);
    expect(posts.filter((p) => p.path == '/save')).toEqual([]);
    expect(await page.$eval('#ssid', (e) => (e as HTMLInputElement).matches(':invalid'))).toBe(true);
    await page.type('#ssid', 'Net');
    await retype('#url', 'ftp://nope');
    await page.click('#sb');
    await Bun.sleep(300);
    expect(posts.filter((p) => p.path == '/save')).toEqual([]);
  });

  test('a refusal shows by the button, and nothing typed is lost', async () => {
    await load();
    await page.type('#ssid', 'Net');
    await set('#lang', 'has space');
    await page.click('#sb');
    await untilText('#se', 'The language code must have no spaces, as in en or pt.');
    expect(await text('#sb')).toBe('Save and connect');
    expect(await prop<boolean>('#sb', 'disabled')).toBe(false);
    expect(await value('#ssid')).toBe('Net');
  });

  test('Erase takes a second tap', async () => {
    await load();
    expect(await text('#eb')).toBe('Erase stored credentials');
    await page.click('#eb');
    expect(await text('#eb')).toBe('Tap again to erase');
    expect(await attr('#eb', 'class')).toBe('b x warn');
    await untilText('#eb', 'Erase stored credentials', 6000);
    expect(await attr('#eb', 'class')).toBe('b x');
    expect(posts.filter((p) => p.path == '/erase')).toEqual([]);
    await page.click('#eb');
    await page.click('#eb');
    expect(await posted('/erase')).toBe('');
    await untilText('h1', 'Erased');
  });

  // Not on the old page (E2E_ROOT), which worked without its script.
  test.skipIf(!!process.env.E2E_ROOT)('a browser that cannot run the script is told so, not left with a black page', async () => {
    await page.setRequestInterception(true);
    page.on('request', async (r) => {
      if (r.isInterceptResolutionHandled()) return;
      if (r.resourceType() != 'document') return r.continue();
      const html = await (await fetch(r.url())).text();
      // As a browser older than the build's target sees the app's script: a syntax error.
      r.respond({ status: 200, contentType: 'text/html', body: html.replace(/<script>(?!onload)/, '<script> ?.; ') });
    });
    await open(AP);
    expect(await text('body')).toBe('This browser is too old for this page. Open it in a current browser.');
  });

  test('Bluetooth: pairing, the poll, forgetting, the switch', async () => {
    await load();
    await untilVisible('#bt');
    expect(await text('#bs')).toBe('Ready to pair. Find VocaKey-1A2B in your computer’s Bluetooth settings.');
    expect(await prop<boolean>('#bo', 'checked')).toBe(true);
    expect(await prop<boolean>('#bp', 'disabled')).toBe(true);
    expect(await text('#bp')).toBe('Pairing is open');
    expect(await prop<boolean>('#bf', 'disabled')).toBe(true);
    // A computer pairs: the page sees it on its next poll.
    await device(AP, '/__device/bt-paired');
    await untilText('#bs', 'Connected.', 5000);
    expect(posts.some((p) => p.path == '/bt' && p.body == 'do=status')).toBe(true);
    expect(await prop<boolean>('#bf', 'disabled')).toBe(false);
    expect(await text('#bp')).toBe('Pair a computer');
    // Connected, the page stops asking.
    const asked = posts.length;
    await Bun.sleep(3500);
    expect(posts.length).toBe(asked);
    // Forget takes a second tap.
    await page.click('#bf');
    expect(await text('#bf')).toBe('Tap again to forget');
    expect(await attr('#bf', 'class')).toBe('b q warn');
    await page.click('#bf');
    await untilText('#bs', 'Ready to pair. Find VocaKey-1A2B in your computer’s Bluetooth settings.');
    expect(await text('#bf')).toBe('Forget computer');
    expect(posts.some((p) => p.path == '/bt' && p.body == 'do=forget')).toBe(true);
    await page.click('#bo');
    await untilText('#bs', 'Off. Typing goes over USB.');
    expect(await prop<boolean>('#bo', 'checked')).toBe(false);
    expect(await prop<boolean>('#bp', 'disabled')).toBe(true);
    await page.click('#bo');
    await untilText('#bs', 'Ready to pair. Find VocaKey-1A2B in your computer’s Bluetooth settings.');
  });
});

// Not on the old page (E2E_ROOT), which had no settings file.
const withFile = describe.skipIf(!!process.env.E2E_ROOT);

const SAVED_FILE = 'Saved as vocakey-1A2B-settings.json. Keep it private: it holds your Wi-Fi password and API key.';

const SET_UP_BODY =
  'ssid=Net&pass=pw%201&url=https%3A%2F%2Fstt.example.com%2Fv1&model=m-1&lang=sv&key=sk-1&insecure=1&unasked=1' +
  '&layout=de&sendkey=3&ph0=Hi%20there&ph1=Bye&orient=4';

withFile('hotspot: the settings file', () => {
  test('Export asks first, says what the file holds, and Cancel or Escape sends nothing', async () => {
    await saveDirect(SET_UP_BODY);
    await load();
    const asked: string[] = [];
    page.on('request', (r) => asked.push(new URL(r.url()).pathname));
    expect(await text('#xe')).toBe('Export settings');
    expect(await visible('#xx')).toBe(false);
    await page.click('#xe');
    expect(await visible('#xx')).toBe(true);
    expect(await attr('#xx [role=dialog]', 'aria-modal')).toBe('true');
    expect(await text('#xh')).toBe('Export settings?');
    expect((await text('#xb')).replace(/\s+/g, ' ')).toBe(
      'The file holds your Wi-Fi password and your API key, as plain text. Anyone with the file can join your network and use the key. Keep it somewhere private.',
    );
    expect(await focused()).toBe('xo');
    await page.click('#xc');
    expect(await visible('#xx')).toBe(false);
    expect(await focused()).toBe('xe');
    await page.click('#xe');
    await page.keyboard.press('Escape');
    expect(await visible('#xx')).toBe(false);
    await Bun.sleep(200);
    expect(asked.filter((p) => p != '/bt')).toEqual([]); // the Bluetooth section's poll aside
  });

  test('OK saves what the device has stored, as a file named for the device', async () => {
    await saveDirect(SET_UP_BODY);
    await load();
    await set('#lang', 'fr'); // typed here and not saved: not in the file
    await catchDownloads();
    await page.click('#xe');
    await page.click('#xo');
    await untilText('#xd', SAVED_FILE);
    const files = await downloaded();
    expect(files.map((f) => f.name)).toEqual(['vocakey-1A2B-settings.json']);
    const f = JSON.parse(files[0].text);
    expect(Date.parse(f.exported)).toBeGreaterThan(Date.now() - 60000);
    delete f.exported;
    expect(f).toEqual({
      format: 'vocakey-settings',
      version: 1,
      device: 'VocaKey-1A2B',
      firmware: 'preview',
      wifi: { network: 'Net', password: 'pw 1' },
      transcription: {
        endpoint: 'https://stt.example.com/v1',
        model: 'm-1',
        language: 'sv',
        apiKey: 'sk-1',
        acceptAnyCertificate: true,
      },
      keyboard: { layout: 'de', sendKey: 'shift-enter' },
      phrases: ['Hi there', 'Bye'],
      display: { rotation: 'auto', brightness: 6, alwaysOn: true, dimAfterSeconds: 30, batterySaver: false },
      sound: { volume: 65 },
      bluetooth: { on: true },
      updates: { withoutAsking: true },
    });
    // The text, for a browser that would not save the file.
    expect(await visible('#xj')).toBe(false);
    expect(await text('#xw')).toBe('No file? Show the text');
    await page.click('#xw');
    expect(await value('#xj')).toBe(files[0].text);
    await page.click('#xy');
    expect(await text('#xk')).toBe('Copied.');
    expect(await value('#lang')).toBe('fr');
  });

  test('Tab goes between OK and Cancel only: Space never reaches Save or Erase behind the dialog', async () => {
    await saveDirect(SET_UP_BODY);
    await load();
    posts.length = 0;
    await page.click('#xe');
    expect(await focused()).toBe('xo');
    await page.keyboard.press('Tab');
    expect(await focused()).toBe('xc');
    await page.keyboard.press('Tab');
    expect(await focused()).toBe('xo');
    await page.keyboard.down('Shift');
    await page.keyboard.press('Tab');
    await page.keyboard.up('Shift');
    expect(await focused()).toBe('xc');
    await page.keyboard.press('Space'); // Cancel
    expect(await visible('#xx')).toBe(false);
    expect(posts.filter((p) => p.path == '/save' || p.path == '/erase')).toEqual([]);
  });

  test('a device that was never set up has nothing to export', async () => {
    await load();
    await page.click('#xe');
    await page.click('#xo');
    await untilText('#xr', 'Nothing to export yet: save the settings first.');
  });

  test('Import fills the form; Save sends it, with the preferences set on the device', async () => {
    await load();
    expect(await text('#xn')).toBe(
      'In a phone’s sign-in sheet, files may not save or open. Use the text instead, or open http://192.168.4.1 in a browser.',
    );
    await chooseFile(settingsFile());
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    expect(await page.$$eval('#xm p', (p) => p.map((x) => x.textContent))).toEqual([
      'Filled in from VocaKey-9F00. Check the settings, then tap Save.',
      'The file is from VocaKey-9F00; this device is VocaKey-1A2B.',
      'Recordings, and the API key, will go to stt.example.com.',
      'It switches on Accept any certificate (Advanced options).',
      'It switches Bluetooth off: typing will go over USB.',
      'It changes the device’s brightness, dimming or tones.',
    ]);
    expect(await value('#ssid')).toBe('Cabin');
    expect(await value('#pass')).toBe('pine cones');
    expect(await value('#url')).toBe('https://stt.example.com/v1/audio/transcriptions');
    expect(await value('#model')).toBe('whisper-1');
    expect(await value('#lang')).toBe('de');
    expect(await value('#key')).toBe('sk-file-1');
    expect(await value('#layout')).toBe('de');
    expect(await value('#sendkey')).toBe('2');
    expect(await value('#orient')).toBe('1');
    expect(await visible('#advs')).toBe(true);
    expect(await prop<boolean>('#ins', 'checked')).toBe(true);
    expect(await prop<boolean>('#una', 'checked')).toBe(false);
    expect(await value('#ph0')).toBe('Bis gleich!');
    expect(await value('#ph1')).toBe('Danke & tschüss');
    expect(await visible('#ph1')).toBe(true);
    expect(await visible('#ph2')).toBe(false);
    expect(await text('#xr')).toBe('');
    await page.click('#sb');
    expect(await posted('/save')).toBe(
      'ssid=Cabin&pass=pine%20cones&url=https%3A%2F%2Fstt.example.com%2Fv1%2Faudio%2Ftranscriptions' +
        '&model=whisper-1&lang=de&key=sk-file-1&insecure=1&unasked=0&layout=de&sendkey=2' +
        '&ph0=Bis%20gleich!&ph1=Danke%20%26%20tsch%C3%BCss&' +
        EMPTY_PHRASES.replace('ph0=&ph1=&', '') +
        '&orient=1&bright=2&aon=0&dim=0&beep=0&ble=0',
    );
    await untilText('h1', 'Saved');
    const c = await stored(AP);
    expect(c).toMatchObject({
      ssid: 'Cabin',
      pass: 'pine cones',
      key: 'sk-file-1',
      url: 'https://stt.example.com/v1/audio/transcriptions',
      model: 'whisper-1',
      lang: 'de',
      layout: 'de',
      sendkey: 2,
      orient: 1,
      insecure: 1,
      unasked: 0,
      phrases: ['Bis gleich!', 'Danke & tschüss'],
      prefs: { bright: 2, aon: 0, dim: 0, beep: 0, ble: 0 },
      bt: { on: 0 },
    });
  });

  test('a file’s empty key and password delete the stored ones, even ones stored after the page loaded', async () => {
    await load();
    // Behind the page's back: what it heard from /config says nothing is stored
    await saveDirect('ssid=Cabin&pass=old%20pw&url=https%3A%2F%2Fstt.example.com%2Fv1&model=m-1&key=sk-old&layout=de&ph0=&orient=0');
    await chooseFile(
      settingsFile((f) => {
        f.transcription.apiKey = '';
        f.wifi.password = '';
      }),
    );
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    await page.click('#sb');
    const body = await posted('/save');
    expect(body).toContain('clearkey=1');
    expect(body).toContain('clearpass=1');
    await untilText('h1', 'Saved');
    expect(await stored(AP)).toMatchObject({ ssid: 'Cabin', pass: '', key: '', has_pass: 0, has_key: 0 });
  });

  test('a save without a file leaves the preferences set on the device alone', async () => {
    await load();
    await page.type('#ssid', 'Net');
    await page.click('#sb');
    expect(await posted('/save')).not.toContain('bright');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).prefs).toEqual({ bright: 6, aon: 1, dim: 30, beep: 65, ble: 1 });
  });

  test('Import refuses what is not a settings file, and the form stays as it was', async () => {
    await saveDirect(SET_UP_BODY);
    await load();
    for (const [file, message] of [
      ['{"hello": 1}', 'This is not a VocaKey settings file.'],
      ['not json', 'This is not a VocaKey settings file.'],
      [settingsFile((f) => (f.version = 2)), 'This settings file is from newer firmware (format version 2). Update this device, then import it again.'],
      [settingsFile((f) => (f.wifi.password = 'p'.repeat(65))), 'This file cannot be imported: wifi.password is too long.'],
      [settingsFile((f) => (f.display.brightness = 99)), 'This file cannot be imported: display.brightness must be a whole number from 0 to 8.'],
    ]) {
      await chooseFile(file);
      await untilText('#xr', message);
      expect(await value('#ssid')).toBe('Net');
      expect(await page.$$('#xm p')).toEqual([]);
    }
    // A good one afterwards clears the message.
    await chooseFile(settingsFile());
    await untilText('#xr', '');
    expect(await value('#ssid')).toBe('Cabin');
  });

  test('a file from an earlier build, with Bluetooth pairings in it: the rest is imported, and they are never sent', async () => {
    await load();
    await chooseFile(
      settingsFile(
        (f) =>
          (f.bluetooth = {
            on: true,
            identity: 'public 24:0A:C4:00:1A:2B',
            pairings: ['b1.pc4dee2123456.13-10-0000-0000000000000000-101112131415161718191a1b1c1d1e1f'],
          }),
      ),
    );
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    expect(await page.$$eval('#xm p', (p) => p.map((x) => x.textContent))).toEqual([
      'Filled in from VocaKey-9F00. Check the settings, then tap Save.',
      'The file is from VocaKey-9F00; this device is VocaKey-1A2B.',
      'Recordings, and the API key, will go to stt.example.com.',
      'It switches on Accept any certificate (Advanced options).',
      'It changes the device’s brightness, dimming or tones.',
    ]);
    expect(await text('#xr')).toBe('');
    await page.click('#sb');
    expect(await posted('/save')).toEndWith('&orient=1&bright=2&aon=0&dim=0&beep=0&ble=1');
    await untilText('h1', 'Saved');
  });

  test('a choice this firmware lacks keeps the current one, and says so', async () => {
    await saveDirect(SET_UP_BODY);
    await load();
    await chooseFile(settingsFile((f) => (f.keyboard.layout = 'tlh')));
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    expect(await page.$$eval('#xm p', (p) => p.map((x) => x.textContent))).toContain(
      'This firmware has no keyboard layout “tlh”: the one set here stays.',
    );
    expect(await value('#layout')).toBe('de');
  });

  test('Import by pasting the text', async () => {
    await load();
    expect(await visible('#xt')).toBe(false);
    await page.click('#xp');
    expect(await visible('#xt')).toBe(true);
    expect(await focused()).toBe('xt');
    expect(await prop<boolean>('#xg', 'disabled')).toBe(true);
    await set('#xt', settingsFile());
    await page.click('#xg');
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    expect(await value('#ssid')).toBe('Cabin');
    expect(await visible('#xt')).toBe(false);
  });

  test('what a file holds is text, never markup', async () => {
    await load();
    await chooseFile(
      settingsFile((f) => {
        f.device = '<img src=x onerror=__xss=1>';
        f.wifi.network = '<img src=x onerror=__xss=2>';
        f.phrases = ['<img src=x onerror="window.__xss=3">'];
      }),
    );
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    expect(await page.$eval('#xm p', (p) => p.textContent)).toBe(
      'Filled in from <img src=x onerror=__xss=1>. Check the settings, then tap Save.',
    );
    expect(await value('#ssid')).toBe('<img src=x onerror=__xss=2>');
    expect(await value('#ph0')).toBe('<img src=x onerror="window.__xss=3">');
    expect(await page.$$('#xm img')).toEqual([]);
    expect(await page.evaluate(() => (window as any).__xss)).toBeUndefined();
  });

  test('plain http, or any certificate, is pointed out against what the device has stored, every time', async () => {
    await saveDirect('ssid=Net&url=https%3A%2F%2Fstt.example.com%2Fv1&model=m-1&layout=de&ph0=&orient=0');
    await load();
    const notes = () => page.$$eval('#xm p', (p) => p.map((x) => x.textContent));
    const FILLED = 'Filled in from VocaKey-1A2B. Check the settings, then tap Save.';
    // The device's own preferences as they are (the mock's defaults), so that only what this test is about is said
    const same = (f: any) => {
      f.display = { rotation: 'upside-down', brightness: 6, alwaysOn: true, dimAfterSeconds: 30 };
      f.sound = { volume: 65 };
      f.bluetooth = { on: true };
    };
    const plain = settingsFile((f) => {
      same(f);
      f.device = 'VocaKey-1A2B';
      f.transcription.endpoint = 'http://stt.example.com/v1';
      f.transcription.acceptAnyCertificate = false;
    });
    await chooseFile(plain);
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    expect(await notes()).toEqual([FILLED, 'The recordings and the API key will travel unencrypted (http://, not https://).']);
    const anyCert = settingsFile((f) => {
      same(f);
      f.device = 'VocaKey-1A2B';
      f.transcription.endpoint = 'https://stt.example.com/v1';
      f.transcription.acceptAnyCertificate = true;
      f.updates.withoutAsking = true;
    });
    const SWITCHES = [
      'It switches on Accept any certificate (Advanced options).',
      'It switches on Update firmware without asking (Advanced options).',
    ];
    await chooseFile(anyCert);
    await until('the notes', `document.querySelectorAll('#xm p').length == 3`);
    expect(await notes()).toEqual([FILLED, ...SWITCHES]);
    // Again, from another device's file: the form says so already, the device still does not.
    await chooseFile(
      settingsFile((f) => (same(f), (f.transcription.endpoint = 'https://stt.example.com/v1'), (f.updates.withoutAsking = true))),
    );
    await until('the notes', `document.querySelectorAll('#xm p').length == 4`);
    expect(await notes()).toEqual([
      'Filled in from VocaKey-9F00. Check the settings, then tap Save.',
      'The file is from VocaKey-9F00; this device is VocaKey-1A2B.',
      ...SWITCHES,
    ]);
  });

  test('an exported file, imported again, gives the device back what it had', async () => {
    await saveDirect(SET_UP_BODY);
    const before = await stored(AP);
    await load();
    await catchDownloads();
    await page.click('#xe');
    await page.click('#xo');
    await untilText('#xd', SAVED_FILE);
    const [file] = await downloaded();
    // Meanwhile the device changes, and the page is opened again.
    await saveDirect('ssid=Other&url=http%3A%2F%2F10.0.0.2%2Fv1&model=x&layout=us&ph0=&orient=0');
    await load();
    await chooseFile(file.text);
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    await page.click('#sb');
    await untilText('h1', 'Saved');
    expect(await stored(AP)).toEqual(before);
  });

  test('Enter in the dialog exports, as OK does, and never saves the form the dialog sits in', async () => {
    await saveDirect(SET_UP_BODY);
    await load();
    await catchDownloads();
    await page.click('#xe');
    expect(await focused()).toBe('xo');
    await page.keyboard.press('Enter');
    await untilText('#xd', SAVED_FILE);
    expect((await downloaded()).length).toBe(1);
    expect(posts.filter((p) => p.path == '/save')).toEqual([]);
    expect(await visible('#xx')).toBe(false);
  });

  test('an export that fails takes the last one’s text away', async () => {
    await saveDirect(SET_UP_BODY);
    await load();
    await catchDownloads();
    await page.click('#xe');
    await page.click('#xo');
    await untilText('#xd', SAVED_FILE);
    await page.click('#xw');
    await page.click('#xy');
    expect(await text('#xk')).toBe('Copied.');
    // Erased meanwhile (straight to it, not through the page): nothing to export now.
    const r = await fetch(`${AP}/erase`, { method: 'POST' });
    if (!r.ok) throw new Error(`erase: ${r.status}`);
    await page.click('#xe');
    await page.click('#xo');
    await untilText('#xr', 'Nothing to export yet: save the settings first.');
    expect(await text('#xd')).toBe('');
    expect(await page.$('#xw')).toBe(null);
    expect(await visible('#xj')).toBe(false);
  });
});

// Not on the old page (E2E_ROOT), which had no such switch.
describe.skipIf(!!process.env.E2E_ROOT)('hotspot: Battery saver', () => {
  const NOTE =
    'Lets the device sleep while the screen is off (Always On off), so the battery lasts longer; if waking it, touch ' +
    'or USB misbehave, switch it off.';

  test('off unless switched on, with its note; sent only when it was changed here, on or off', async () => {
    await load();
    expect(await visible('#bs')).toBe(true);
    expect(await prop<boolean>('#bsv', 'checked')).toBe(false);
    expect(await text('#bsh')).toBe(NOTE);
    // Left alone, a save says nothing of it: the device keeps what it has (off, on a new one)
    await page.type('#ssid', 'Net');
    await page.click('#sb');
    expect(await posted('/save')).toBe(
      `ssid=Net&pass=&url=${encodeURIComponent(URL0)}&model=gpt-transcribe&lang=&key=&layout=us&sendkey=0&${EMPTY_PHRASES}&orient=0`,
    );
    await untilText('h1', 'Saved');
    expect((await stored(AP)).saver).toBe(0);
    // Switched on: sent, after the rotation, and stored
    await load();
    await page.click('#bsv');
    posts.length = 0;
    await page.click('#sb');
    expect(await posted('/save')).toEndWith('&orient=0&saver=1');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).saver).toBe(1);
    // The page shows it on, with the same note, and switched off here it is sent as off
    await load();
    expect(await prop<boolean>('#bsv', 'checked')).toBe(true);
    expect(await text('#bsh')).toBe(NOTE);
    await page.click('#bsv');
    posts.length = 0;
    await page.click('#sb');
    expect(await posted('/save')).toEndWith('&orient=0&saver=0');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).saver).toBe(0);
  });

  test('a page opened before the device changed it does not change it back', async () => {
    await saveDirect(`ssid=Net&url=${encodeURIComponent(URL0)}&model=gpt-transcribe&saver=1`);
    await load(); // on, as this page shows it
    expect(await prop<boolean>('#bsv', 'checked')).toBe(true);
    // Meanwhile it is switched off elsewhere (the device's own switch; here the mock, as a save would)
    await saveDirect(`ssid=Net&url=${encodeURIComponent(URL0)}&model=gpt-transcribe&saver=0`);
    expect((await stored(AP)).saver).toBe(0);
    // A save from the old page, about something else, leaves it off: the field is not sent
    await retype('#lang', 'sv');
    await page.click('#sb');
    expect(await posted('/save')).not.toContain('saver');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).saver).toBe(0);
  });

  test('the device refuses anything but 0 or 1, and keeps what it has', async () => {
    await saveDirect(`ssid=Net&url=${encodeURIComponent(URL0)}&model=gpt-transcribe&saver=1`);
    for (const bad of ['2', 'on', '']) {
      const r = await fetch(`${AP}/save`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: `ssid=Net&url=${encodeURIComponent(URL0)}&model=gpt-transcribe&saver=${bad}`,
      });
      expect(r.status).toBe(400);
      expect(await r.text()).toBe('The form arrived malformed.');
    }
    expect((await stored(AP)).saver).toBe(1);
  });

  test('the settings file: written as on or off, and set by a file that has it', async () => {
    await saveDirect(SET_UP_BODY + '&saver=1');
    await load();
    await catchDownloads();
    await page.click('#xe');
    await page.click('#xo');
    await untilText('#xd', SAVED_FILE);
    const [file] = await downloaded();
    expect(JSON.parse(file.text).display).toEqual({
      rotation: 'auto',
      brightness: 6,
      alwaysOn: true,
      dimAfterSeconds: 30,
      batterySaver: true,
    });
    // A file that says off, on a device that has it on: the switch follows the file, and the save sends it
    await chooseFile(settingsFile((f) => (f.display.batterySaver = false)));
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    expect(await prop<boolean>('#bsv', 'checked')).toBe(false);
    posts.length = 0;
    await page.click('#sb');
    expect(await posted('/save')).toEndWith('&orient=1&saver=0&bright=2&aon=0&dim=0&beep=0&ble=0');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).saver).toBe(0);
    // ...and one that says on
    await load();
    await chooseFile(settingsFile((f) => (f.display.batterySaver = true)));
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    expect(await prop<boolean>('#bsv', 'checked')).toBe(true);
    posts.length = 0;
    await page.click('#sb');
    expect(await posted('/save')).toEndWith('&orient=1&saver=1&bright=2&aon=0&dim=0&beep=0&ble=0');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).saver).toBe(1);
  });

  test('a file without the setting, imported over one that has it or over an edit, leaves the device its own', async () => {
    await saveDirect(SET_UP_BODY); // the device has it off
    await load();
    const notes = () => until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    // File A switches it on; then file B, from before the setting, replaces A before anything is saved
    await chooseFile(settingsFile((f) => (f.display.batterySaver = true)));
    await notes();
    expect(await prop<boolean>('#bsv', 'checked')).toBe(true);
    await chooseFile(settingsFile());
    await notes();
    expect(await prop<boolean>('#bsv', 'checked')).toBe(false); // as the device has it
    await page.click('#sb');
    expect(await posted('/save')).toBe(
      'ssid=Cabin&pass=pine%20cones&url=https%3A%2F%2Fstt.example.com%2Fv1%2Faudio%2Ftranscriptions' +
        '&model=whisper-1&lang=de&key=sk-file-1&insecure=1&unasked=0&layout=de&sendkey=2' +
        '&ph0=Bis%20gleich!&ph1=Danke%20%26%20tsch%C3%BCss&' +
        EMPTY_PHRASES.replace('ph0=&ph1=&', '') +
        '&orient=1&bright=2&aon=0&dim=0&beep=0&ble=0',
    );
    await untilText('h1', 'Saved');
    expect((await stored(AP)).saver).toBe(0);
    // The same over a switch thrown by hand, on a device that has it on
    await saveDirect(SET_UP_BODY + '&saver=1');
    await load();
    await page.click('#bsv'); // off, here
    expect(await prop<boolean>('#bsv', 'checked')).toBe(false);
    await chooseFile(settingsFile());
    await notes();
    expect(await prop<boolean>('#bsv', 'checked')).toBe(true);
    posts.length = 0;
    await page.click('#sb');
    const body = await posted('/save');
    expect(body).toEndWith('&orient=1&bright=2&aon=0&dim=0&beep=0&ble=0');
    expect(body).not.toContain('saver');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).saver).toBe(1);
  });

  test('a settings file from before the setting imports as ever, and leaves it as it is', async () => {
    await saveDirect(SET_UP_BODY + '&saver=1');
    await load();
    // settingsFile() is such a file: its display has no batterySaver
    expect(JSON.parse(settingsFile()).display.batterySaver).toBeUndefined();
    await chooseFile(settingsFile());
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    expect(await text('#xr')).toBe('');
    expect(await prop<boolean>('#bsv', 'checked')).toBe(true); // as the device has it
    posts.length = 0;
    await page.click('#sb');
    const body = await posted('/save');
    expect(body).toEndWith('&orient=1&bright=2&aon=0&dim=0&beep=0&ble=0');
    expect(body).not.toContain('saver');
    await untilText('h1', 'Saved');
    expect((await stored(AP)).saver).toBe(1);
  });
});
