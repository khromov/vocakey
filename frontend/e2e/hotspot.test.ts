// The settings page on the setup hotspot: no PIN, a fresh device, the networks the device found.
import { describe, expect, test } from 'bun:test';
import {
  AP,
  attr,
  choose,
  device,
  focused,
  open,
  page,
  posted,
  posts,
  prop,
  retype,
  setup,
  set,
  stored,
  text,
  untilText,
  untilVisible,
  value,
  visible,
} from './harness';

const URL0 = 'https://api.openai.com/v1/audio/transcriptions';
const EMPTY_PHRASES = Array.from({ length: 10 }, (_, i) => `ph${i}=`).join('&');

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
    expect(await text('#bs')).toBe('Ready to pair. Find VocaKey Keyboard in your computer’s Bluetooth settings.');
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
    await untilText('#bs', 'Ready to pair. Find VocaKey Keyboard in your computer’s Bluetooth settings.');
    expect(await text('#bf')).toBe('Forget computer');
    expect(posts.some((p) => p.path == '/bt' && p.body == 'do=forget')).toBe(true);
    await page.click('#bo');
    await untilText('#bs', 'Off. Typing goes over USB.');
    expect(await prop<boolean>('#bo', 'checked')).toBe(false);
    expect(await prop<boolean>('#bp', 'disabled')).toBe(true);
    await page.click('#bo');
    await untilText('#bs', 'Ready to pair. Find VocaKey Keyboard in your computer’s Bluetooth settings.');
  });
});
