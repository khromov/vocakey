// The settings page on the home network: the PIN step first, then an already set-up device's settings.
import { describe, expect, test } from 'bun:test';
import {
  attr,
  catchDownloads,
  chooseFile,
  device,
  downloaded,
  focused,
  LAN,
  open,
  page,
  PIN,
  posted,
  posts,
  prop,
  retype,
  settingsFile,
  setup,
  set,
  stored,
  text,
  unlock,
  until,
  untilText,
  untilVisible,
  value,
  visible,
} from './harness';

const savedPin = () => page.evaluate(() => localStorage.getItem('taptalk.pin'));
const LOCKED = 'Too many wrong PINs. Open Settings, then Wi-Fi, on the device, then enter the PIN again.';

async function wrong(pin: string, message: string) {
  await page.type('#pi', pin);
  await untilText('#gm', message);
}

setup();

describe('home network', () => {
  test('the PIN step', async () => {
    await open(LAN);
    expect(await page.title()).toBe('VocaKey settings');
    expect(await text('h1')).toBe('VocaKey settings');
    expect(await visible('#gate')).toBe(true);
    expect(await visible('#set')).toBe(false);
    expect(await text('#gate .sub')).toBe('Enter the PIN the device shows.');
    expect((await text('#gate .n')).replace(/\s+/g, ' ')).toBe(
      'On the device, tap , then Wi-Fi, to see the PIN. This browser remembers it.',
    );
    expect(await attr('#gate .wb', 'aria-label')).toBe('the Settings button');
    expect(await attr('#pi', 'autocomplete')).toBe('one-time-code');
    expect(await attr('#pi', 'inputmode')).toBe('numeric');
    expect(await focused()).toBe('pi');
    // Only digits, at most six; the box the next one goes into is marked.
    await page.type('#pi', '1a2');
    expect(await value('#pi')).toBe('12');
    expect(await page.$$eval('#bx i', (b) => b.map((x) => x.textContent))).toEqual(['1', '2', '', '', '', '']);
    expect(await page.$$eval('#bx i', (b) => b.map((x) => x.className))).toEqual(['', '', 'on', '', '', '']);
    await page.click('.b');
    await untilText('#gm', 'Enter all six digits.');
    expect(await attr('#pn', 'class')).toBe('pin e');
    expect(posts).toEqual([]);
    await page.type('#pi', '1111');
    await untilText('#gm', 'Wrong PIN. 4 tries left.');
    expect(posts).toEqual([{ path: '/unlock', body: 'pin=121111' }]);
    expect(await value('#pi')).toBe('');
    expect(await focused()).toBe('pi');
    // Typing again clears the message.
    await page.type('#pi', '1');
    expect(await text('#gm')).toBe('');
    expect(await attr('#pn', 'class')).toBe('pin');
  });

  test('the right PIN shows the stored settings, and the browser keeps it', async () => {
    await unlock();
    expect(await visible('#gate')).toBe(false);
    expect(await value('#ssid')).toBe('HomeWiFi-5G');
    expect(await value('#pass')).toBe('correct horse');
    expect(await value('#key')).toBe('sk-mock-0000');
    expect(await text('#kh')).toBe('Clear the field to delete the stored key.');
    expect(await value('#layout')).toBe('se-mac');
    expect(await value('#sendkey')).toBe('1');
    expect(await value('#orient')).toBe('4');
    expect(await value('#ph0')).toBe('On my way!');
    expect(await value('#ph1')).toBe('Quote " and back\\slash');
    expect(await visible('#ph2')).toBe(true);
    expect(await visible('#ph3')).toBe(false);
    expect(await text('#ubt')).toBe('2% of the space for phrases used.');
    expect(await text('#sb')).toBe('Save');
    expect(await visible('#fp')).toBe(true);
    expect(await visible('#nb')).toBe(false);
    expect(await text('#bs')).toBe('Connected.');
    expect(await text('#fw')).toBe('Firmware preview');
    expect(await savedPin()).toBe(PIN);
    // A reload goes straight in.
    posts.length = 0;
    await open(LAN);
    await untilVisible('#sf');
    expect(posts).toEqual([{ path: '/unlock', body: `pin=${PIN}` }]);
  });

  test('an incomplete answer to the right PIN keeps the PIN step', async () => {
    await page.setRequestInterception(true);
    page.on('request', (r) => {
      if (r.isInterceptResolutionHandled()) return;
      if (r.url().endsWith('/unlock')) r.respond({ status: 200, contentType: 'application/json', body: '{"ssid":"Home' });
      else r.continue();
    });
    await open(LAN);
    await page.type('#pi', PIN);
    await untilText('#gm', 'The device’s answer was incomplete. Try again.');
    expect(await visible('#gate')).toBe(true);
    expect(await visible('#sf')).toBe(false);
  });

  test('a remembered PIN says it is being checked', async () => {
    await unlock();
    await page.setRequestInterception(true);
    page.on('request', (r) => {
      if (r.isInterceptResolutionHandled()) return;
      if (r.url().endsWith('/unlock')) setTimeout(() => r.continue(), 700);
      else r.continue();
    });
    await page.reload({ waitUntil: 'load' });
    expect(await text('#gate .sub')).toBe('Checking the saved PIN…');
    expect(await visible('#gf')).toBe(false);
    expect(await visible('#gate .n')).toBe(false);
    await untilVisible('#sf');
  });

  test('a remembered PIN that no longer works is forgotten', async () => {
    await unlock();
    await device(LAN, '/__device/new-pin?pin=654321');
    await open(LAN);
    await untilText('#gm', 'The saved PIN no longer works. Enter the one the device shows.');
    expect(await savedPin()).toBeNull();
    expect(await text('#gate .sub')).toBe('Enter the PIN the device shows.');
    await page.type('#pi', '654321');
    await untilVisible('#sf');
  });

  test('five wrong PINs lock the page until the device is opened', async () => {
    await open(LAN);
    await wrong('000001', 'Wrong PIN. 4 tries left.');
    await wrong('000002', 'Wrong PIN. 3 tries left.');
    await wrong('000003', 'Wrong PIN. 2 tries left.');
    await wrong('000004', 'Wrong PIN. 1 try left.');
    await wrong('000005', LOCKED);
    await page.type('#pi', PIN);
    await Bun.sleep(300);
    await untilText('#gm', LOCKED);
    expect(await visible('#sf')).toBe(false);
    await device(LAN, '/__device/wifi');
    await page.type('#pi', PIN);
    await untilVisible('#sf');
  });

  test('a PIN replaced on the device sends Save back to the PIN step, the form kept', async () => {
    await unlock();
    await retype('#lang', 'sv');
    await device(LAN, '/__device/new-pin?pin=654321');
    await page.click('#sb');
    await untilVisible('#gate');
    await untilText('#gm', 'Wrong PIN. Open Settings, then Wi-Fi, on the device to see it.');
    expect(await savedPin()).toBeNull();
    expect(await focused()).toBe('pi');
    expect(await text('#sb')).toBe('Save');
    await page.type('#pi', '654321');
    await untilVisible('#sf');
    expect(await value('#lang')).toBe('sv');
    posts.length = 0;
    await page.click('#sb');
    const body = await posted('/save');
    expect(body).toBe(
      'ssid=HomeWiFi-5G&pass=correct%20horse&pname=&url=https%3A%2F%2Fapi.openai.com%2Fv1%2Faudio%2Ftranscriptions' +
        '&model=gpt-transcribe&lang=sv&key=sk-mock-0000&url1=&url2=&url3=&layout=se-mac&sendkey=1' +
        '&ph0=On%20my%20way!&ph1=Quote%20%22%20and%20back%5Cslash&ph2=Sounds%20good%2C%20thanks!' +
        '&ph3=&ph4=&ph5=&ph6=&ph7=&ph8=&ph9=&orient=4&pin=654321',
    );
    await untilText('h1', 'Saved');
    expect(await text('main')).toContain('The device is using the new settings now.');
  });

  test('the stored password belongs to the stored network', async () => {
    await unlock();
    await retype('#ssid', 'Other');
    expect(await value('#pass')).toBe('');
    await retype('#ssid', 'HomeWiFi-5G');
    expect(await value('#pass')).toBe('correct horse');
    // A password typed for another network stays.
    await retype('#ssid', 'Other');
    await page.type('#pass', 'new one');
    await retype('#ssid', 'HomeWiFi-5G');
    expect(await value('#pass')).toBe('new one');
  });

  test('emptied, the key and the password are deleted', async () => {
    await unlock();
    await set('#key', '   ');
    await set('#pass', '');
    await page.click('#sb');
    const body = await posted('/save');
    expect(body).toContain('ssid=HomeWiFi-5G&clearpass=1&pass=&pname=&url=');
    expect(body).toContain('&clearkey=1&key=&url1=');
    await untilText('h1', 'Saved');
    const c = await stored(LAN);
    expect(c.profiles[0].has_key).toBe(0);
    expect(c.has_pass).toBe(0);
  });

  test('a new network says the page will stop answering', async () => {
    await unlock();
    await retype('#ssid', 'Elsewhere');
    await page.type('#pass', 'pw');
    await page.click('#sb');
    await untilText('h1', 'Saved');
    expect(await text('main')).toContain('The device is joining the new Wi-Fi network');
  });

  test('phrases removed on the page are removed on the device', async () => {
    await unlock();
    await page.click('#ph0 ~ .rx');
    await page.click('#sb');
    expect(await posted('/save')).toContain(
      '&ph0=Quote%20%22%20and%20back%5Cslash&ph1=Sounds%20good%2C%20thanks!&ph2=&ph3=',
    );
    await untilText('h1', 'Saved');
    expect((await stored(LAN)).phrases).toEqual(['Quote " and back\\slash', 'Sounds good, thanks!']);
  });

  test('Bluetooth sends the PIN, and a refused one goes back to the PIN step', async () => {
    await unlock();
    await page.click('#bo');
    await untilText('#bs', 'Off. Typing goes over USB.');
    expect(posts[posts.length - 1]).toEqual({ path: '/bt', body: `do=off&pin=${PIN}` });
    await page.click('#bo');
    await untilText('#bs', 'Connected.');
    expect(await prop<boolean>('#bp', 'disabled')).toBe(true);
    // The computer goes away; connected, the page had stopped asking, so it shows at the next load.
    await device(LAN, '/__device/bt-away');
    await open(LAN);
    await untilText('#bs', 'The paired computer is away, or has Bluetooth off.');
    await page.click('#bp');
    await untilText('#bs', 'Pairing is open: another computer can pair now. Find VocaKey-3C4D in its Bluetooth settings.');
    expect(await text('#bp')).toBe('Pairing is open');
    expect(await prop<boolean>('#bp', 'disabled')).toBe(true);
    // Not connected, the page asks every three seconds, with the PIN; replaced on the device, the PIN is refused.
    await device(LAN, '/__device/new-pin?pin=654321');
    await untilVisible('#gate', 5000);
    await untilText('#gm', 'Wrong PIN. Open Settings, then Wi-Fi, on the device to see it.');
    expect(posts[posts.length - 1]).toEqual({ path: '/bt', body: `do=status&pin=${PIN}` });
    // No more polling once refused: every refusal counts toward the lock.
    const n = posts.length;
    await Bun.sleep(3500);
    expect(posts.length).toBe(n);
    await page.type('#pi', '654321');
    await untilVisible('#sf');
  });

  test('Bluetooth that did not start says so, offers no pairing, and is asked again', async () => {
    await unlock();
    await device(LAN, '/__device/bt-failed');
    await open(LAN);
    await untilText('#bs', 'Bluetooth didn’t start. If it stays like this, switch the device off and on.');
    expect(await prop<boolean>('#bo', 'checked')).toBe(true);
    expect(await prop<boolean>('#bp', 'disabled')).toBe(true);
    // The pairing is still the device's: forgetting it works with the radio down
    expect(await prop<boolean>('#bf', 'disabled')).toBe(false);
    // Not connected, so the page keeps asking, and shows the link when the device has it after all
    const n = posts.length;
    await Bun.sleep(3500);
    expect(posts.length).toBeGreaterThan(n);
    expect(posts[posts.length - 1]).toEqual({ path: '/bt', body: `do=status&pin=${PIN}` });
    // Off and on again: a new start, which works
    await page.click('#bo');
    await untilText('#bs', 'Off. Typing goes over USB.');
    await page.click('#bo');
    await untilText('#bs', 'Connected.');
  });

  // Three answers the page must not act on, fixed in this rewrite (the old page acted on them): not with E2E_ROOT.
  const fixed = test.skipIf(!!process.env.E2E_ROOT);

  /** The home network page, its Bluetooth poll running (the paired computer away), every /bt held for `ms`. */
  async function pollingWithHeldAnswers(ms: number) {
    await unlock();
    await device(LAN, '/__device/bt-away');
    await open(LAN);
    await untilText('#bs', 'The paired computer is away, or has Bluetooth off.');
    await page.setRequestInterception(true);
    page.on('request', (r) => {
      if (r.isInterceptResolutionHandled()) return;
      if (r.url().endsWith('/bt')) setTimeout(() => r.continue(), ms);
      else r.continue();
    });
    const asked = posts.length;
    for (let i = 0; posts.length == asked; i++) {
      if (i > 100) throw new Error('no poll');
      await Bun.sleep(50);
    }
  }

  fixed('a poll answered after the PIN step came back is dropped: no second refusal, no new poll', async () => {
    await pollingWithHeldAnswers(1500);
    await device(LAN, '/__device/new-pin?pin=654321');
    await page.click('#sb');
    await untilVisible('#gate');
    await page.type('#pi', '65');
    // The held poll is refused now (the PIN changed); three seconds more for any poll it would have started.
    await Bun.sleep(5000);
    expect(await value('#pi')).toBe('65');
    expect(posts.filter((p) => p.path == '/bt').length).toBe(1);
  });

  fixed('a poll refused after a save went through leaves the remembered PIN', async () => {
    await pollingWithHeldAnswers(1500);
    await page.click('#sb');
    await untilText('h1', 'Saved');
    await device(LAN, '/__device/new-pin?pin=654321');
    await Bun.sleep(2500);
    expect(await savedPin()).toBe(PIN);
  });

  fixed('a garbled answer puts the switch back and says so', async () => {
    await unlock();
    await page.setRequestInterception(true);
    page.on('request', (r) => {
      if (r.isInterceptResolutionHandled()) return;
      if (r.url().endsWith('/bt')) r.respond({ status: 200, contentType: 'application/json', body: '{' });
      else r.continue();
    });
    await page.click('#bo');
    await untilText('#be', 'Could not reach the device. Try again.');
    expect(await prop<boolean>('#bo', 'checked')).toBe(true);
    expect(await text('#bs')).toBe('Connected.');
  });

  test('Erase sends the PIN', async () => {
    await unlock();
    await page.click('#eb');
    await page.click('#eb');
    expect(await posted('/erase')).toBe(`pin=${PIN}`);
    await untilText('h1', 'Erased');
  });

  test('Forget the PIN on this browser', async () => {
    await unlock();
    await Promise.all([page.waitForNavigation({ waitUntil: 'load' }), page.click('#fp')]);
    await untilVisible('#gate');
    expect(await savedPin()).toBeNull();
    expect(await prop<boolean>('#gf', 'hidden')).toBe(false);
  });
});

