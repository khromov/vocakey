<script lang="ts">
  // The settings page the device serves: on its setup hotspot (`ap`), and on the home network behind a PIN
  // (`lan`). Every value it shows comes from the device (/config on the hotspot, /unlock on the home network); a
  // save posts the form to /save as a plain form body, as the page without a script would, and the device answers
  // with the page to show next.
  import { flushSync, onMount } from 'svelte';
  import Bluetooth from './components/Bluetooth.svelte';
  import Phrases from './components/Phrases.svelte';
  import PinGate from './components/PinGate.svelte';
  import SettingsFile from './components/SettingsFile.svelte';
  import { DEVICE, type Stored } from './lib/device';
  import { host, tlsHost } from './lib/endpoint';
  import { ANY_COMPUTER, LAYOUT_GROUPS, layoutValues } from './lib/layouts';
  import { used } from './lib/phrases';
  import { json, lan, NET, rq } from './lib/net';
  import { keepPin, savedPin } from './lib/pin';
  import { readPairings, type Imported, type Pairings, type Prefs } from './lib/settingsfile';

  const LOCK = 'Too many wrong PINs. Open Settings, then Wi-Fi, on the device, then enter the PIN again.';
  const WRONG = 'Wrong PIN. Open Settings, then Wi-Fi, on the device to see it.';
  // What a settings file is checked against: the firmware's limits and layouts.
  const LIMITS = { ...DEVICE, layouts: layoutValues() };

  // The PIN step (home network only). A remembered PIN is tried at once, and the step says so meanwhile.
  const saved = lan ? savedPin() : '';
  let unlocked = $state(false);
  let checking = $state(/^\d{6}$/.test(saved));
  let busy = false;
  let pin = '';
  // svelte-ignore non_reactive_update
  let gate: PinGate;
  let bt: Bluetooth;

  // What the device has stored, once it has said; null until then.
  let stored: Stored | null = null;

  // The form. The endpoint and model start as the firmware's defaults: a fresh device sends empty strings, and
  // these stand. Each one's reset button puts its default back.
  let ssid = $state('');
  let pass = $state('');
  let url = $state(DEVICE.url);
  let model = $state(DEVICE.model);
  let lang = $state('');
  let key = $state('');
  let layout = $state(ANY_COMPUTER[0]);
  let sendkey = $state('0');
  let orient = $state('0');
  let insecure = $state(false);
  let unasked = $state(false);
  // Changed on this page: only then is it sent ("1" or "0"), and the device keeps what it has otherwise. The device
  // changes it too (Settings, Updates), and a page opened before it was switched off there must not switch it on
  // again with a save about something else
  let unaskedChanged = false;
  let advanced = $state(false);
  let phrases = $state<string[]>(Array(DEVICE.phrasesMax).fill(''));
  let phraseCount = $state(0);
  let phrasesLoaded = $state(false);
  let showPass = $state(false);
  let showKey = $state(false);
  let hasKey = $state(false);
  let firmware = $state('');
  // The device's own preferences from an imported settings file: sent with the next save (hidden fields), which the
  // device then applies as if they had been set on it. None otherwise: a save leaves them as they are.
  let importedPrefs = $state<Prefs | null>(null);
  // And its Bluetooth pairings, when they were made with this device: sent with the save too, the device restores them.
  let importedBonds = $state<Pairings | null>(null);

  // The networks the device found before its hotspot came up (hotspot only).
  let nearby = $state<{ s: string; p?: number }[]>([]);
  let hint = $state('');
  let passField: HTMLInputElement;

  let saving = $state(false);
  let saveError = $state('');
  let erasing = $state(false);
  let eraseArmed = $state(false);
  let eraseError = $state('');
  let disarm: ReturnType<typeof setTimeout> | undefined;

  // The certificate switch is only for https://, the device's own test. It vouches for one server: an endpoint on
  // another host, or no longer https://, turns it off, so that a new service typed in never inherits it.
  let certHost = tlsHost(DEVICE.url);
  const tls = $derived(tlsHost(url) != '');

  function endpointEdited() {
    const h = tlsHost(url);
    if (h != certHost) insecure = false;
    certHost = h;
  }

  // The device sends the stored Wi-Fi password with the other settings, as it does the key, and it is filled in:
  // Show shows it. It belongs to the stored network: another name in the network field takes it out of the
  // password field (if it is still there), so a new password is not typed after it unseen, and the stored name puts
  // it back into an empty one. Emptied for the stored network, a save asks the device to delete it (clearpass: an
  // open network now).
  function networkEdited() {
    if (!stored?.has_pass) return;
    const same = ssid == stored.ssid;
    if (!same && pass == stored.pass) pass = '';
    else if (same && !pass) pass = stored.pass || '';
  }

  // Prefills from the stored configuration, so changing one field does not mean retyping -- or silently resetting
  // -- the others. Both selects too, or saving from a reopened form silently resets them: the layout to US, the
  // send chord to Enter.
  function fill(c: Stored) {
    stored = c;
    if (c.fw) firmware = c.fw;
    if (c.ssid) ssid = c.ssid;
    if (c.url) url = c.url;
    if (c.model) model = c.model;
    if (c.lang) lang = c.lang;
    if (c.layout) layout = c.layout;
    if (c.sendkey) sendkey = String(c.sendkey);
    if (c.orient) orient = String(c.orient);
    if (Array.isArray(c.phrases)) {
      phrases = phrases.map((_, i) => c.phrases![i] || '');
      phraseCount = Math.min(c.phrases.length, phrases.length);
      phrasesLoaded = true;
    }
    if (c.has_key) {
      key = c.key || '';
      hasKey = true;
    }
    if (c.has_pass) pass = c.pass || '';
    certHost = tlsHost(url);
    insecure = !!c.insecure;
    unasked = !!c.unasked;
    networkEdited();
    if (c.insecure || c.unasked) advanced = true;
    bt.show(c.bt);
  }

  // A remembered PIN that fails is forgotten at once, so it costs one of the five tries, not one per visit.
  function unlock(v: string, quiet = false) {
    if (busy) return;
    busy = true;
    rq('POST', '/unlock', 'pin=' + v, (s, r) => {
      const j = json<Stored & { error?: string; left?: number }>(r);
      const n = j.left || 0;
      busy = false;
      checking = false;
      gate.clear();
      if (s == 200) {
        pin = v;
        keepPin(v);
        unlocked = true;
        if (stored) bt.show(j.bt);
        else fill(j);
        return;
      }
      if (j.error == 'pin') keepPin('');
      gate.say(
        s != 403
          ? r || NET
          : j.error == 'locked'
            ? LOCK
            : quiet
              ? 'The saved PIN no longer works. Enter the one the device shows.'
              : 'Wrong PIN.' + (n > 0 ? ' ' + n + (n > 1 ? ' tries' : ' try') + ' left.' : ''),
      );
      gate.focus();
    });
  }

  // A refused PIN (replaced on the device meanwhile, or locked) goes back to the PIN step, the form kept as it was.
  function back(message: string) {
    bt.stop();
    keepPin('');
    unlocked = false;
    gate.say(message);
    gate.clear();
    scrollTo(0, 0);
    gate.focus();
  }

  // The settings as the device has them now, for an export: /config on the hotspot, /unlock again with the PIN on the
  // home network (a refused PIN goes back to the PIN step, as a save's does). The form is left as it is.
  function load(done: (c: Stored | null, message: string) => void) {
    const answer = (s: number, r: string) => {
      const j = json<Stored & { error?: string }>(r);
      if (s == 200 && j.ssid != null) return done(j, '');
      if (s == 403 && lan) {
        back(j.error == 'locked' ? LOCK : WRONG);
        return done(null, '');
      }
      done(null, s && s != 200 ? r : NET);
    };
    if (lan) rq('POST', '/unlock', 'pin=' + pin, answer);
    else rq('GET', '/config', null, answer);
  }

  // The Bluetooth pairings, for an export that includes them (POST /bonds, with the PIN on the home network).
  function loadBonds(done: (b: Pairings | null, message: string) => void) {
    rq('POST', '/bonds', lan ? 'pin=' + pin : null, (s, r) => {
      if (s == 200) {
        const b = readPairings(json(r), LIMITS);
        return done(b, b ? '' : 'The device’s answer was incomplete. Try again.');
      }
      if (s == 403 && lan) {
        back(r);
        return done(null, '');
      }
      done(null, s ? r : NET);
    });
  }

  // A file with pairings is checked against the device as it is now: whether its Bluetooth is running, and its
  // address, which may have come up since the page loaded. Not if the PIN is refused meanwhile: the page is back at
  // the PIN step then, and the form stays as it was (the file can be imported again after). And only the last file
  // chosen fills the form: one whose answer comes after a later choice's is dropped.
  let importing = 0;
  function importFile(f: Imported, done: (notes: string[]) => void) {
    const mine = ++importing;
    if (!f.bonds?.pairings.length) return done(fillFromFile(f, stored));
    load((c, message) => {
      if (mine != importing || (!c && !message)) return;
      done(fillFromFile(f, c));
    });
  }

  // A settings file, read and checked (lib/settingsfile.ts), into the form: everything it holds, as if typed, so that
  // a save makes the device what the file says. Emptied secrets are deleted by the save, as an emptied field's are. A
  // choice this firmware lacks (null) stays as it is. Its pairings go with the save only if they were made with this
  // device (`now`: the device's answer, if it gave one): a computer knows its keyboard by the device's address. Returns
  // what is worth saying about the change: where the recordings and the key would go, a switch that lets a computer
  // flash the device, and what becomes of the pairings.
  function fillFromFile(f: Imported, now: Stored | null): string[] {
    const notes: string[] = [];
    if (stored?.id && f.device && f.device != stored.id)
      notes.push(`The file is from ${f.device}; this device is ${stored.id}.`);
    // Against what the device has stored, not the form: a file imported over another, or over an edit, still says
    // what Save would change on the device.
    const was = now || stored;
    const wasUrl = was?.url || DEVICE.url;
    if (host(f.url) != host(wasUrl)) notes.push(`Recordings, and the API key, will go to ${host(f.url)}.`);
    if (/^http:/i.test(f.url) && !/^http:/i.test(wasUrl))
      notes.push('The recordings and the API key will travel unencrypted (http://, not https://).');
    if (f.insecure && !(was?.insecure && f.url == wasUrl))
      notes.push('It switches on Accept any certificate (Advanced options).');
    if (f.unasked && !was?.unasked) notes.push('It switches on Update firmware without asking (Advanced options).');
    importedBonds = null;
    const n = f.bonds?.pairings.length || 0;
    if (f.bonds && n) {
      const left = 'so the Bluetooth pairings in the file are left out';
      if (!now) notes.push(`The device did not answer, ${left}. Import the file again.`);
      else if (!now.btid)
        notes.push(
          now.bt
            ? `Bluetooth is off on this device, ${left}. Switch it on, then import the file again.`
            : `This firmware has no Bluetooth keyboard, ${left}.`,
        );
      else if (f.bonds.identity != now.btid)
        notes.push(
          `The Bluetooth pairings in the file were made with another device (${f.bonds.identity}; this one is ` +
            `${now.btid}), and a computer would not take them from this one: they are left out.`,
        );
      else {
        importedBonds = f.bonds;
        notes.push(
          n > 1
            ? `Save restores the ${n} Bluetooth pairings in the file, but for a computer this device is paired with already.`
            : 'Save restores the Bluetooth pairing in the file, unless this device is paired with that computer already.',
          // Measured with a Mac: one that tried to reconnect while the device had no pairing gives up until its
          // Bluetooth is switched off and on, and then reconnects on the restored keys (README, Settings file).
          'If the computer then shows the keyboard as paired but does not connect, switch its Bluetooth off and on.',
        );
      }
    }
    ssid = f.ssid;
    pass = f.pass;
    url = f.url;
    certHost = tlsHost(url);
    insecure = f.insecure;
    model = f.model;
    lang = f.lang;
    key = f.key;
    if (f.layout != null) layout = f.layout;
    if (f.sendkey != null) sendkey = f.sendkey;
    if (f.orient != null) orient = f.orient;
    unasked = f.unasked;
    unaskedChanged = true;
    phrases = phrases.map((_, i) => f.phrases[i] || '');
    phraseCount = f.phrases.length;
    phrasesLoaded = true;
    importedPrefs = f.prefs;
    if (insecure || unasked) advanced = true;
    saveError = '';
    return notes;
  }

  // Sends a form in the background, so a refusal shows next to its button with nothing typed lost; a success
  // replaces the page with the device's answer. If anything here throws, the browser posts the form itself.
  //
  // The key and the Wi-Fi password go as described where their fields are: emptied, as clearkey and clearpass. And
  // the key trimmed: one copied with a space or a line break around it is still the key (the device refuses one
  // with either in it). A password is not: a space at either end of one is part of it.
  function send(e: SubmitEvent, busy: (on: boolean) => void, failed: (message: string) => void) {
    const form = e.currentTarget as HTMLFormElement;
    try {
      const body: string[] = [];
      for (const x of Array.from(form.elements) as HTMLInputElement[]) {
        let v = x.value;
        if (x.id == 'key') {
          v = v.replace(/^\s+|\s+$/g, '');
          if (!v && stored?.has_key) body.push('clearkey=1');
        }
        if (x.id == 'pass' && !v && stored?.has_pass && ssid == stored.ssid) body.push('clearpass=1');
        if (x.id == 'una' && unaskedChanged) body.push('unasked=' + (x.checked ? '1' : '0'));
        if (x.name && !x.disabled && (x.type != 'checkbox' || x.checked))
          body.push(encodeURIComponent(x.name) + '=' + encodeURIComponent(v));
      }
      if (lan) body.push('pin=' + pin);
      busy(true);
      failed('');
      rq('POST', form.getAttribute('action')!, body.join('&'), (s, r) => {
        if (s == 200) {
          bt.end();
          document.open();
          document.write(r);
          document.close();
          return;
        }
        busy(false);
        if (s == 403 && lan) back(r);
        else failed(s ? r : NET);
      });
      e.preventDefault();
    } catch {}
  }

  function save(e: SubmitEvent) {
    // Phrases over their space: the device would refuse the save, so it is not sent.
    if (phrasesLoaded && used(phrases) > DEVICE.phrasesBytes) {
      e.preventDefault();
      saveError = 'The phrases are too long together. Shorten them to save.';
      return;
    }
    send(
      e,
      (on) => (saving = on),
      (m) => (saveError = m),
    );
  }

  // Erasing cannot be undone, so it takes a second tap, as Forget does on the device.
  function erase(e: SubmitEvent) {
    clearTimeout(disarm);
    if (!eraseArmed) {
      e.preventDefault();
      eraseArmed = true;
      disarm = setTimeout(() => (eraseArmed = false), 4000);
      return;
    }
    eraseArmed = false;
    send(
      e,
      (on) => (erasing = on),
      (m) => (eraseError = m),
    );
  }

  // A reset is an edit like any other and takes Save to keep. The button then hides, so if it had the focus, the
  // focus goes to its field rather than off the page. The default service is checked like any other, so the
  // endpoint's reset turns the certificate switch off too.
  function reset(e: MouseEvent, field: 'url' | 'model') {
    const input = document.getElementById(field) as HTMLInputElement;
    if (document.activeElement == e.currentTarget) input.focus();
    if (field == 'url') {
      url = DEVICE.url;
      insecure = false;
      endpointEdited();
    } else model = DEVICE.model;
  }

  function pick(e: Event) {
    const v = (e.currentTarget as HTMLSelectElement).value;
    if (v) {
      ssid = v;
      networkEdited();
      flushSync();
      passField.focus();
    }
  }

  // Start: on the home network the PIN step; on the hotspot the networks found before the hotspot came up, and the
  // stored settings.
  onMount(() => {
    if (lan) {
      document.title = 'VocaKey settings';
      if (checking) unlock(saved, true);
      else gate.focus();
      return;
    }
    rq('GET', '/scan', null, (s, r) => {
      const n = json<{ s: string; p?: number }[]>(r);
      if (!(Array.isArray(n) && n.length > 0)) {
        hint = s == 200 ? 'No networks found nearby. Type the name.' : 'Type the network name.';
        return;
      }
      nearby = n;
    });
    rq('GET', '/config', null, (s, r) => {
      if (s == 200) fill(json<Stored>(r));
    });
  });
