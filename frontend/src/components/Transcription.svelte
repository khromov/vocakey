<script lang="ts">
  // Transcription: the profiles (lib/profiles.ts), each a service the device can send recordings to, one of them in
  // use. A tab for each slot, in the colour and with the number the device's screens give it; under the tabs, the
  // fields of the one chosen. Every profile's fields stay in the form, the hidden ones too, so that a save carries
  // them all; a slot with no profile sends only its empty endpoint (url1=, ...), which deletes a stored one.
  //
  // The profile in use is the device's to say as much as the page's: it switches profiles from its own Settings. So
  // the page sends `prof` only once it was changed here (Use this profile), as it does "without asking": a page
  // opened before a switch on the device does not switch it back with a save about something else.
  //
  // Until the device's profiles have arrived the empty slots send nothing, and cannot be filled: a save after a
  // failed or garbled load would otherwise delete the stored ones. A form without a slot's endpoint keeps that slot.
  import { flushSync } from 'svelte';
  import { DEVICE } from '../lib/device';
  import { tlsHost } from '../lib/endpoint';
  import { added, suffix, title, unused, type Profile } from '../lib/profiles';

  let {
    profiles = $bindable(),
    tab = $bindable(),
    prof = $bindable(),
    profChanged = $bindable(),
    loaded,
    hasKey,
  }: {
    profiles: Profile[];
    /** the profile shown */
    tab: number;
    /** the profile in use, as a save will leave it */
    prof: number;
    /** whether it was changed here: only then is it sent */
    profChanged: boolean;
    /** the device's profiles have arrived */
    loaded: boolean;
    /** which stored profiles have a key: emptying one then asks the device to delete it */
    hasKey: boolean[];
  } = $props();

  const COLORS = DEVICE.profileColors;
  const many = $derived(profiles.filter((p) => p.used).length > 1);

  let showKey = $state(Array.from({ length: DEVICE.profiles }, () => false));
  // Added again here after a Remove: its stored key goes with the save (clearkey), so the field has none to delete
  let fresh = $state(Array.from({ length: DEVICE.profiles }, () => false));
  let tabs: HTMLButtonElement[] = $state([]);
  let firsts: HTMLInputElement[] = $state([]);
  let adds: HTMLButtonElement[] = $state([]);

  // The certificate switch vouches for one server: each profile's https:// host, as last seen. An endpoint on another
  // host, or no longer https://, turns that profile's switch off, so that a new service typed in never inherits it.
  let certHosts: string[] = Array.from({ length: DEVICE.profiles }, (_, k) => (k ? '' : tlsHost(DEVICE.url)));

  /** The form was filled from elsewhere (the device, a file): its endpoints are the ones the switches vouch for. */
  export function synced() {
    certHosts = profiles.map((p) => tlsHost(p.url));
    fresh = fresh.map(() => false);
  }

  function endpointEdited(k: number) {
    const h = tlsHost(profiles[k].url);
    if (h != certHosts[k]) profiles[k].insecure = false;
    certHosts[k] = h;
  }

  // A reset is an edit like any other and takes Save to keep. The button then hides, so if it had the focus, the
  // focus goes to its field rather than off the page. The default service is checked like any other, so the
  // endpoint's reset turns the certificate switch off too.
  function reset(e: MouseEvent, k: number, field: 'url' | 'model') {
    const input = document.getElementById(field + suffix(k)) as HTMLInputElement;
    if (document.activeElement == e.currentTarget) input.focus();
    if (field == 'url') {
      profiles[k].url = DEVICE.url;
      profiles[k].insecure = false;
      endpointEdited(k);
    } else profiles[k].model = DEVICE.model;
  }

  // The tabs, as tabs go: the arrows, Home and End move along them, and the one chosen is the one Tab stops at.
  function tabKey(e: KeyboardEvent, k: number) {
    const n = profiles.length;
    const to =
      e.key == 'ArrowRight' ? (k + 1) % n : e.key == 'ArrowLeft' ? (k + n - 1) % n : e.key == 'Home' ? 0 : e.key == 'End' ? n - 1 : -1;
    if (to < 0) return;
    e.preventDefault();
    flushSync(() => (tab = to));
    tabs[to].focus();
  }

  function add(k: number) {
    flushSync(() => {
      profiles[k] = added(DEVICE);
      certHosts[k] = tlsHost(DEVICE.url);
      fresh[k] = true;
    });
    firsts[k].focus();
  }

  // Taken out of the form, so a save deletes it on the device (its key with it). The one in use cannot be: another
  // must be put in use first.
  function remove(k: number) {
    flushSync(() => {
      profiles[k] = unused();
      showKey[k] = false;
    });
    adds[k].focus();
  }

  function use(k: number) {
    flushSync(() => {
      prof = k;
      profChanged = true;
    });
    tabs[k].focus();
  }
</script>

<h2>
  <i class="d" aria-hidden="true" style="background:#34D399"
    ><svg viewBox="0 0 24 24"
      ><rect x="9" y="3" width="6" height="11" rx="3" /><path d="M5.5 11a6.5 6.5 0 0 0 13 0M12 17.5V21" /></svg
    ></i
  >Transcription