const SAVED_FILE = 'Saved as vocakey-3C4D-settings.json. Keep it private: it holds your Wi-Fi password and API key.';

// Not on the old page (E2E_ROOT), which had no settings file.
describe.skipIf(!!process.env.E2E_ROOT)('home network: the settings file', () => {
  test('only behind the PIN', async () => {
    await open(LAN);
    expect(await visible('#xs')).toBe(false);
    await page.type('#pi', PIN);
    await untilVisible('#xs');
    expect(await text('#xn')).toBe(''); // the sign-in sheet's note is the hotspot's
  });

  test('Export asks the device again, with the PIN, and saves everything it has', async () => {
    await unlock();
    posts.length = 0;
    await catchDownloads();
    await page.click('#xe');
    await page.click('#xo');
    await untilText('#xd', SAVED_FILE);
    expect(posts).toEqual([{ path: '/unlock', body: `pin=${PIN}` }]);
    const [file] = await downloaded();
    expect(file.name).toBe('vocakey-3C4D-settings.json');
    expect(JSON.parse(file.text)).toMatchObject({
      device: 'VocaKey-3C4D',
      wifi: { network: 'HomeWiFi-5G', password: 'correct horse' },
      transcription: {
        inUse: 1,
        profiles: [
          {
            name: '',
            endpoint: 'https://api.openai.com/v1/audio/transcriptions',
            model: 'gpt-transcribe',
            language: '',
            apiKey: 'sk-mock-0000',
            acceptAnyCertificate: false,
          },
          null,
          null,
          null,
        ],
      },
      keyboard: { layout: 'se-mac', sendKey: 'cmd-enter' },
      phrases: ['On my way!', 'Quote " and back\\slash', 'Sounds good, thanks!'],
      display: { rotation: 'auto', brightness: 4, alwaysOn: false, dimAfterSeconds: 60, batterySaver: false },
      sound: { volume: 40 },
      bluetooth: { on: true },
      updates: { withoutAsking: false },
    });
  });

  test('Export with a PIN replaced on the device goes back to the PIN step', async () => {
    await unlock();
    await catchDownloads();
    await device(LAN, '/__device/new-pin?pin=654321');
    await page.click('#xe');
    await page.click('#xo');
    await untilVisible('#gate');
    await untilText('#gm', 'Wrong PIN. Open Settings, then Wi-Fi, on the device to see it.');
    expect(await savedPin()).toBeNull();
    expect(await downloaded()).toEqual([]);
    await page.type('#pi', '654321');
    await untilVisible('#sf');
    expect(await text('#xe')).toBe('Export settings');
  });

  test('Import, then Save: the body holds the file, and the PIN last', async () => {
    await unlock();
    await chooseFile(settingsFile());
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    expect(await page.$$eval('#xm p', (p) => p.map((x) => x.textContent))).toEqual([
      'Filled in from VocaKey-9F00. Check the settings, then tap Save.',
      'The file is from VocaKey-9F00; this device is VocaKey-3C4D.',
      'Recordings, and the API key, will go to stt.example.com.',
      'It switches on Accept any certificate (Advanced options).',
      'It switches Bluetooth off: typing will go over USB.',
      'It changes the device’s brightness, dimming or tones.',
    ]);
    await page.click('#sb');
    expect(await posted('/save')).toBe(
      'ssid=Cabin&pass=pine%20cones&pname=&url=https%3A%2F%2Fstt.example.com%2Fv1%2Faudio%2Ftranscriptions' +
        '&model=whisper-1&lang=de&key=sk-file-1&url1=&url2=&url3=&prof=0&insecure=1&unasked=0&layout=de&sendkey=2' +
        '&ph0=Bis%20gleich!&ph1=Danke%20%26%20tsch%C3%BCss&ph2=&ph3=&ph4=&ph5=&ph6=&ph7=&ph8=&ph9=' +
        `&orient=1&bright=2&aon=0&dim=0&beep=0&ble=0&pin=${PIN}`,
    );
    await untilText('h1', 'Saved');
    expect(await text('main')).toContain('The device is joining the new Wi-Fi network');
  });

  test('a file’s empty secrets delete the stored ones, and a switch that lets a computer flash it is pointed out', async () => {
    await unlock();
    await chooseFile(
      settingsFile((f) => {
        f.wifi.network = 'HomeWiFi-5G';
        f.wifi.password = '';
        f.transcription.endpoint = 'https://api.openai.com/v1/audio/transcriptions';
        f.transcription.apiKey = '';
        f.updates.withoutAsking = true;
      }),
    );
    await until('the notes', `document.querySelectorAll('#xm p').length > 0`);
    expect(await page.$$eval('#xm p', (p) => p.map((x) => x.textContent))).toEqual([
      'Filled in from VocaKey-9F00. Check the settings, then tap Save.',
      'The file is from VocaKey-9F00; this device is VocaKey-3C4D.',
      'It switches on Accept any certificate (Advanced options).',
      'It switches on Update firmware without asking (Advanced options).',
      'It switches Bluetooth off: typing will go over USB.',
      'It changes the device’s brightness, dimming or tones.',
    ]);
    expect(await prop<boolean>('#una', 'checked')).toBe(true);
    expect(await attr('#uah', 'class')).toBe('h warn');
    await page.click('#sb');
    const body = await posted('/save');
    expect(body).toContain('ssid=HomeWiFi-5G&clearpass=1&pass=&pname=&url=');
    expect(body).toContain('&clearkey=1&key=&url1=&url2=&url3=&prof=0&insecure=1&unasked=1&layout=de&');
    await untilText('h1', 'Saved');
    const c = await stored(LAN);
    expect(c).toMatchObject({ has_pass: 0, unasked: 1, prefs: { bright: 2, aon: 0, dim: 0, beep: 0, ble: 0 } });
    expect(c.profiles[0].has_key).toBe(0);
  });
});

// Not on the old page (E2E_ROOT), which had no such switch.
describe.skipIf(!!process.env.E2E_ROOT)('home network: Battery saver', () => {
  test('switched on here, it is saved with the PIN, in place; left alone, it is not sent', async () => {
    await unlock();
    expect(await prop<boolean>('#bsv', 'checked')).toBe(false);
    await page.click('#bsv');
    await page.click('#sb');
    expect(await posted('/save')).toEndWith(`&orient=4&saver=1&pin=${PIN}`);
    await untilText('h1', 'Saved');
    expect(await text('main')).not.toContain('The device is joining the new Wi-Fi network');
    expect((await stored(LAN)).saver).toBe(1);
    // The page again: on, and a save about something else says nothing of it
    await open(LAN);
    await untilVisible('#ubt');
    expect(await prop<boolean>('#bsv', 'checked')).toBe(true);
    posts.length = 0;
    await retype('#lang', 'sv');
    await page.click('#sb');
    const body = await posted('/save');
    expect(body).toEndWith(`&orient=4&pin=${PIN}`);
    expect(body).not.toContain('saver');
    await untilText('h1', 'Saved');
    expect((await stored(LAN)).saver).toBe(1);
  });
});