</script>

<main>
  <h1>VocaKey {lan ? 'settings' : 'setup'}</h1>
  {#if lan}
    <div hidden={unlocked}>
      <PinGate bind:this={gate} {checking} onpin={(v) => unlock(v)} />
    </div>
  {/if}
  <div id="set" hidden={lan && !unlocked}>
    {#if !lan}<p class="sub">Connect it to your Wi-Fi and to a transcription service.</p>{/if}
    <!-- autocomplete=on plus a username/current-password pair is what makes a password manager offer to fill and
         to save. -->
    <form id="sf" method="POST" action="/save" autocomplete="on" onsubmit={save}>
      <h2>
        <i class="d" aria-hidden="true" style="background:#A8C7FA"
          ><svg viewBox="0 0 24 24"
            ><path d="M3 9.6a13 13 0 0 1 18 0M6.4 13a8 8 0 0 1 11.2 0M9.8 16.4a3.2 3.2 0 0 1 4.4 0" /><circle
              class="k"
              cx="12"
              cy="19.4"
              r="1.7"
            /></svg
          ></i
        >Wi-Fi
      </h2>
      <!-- The SSID stays a real <input>, not a <select>: password managers look for a text field marked
           autocomplete=username next to a password field, and a <select> breaks that detection. The scan's picker
           sits inside it and writes into it instead. Each input comes before its label, for the floating-name
           rule in app.css. -->
      <div class="f w">
        <input
          id="ssid"
          name="ssid"
          maxlength={DEVICE.max.ssid}
          required
          placeholder=" "
          autocomplete="username"
          autocapitalize="off"
          autocorrect="off"
          spellcheck="false"
          bind:value={ssid}
          oninput={networkEdited}
        />
        <label for="ssid">Network</label>
        {#if nearby.length}
          <span class="t" id="nb"
            >Nearby<select id="netsel" aria-label="Nearby networks" onchange={pick}>
              <option value="">Choose a network</option>
              <!-- Text, never markup: an SSID is 32 bytes of anything. -->
              {#each nearby as n}<option value={n.s}>{n.s + (n.p ? ' 🔒' : '')}</option>{/each}
            </select></span
          >
        {/if}
      </div>
      <p class="h" id="hint">{hint}</p>
      <div class="f w">
        <input
          id="pass"
          name="pass"
          type={showPass ? 'text' : 'password'}
          maxlength={DEVICE.max.pass}
          placeholder=" "
          autocomplete="current-password"
          autocapitalize="off"
          autocorrect="off"
          spellcheck="false"
          bind:value={pass}
          bind:this={passField}
        />
        <label for="pass">Password</label>
        <button
          type="button"
          class="t"
          id="tp"
          aria-label="Show password"
          aria-pressed={showPass}
          onclick={() => (showPass = !showPass)}>{showPass ? 'Hide' : 'Show'}</button
        >
      </div>

      <h2>
        <i class="d" aria-hidden="true" style="background:#34D399"
          ><svg viewBox="0 0 24 24"
            ><rect x="9" y="3" width="6" height="11" rx="3" /><path d="M5.5 11a6.5 6.5 0 0 0 13 0M12 17.5V21" /></svg
          ></i
        >Transcription
      </h2>
      <!-- The endpoint, the model, the language and the key, one under the other. The pattern is the device's own
           rule: printable ASCII, no '@'. -->
      <div class={url == DEVICE.url ? 'f' : 'f ch'}>
        <input
          id="url"
          name="url"
          type="url"
          maxlength={DEVICE.max.url}
          required
          placeholder=" "
          pattern="https?://[!-?A-~]+"
          title="An http:// or https:// address"
          autocapitalize="off"
          autocorrect="off"
          spellcheck="false"
          bind:value={url}
          oninput={endpointEdited}
        />
        <label for="url">OpenAI-compatible transcription endpoint</label>
        <button
          type="button"
          class="rb"
          id="ru"
          aria-label="Reset the endpoint to the default"
          title="Reset to {DEVICE.url}"
          onclick={(e) => reset(e, 'url')}
          ><svg viewBox="0 0 24 24"><path d="M4.5 12a7.5 7.5 0 1 0 2.2-5.3L4.5 9M4.5 4.5V9H9" /></svg></button
        >
      </div>
      <p class="h">A <code>/v1/audio/transcriptions</code> URL.</p>
      <div class={model == DEVICE.model ? 'f' : 'f ch'}>
        <input
          id="model"
          name="model"
          maxlength={DEVICE.max.model}
          required
          placeholder=" "
          autocapitalize="off"
          autocorrect="off"
          spellcheck="false"
          bind:value={model}
        />
        <label for="model">Model</label>
        <button
          type="button"
          class="rb"
          id="rm"
          aria-label="Reset the model to the default"
          title="Reset to {DEVICE.model}"
          onclick={(e) => reset(e, 'model')}
          ><svg viewBox="0 0 24 24"><path d="M4.5 12a7.5 7.5 0 1 0 2.2-5.3L4.5 9M4.5 4.5V9H9" /></svg></button
        >
      </div>
      <div class="f">
        <input
          id="lang"
          name="lang"
          maxlength={DEVICE.max.lang}
          placeholder="Detected from speech"
          autocapitalize="off"
          autocorrect="off"
          spellcheck="false"
          bind:value={lang}
        />
        <label for="lang">Language</label>
      </div>
      <p class="h">Optional: a code such as en or pt.</p>
      <!-- The device sends the stored key with the other settings, and it is filled in: Show shows it. Saved as it
           is, it stays; changed, it is replaced; emptied, a save asks the device to delete it (clearkey). -->
      <div class="f w">
        <input
          id="key"
          name="key"
          type={showKey ? 'text' : 'password'}
          maxlength={DEVICE.max.key}
          placeholder="sk-…"
          autocomplete="off"
          autocapitalize="off"
          autocorrect="off"
          spellcheck="false"
          bind:value={key}
        />
        <label for="key">API key</label>
        <button
          type="button"
          class="t"
          id="tk"
          aria-label="Show API key"
          aria-pressed={showKey}
          onclick={() => (showKey = !showKey)}>{showKey ? 'Hide' : 'Show'}</button
        >
      </div>
      <p class="h" id="kh">
        {hasKey ? 'Clear the field to delete the stored key.' : 'Not needed by most local servers.'}
      </p>
      <!-- What few people need, behind a switch of its own. The switch has no name, so it is not part of the form;
           it opens by itself when something in it is on. -->
      <label class="o" id="ao">Advanced options<input type="checkbox" id="adv" bind:checked={advanced} /></label>
      <div id="advs" hidden={!advanced}>
        <!-- For a server with a self-signed certificate. Only an https:// endpoint has one: for any other the
             switch is disabled, so that a save turns it off. -->
        <label class={tls ? 'o' : 'o off'} id="ib"
          >Accept any certificate<input
            type="checkbox"
            id="ins"
            name="insecure"
            value="1"
            disabled={!tls}
            bind:checked={insecure}
          /></label
        >
        <p class="h">For your own https:// server with a self-signed certificate.</p>
        <!-- A computer that wants to flash new firmware asks the device, which asks the person at it to tap Restart
             (tools/flash.sh). Switched on, it does not ask. The same switch as Settings, Updates on the device. No
             name: save() sends it only when it was changed here (unaskedChanged). -->
        <label class="o" id="ua"
          >Update firmware without asking<input
            type="checkbox"
            id="una"
            bind:checked={unasked}
            onchange={() => (unaskedChanged = true)}
          /></label
        >
        <p class={unasked ? 'h warn' : 'h'} id="uah">
          {unasked
            ? 'Any computer this keyboard is plugged into can install firmware on it, with no tap on the device.'
            : 'When a computer installs firmware, the device asks first, and you tap Restart on it.'}
        </p>
      </div>

      <h2>
        <i class="d" aria-hidden="true" style="background:#FDD663"
          ><svg viewBox="0 0 24 24"
            ><rect x="2" y="6" width="20" height="12" rx="3" /><path
              d="M6 10h.01M10 10h.01M14 10h.01M18 10h.01M8 14h8"
            /></svg
          ></i
        >Keyboard
      </h2>
      <div class="f s">
        <select id="layout" name="layout" bind:value={layout}>
          <option value={ANY_COMPUTER[0]}>{ANY_COMPUTER[1]}</option>
          {#each LAYOUT_GROUPS as [group, layouts]}
            <optgroup label={group}>
              {#each layouts as [value, label]}<option {value}>{label}</option>{/each}
            </optgroup>
          {/each}
        </select><label for="layout">Layout of the computer</label>
      </div>
      <p class="h">It must match the computer's own setting, or accented letters come out wrong.</p>
      <!-- What the on-screen Send button strikes. The value is the send_key_t index (main/config_store.h), so
           these options must stay in the enum's order. -->
      <div class="f s">
        <select id="sendkey" name="sendkey" bind:value={sendkey}>
          <option value="0">Enter</option>
          <option value="1">Cmd / Win + Enter</option>
          <option value="2">Ctrl + Enter</option>
          <option value="3">Shift + Enter</option>
        </select><label for="sendkey">Send key</label>
      </div>
      <p class="h">What the device's Send button types.</p>

      <Phrases bind:values={phrases} bind:count={phraseCount} loaded={phrasesLoaded} />

      <Bluetooth bind:this={bt} pin={() => pin} onrefused={back} />

      <h2>
        <i class="d" aria-hidden="true" style="background:#FFB030"
          ><svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="8.5" /><path class="k" d="M12 3.5a8.5 8.5 0 0 1 0 17z" /></svg
          ></i
        >Display
      </h2>
      <!-- The values are orient_t's stored integers (2 and 3 are retired; the device reads them back as 0 and 1).
           The names are the device's own, from Display, Rotation. -->
      <div class="f s">
        <select id="orient" name="orient" bind:value={orient}>
          <option value="0">Upright</option>
          <option value="1">Upside down</option>
          <option value="4">Automatic</option>
        </select><label for="orient">Rotation</label>
      </div>
      <!-- The rest of the Display and Sound settings, and the Bluetooth switch: set on the device itself, so no fields
           here. An imported settings file sends them with the save. -->
      {#if importedPrefs}
        <input type="hidden" name="bright" value={importedPrefs.bright} />
        <input type="hidden" name="aon" value={importedPrefs.aon} />
        <input type="hidden" name="dim" value={importedPrefs.dim} />
        <input type="hidden" name="beep" value={importedPrefs.beep} />
        <input type="hidden" name="ble" value={importedPrefs.ble} />
      {/if}
      {#if importedBonds}
        <input type="hidden" name="btid" value={importedBonds.identity} />
        {#each importedBonds.pairings as p, i}<input type="hidden" name="bond{i}" value={p} />{/each}
      {/if}

      <SettingsFile limits={LIMITS} bluetooth={() => !!stored?.bt} {load} {loadBonds} onimport={importFile} />

      <p class="err" id="se" role="alert">{saveError}</p>
      <button class="b" id="sb" disabled={saving}
        >{saving ? 'Saving…' : lan ? 'Save' : 'Save and connect'}</button
      >
    </form>
    <form id="ef" method="POST" action="/erase" onsubmit={erase}>
      <button class={eraseArmed ? 'b x warn' : 'b x'} id="eb" disabled={erasing}
        >{erasing ? 'Erasing…' : eraseArmed ? 'Tap again to erase' : 'Erase stored credentials'}</button
      >
      <p class="err" id="ee" role="alert">{eraseError}</p>
    </form>
    <p class="n">
      The API key and endpoint are stored unencrypted. Anyone with this device and a USB cable can read them. Erase
      them before you lend it.
    </p>
    {#if lan}
      <button
        type="button"
        class="lk"
        id="fp"
        onclick={() => {
          keepPin('');
          location.reload();
        }}>Forget the PIN on this browser</button
      >
    {/if}
    <!-- Which commit built this firmware: handy when reporting a bug or confirming a flash. -->
    <p class="n" id="fw">{firmware ? 'Firmware ' + firmware : ''}</p>
  </div>
</main>