</h2>
<p class="h">Up to four services. Switch between them here, or on the device in Settings, then Transcription.</p>
<div class="pt" role="tablist" aria-label="Profiles">
  {#each profiles as p, k}
    <button
      type="button"
      role="tab"
      id="pt{k}"
      class={tab == k ? 'on' : ''}
      aria-selected={tab == k}
      aria-controls="pp{k}"
      tabindex={tab == k ? 0 : -1}
      bind:this={tabs[k]}
      onclick={() => (tab = k)}
      onkeydown={(e) => tabKey(e, k)}
      ><i class={p.used ? 'pd' : 'pd e'} style:--c={COLORS[k]} aria-hidden="true">{k + 1}</i><span class="pl"
        ><span class="sr">Profile {k + 1}: </span>{p.used ? title(p, k) : 'Add'}</span
      ><span class="pu">{many && prof == k ? 'In use' : ''}</span></button
    >
  {/each}
</div>
{#each profiles as p, k}
  {@const s = suffix(k)}
  <div id="pp{k}" role="tabpanel" aria-labelledby="pt{k}" data-k={k} hidden={tab != k}>
    {#if p.used}
      <!-- The name, the endpoint, the model, the language and the key, one under the other. The endpoint's pattern
           is the device's own rule: printable ASCII, no '@'. -->
      <div class="f">
        <input
          id="pname{s}"
          name="pname{s}"
          maxlength={DEVICE.max.name}
          placeholder="Profile {k + 1}"
          autocomplete="off"
          spellcheck="false"
          bind:value={profiles[k].name}
          bind:this={firsts[k]}
        />
        <label for="pname{s}">Name</label>
      </div>
      <p class="h">Optional: what this page and the device call it.</p>
      <div class={p.url == DEVICE.url ? 'f' : 'f ch'}>
        <input
          id="url{s}"
          name="url{s}"
          type="url"
          maxlength={DEVICE.max.url}
          required
          placeholder=" "
          pattern="https?://[!-?A-~]+"
          title="An http:// or https:// address"
          autocapitalize="off"
          autocorrect="off"
          spellcheck="false"
          bind:value={profiles[k].url}
          oninput={() => endpointEdited(k)}
        />
        <label for="url{s}">OpenAI-compatible transcription endpoint</label>
        <button
          type="button"
          class="rb"
          id="ru{s}"
          aria-label="Reset the endpoint to the default"
          title="Reset to {DEVICE.url}"
          onclick={(e) => reset(e, k, 'url')}
          ><svg viewBox="0 0 24 24"><path d="M4.5 12a7.5 7.5 0 1 0 2.2-5.3L4.5 9M4.5 4.5V9H9" /></svg></button
        >
      </div>
      <p class="h">A <code>/v1/audio/transcriptions</code> URL.</p>
      <div class={p.model == DEVICE.model ? 'f' : 'f ch'}>
        <input
          id="model{s}"
          name="model{s}"
          maxlength={DEVICE.max.model}
          required
          placeholder=" "
          autocapitalize="off"
          autocorrect="off"
          spellcheck="false"
          bind:value={profiles[k].model}
        />
        <label for="model{s}">Model</label>
        <button
          type="button"
          class="rb"
          id="rm{s}"
          aria-label="Reset the model to the default"
          title="Reset to {DEVICE.model}"
          onclick={(e) => reset(e, k, 'model')}
          ><svg viewBox="0 0 24 24"><path d="M4.5 12a7.5 7.5 0 1 0 2.2-5.3L4.5 9M4.5 4.5V9H9" /></svg></button
        >
      </div>
      <div class="f">
        <input
          id="lang{s}"
          name="lang{s}"
          maxlength={DEVICE.max.lang}
          placeholder="Detected from speech"
          autocapitalize="off"
          autocorrect="off"
          spellcheck="false"
          bind:value={profiles[k].lang}
        />
        <label for="lang{s}">Language</label>
      </div>
      <p class="h">Optional: a code such as en or pt.</p>
      <!-- The device sends the stored key with the other settings, and it is filled in: Show shows it. Saved as it
           is, it stays; changed, it is replaced; emptied, a save asks the device to delete it (clearkey). -->
      <div class="f w">
        <input
          id="key{s}"
          name="key{s}"
          type={showKey[k] ? 'text' : 'password'}
          maxlength={DEVICE.max.key}
          placeholder="sk-…"
          autocomplete="off"
          autocapitalize="off"
          autocorrect="off"
          spellcheck="false"
          bind:value={profiles[k].key}
        />
        <label for="key{s}">API key</label>
        <button
          type="button"
          class="t"
          id="tk{s}"
          aria-label="Show API key"
          aria-pressed={showKey[k]}
          onclick={() => (showKey[k] = !showKey[k])}>{showKey[k] ? 'Hide' : 'Show'}</button
        >
      </div>
      <p class="h" id="kh{s}">
        {hasKey[k] && !fresh[k] ? 'Clear the field to delete the stored key.' : 'Not needed by most local servers.'}
      </p>
      <!-- Which one the device uses: said only once there is a choice. -->
      {#if prof == k}
        {#if many}<p class="h pq" id="pq{k}">
            {profChanged ? 'In use from the next save.' : 'In use on the device.'}{k
              ? ' To remove it, put another profile in use first.'
              : ''}
          </p>{/if}
      {:else}
        <div class="pb">
          <button type="button" class="b q" id="puse{k}" onclick={() => use(k)}>Use this profile</button>
          {#if k}<button type="button" class="b q" id="prm{k}" onclick={() => remove(k)}>Remove profile</button>{/if}
        </div>
      {/if}
    {:else}
      <input type="hidden" name="url{s}" value="" disabled={!loaded} />
      <p class="h">
        Profile {k + 1} is not set up. Add another service, or the same one with another model, language or key.
      </p>
      <button type="button" class="b q" id="padd{k}" disabled={!loaded} bind:this={adds[k]} onclick={() => add(k)}
        >Add profile</button
      >
    {/if}
  </div>
{/each}
<input type="hidden" name="prof" value={prof} disabled={!profChanged} />
