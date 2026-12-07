<script lang="ts">
  // The settings file (lib/settingsfile.ts): Export saves everything the device has stored to a file, after a warning
  // that the file holds the Wi-Fi password and the API key; Import reads one into the form, to be checked and saved
  // with Save, as anything typed is. None of it belongs to the form (no names).
  //
  // A phone's captive-portal sheet, where the setup hotspot's page usually opens, may neither save a download nor open
  // a file picker. So the file is also there as text, to copy, and a file's text can be pasted in.
  //
  // The Bluetooth pairings go into a file only when ticked in the export's dialog, each time: they let whoever has the
  // file pose as this keyboard to the computers paired with it.
  import { flushSync } from 'svelte';
  import type { Stored } from '../lib/device';
  import { lan } from '../lib/net';
  import {
    fileName,
    fileText,
    readFile,
    TEXT_MAX,
    toFile,
    type Imported,
    type Limits,
    type Pairings,
  } from '../lib/settingsfile';

  let {
    limits,
    bluetooth,
    load,
    loadBonds,
    onimport,
  }: {
    limits: Limits;
    /** the device has a Bluetooth keyboard, whose pairings could go into the file */
    bluetooth: () => boolean;
    /** the device's settings as they are now, fresh (null: it could not say; the message, if any, is shown) */
    load: (done: (c: Stored | null, message: string) => void) => void;
    /** the device's pairings (null: it could not say; the message, if any, is shown) */
    loadBonds: (done: (b: Pairings | null, message: string) => void) => void;
    /** fills the form from a file, and then says what is worth saying about the change */
    onimport: (f: Imported, done: (notes: string[]) => void) => void;
  } = $props();

  let asking = $state(false);
  let hasBt = $state(false);
  let withBonds = $state(false);
  let busy = $state(false);
  let error = $state('');
  let saved = $state('');
  // The last export's text, for a browser that would not save it, and whether it is shown.
  let text = $state('');
  let showText = $state(false);
  let copied = $state('');
  let pasting = $state(false);
  let pasted = $state('');
  let notes = $state<string[]>([]);
  let exportButton: HTMLButtonElement;
  // svelte-ignore non_reactive_update
  let okButton: HTMLButtonElement;
  let picker: HTMLInputElement;
  let textBox: HTMLTextAreaElement;
  let pasteBox: HTMLTextAreaElement;

  function ask() {
    error = '';
    hasBt = bluetooth();
    withBonds = false;
    asking = true;
    flushSync();
    okButton.focus();
  }

  function cancel() {
    asking = false;
    flushSync();
    exportButton.focus();
  }

  // The settings as the device has them this moment, not as the page loaded them: they may have changed on the
  // device since, and what is typed here and not saved is not stored.
  function go() {
    const bonds = withBonds && hasBt;
    asking = false;
    busy = true;
    saved = '';
    text = ''; // a failed export must not leave the last one's text to show
    copied = '';
    showText = false;
    load((c, message) => {
      if (!c) return failed(message);
      if (!bonds) return write(c);
      loadBonds((b, message) => (b ? write(c, b) : failed(message)));
    });
  }

  function failed(message: string) {
    busy = false;
    error = message;
  }

  function write(c: Stored, b?: Pairings) {
    busy = false;
    const f = toFile(c, limits, new Date(), b);
    if (typeof f == 'string') return failed(f);
    text = fileText(f);
    const name = fileName(c.id);
    const n = b ? b.pairings.length : 0;
    // A pairing the device has but could not put in a file (logged on the device) must not read as none at all.
    const left = b?.left || 0;
    const holds = !b
      ? 'your Wi-Fi password and API key'
      : n && left
        ? `your Wi-Fi password, API key and ${n} of the device’s ${n + left} Bluetooth pairings: it could not export the others`
        : n
          ? `your Wi-Fi password, API key and Bluetooth pairing${n > 1 ? 's' : ''}`
          : left
            ? `your Wi-Fi password and API key, but no Bluetooth pairing: the device could not export the ${left > 1 ? left + ' it has' : 'one it has'}`
            : 'your Wi-Fi password and API key (no computer is paired, so no pairing)';
    if (download(name, text)) saved = `Saved as ${name}. Keep it private: it holds ${holds}.`;
    else {
      saved = 'This browser cannot save files here. Copy the text below into a file.';
      showText = true;
    }
    exportButton.focus();
  }

  function download(name: string, body: string): boolean {
    try {
      const a = document.createElement('a');
      if (!('download' in a)) return false;
      a.href = URL.createObjectURL(new Blob([body], { type: 'application/json' }));
      a.download = name;
      document.body.appendChild(a);
      a.click();
      a.remove();
      // Not at once: some browsers read the file only after the click has returned.
      setTimeout(() => URL.revokeObjectURL(a.href), 60000);
      return true;
    } catch {
      return false;
    }
  }

  // No clipboard API on a page served over plain HTTP: the selection, copied as a person would.
  function copy() {
    textBox.focus();
    textBox.select();
    let ok = false;
    try {
      ok = document.execCommand('copy');
    } catch {}
    copied = ok ? 'Copied.' : 'Select the text and copy it.';
  }

  function take(t: string) {
    error = '';
    notes = [];
    const r = readFile(t, limits);
    if ('error' in r) {
      error = r.error;
      return;
    }
    const file = r.file;
    onimport(file, (said) => {
      notes = [`Filled in from ${file.device || 'the file'}. Check the settings, then tap Save.`, ...r.notes, ...said];
      pasting = false;
      pasted = '';
    });
  }

  function picked() {
    const f = picker.files && picker.files[0];
    picker.value = ''; // the same file again is a new choice
    if (!f) return;
    if (f.size > TEXT_MAX) {
      error = 'This file is too large to be a VocaKey settings file.';
      return;
    }
    const r = new FileReader();
    r.onload = () => take(String(r.result || ''));
    r.onerror = () => (error = 'The file could not be read.');
    r.readAsText(f);
  }

  function openPaste() {
    pasting = !pasting;
    if (pasting) {
      flushSync();
      pasteBox.focus();
    }
  }

  function keys(e: KeyboardEvent) {
    if (!asking) return;
    if (e.key == 'Escape') cancel();
    // The dialog sits inside the settings form: Enter on its box would submit that form, a save. It is OK instead,
    // as on the OK button, where the focus starts.
    else if (e.key == 'Enter' && e.target instanceof HTMLInputElement) {
      e.preventDefault();
      go();
    }
  }
</script>

<svelte:window onkeydown={keys} />

<div id="xs">
  <h2>
    <i class="d" aria-hidden="true" style="background:#C4C7C5"
      ><svg viewBox="0 0 24 24"
        ><path d="M6 3h8l4 4v14H6zM14 3v4h4" /><path d="M12 10v7M9 14l3 3 3-3" /></svg
      ></i
    >Settings file
  </h2>
  <p class="h">Save every setting to a file, or fill this page in from one.</p>
  <button type="button" class="b q" id="xe" disabled={busy} bind:this={exportButton} onclick={ask}
    >{busy ? 'Exporting…' : 'Export settings'}</button
  >
  <button type="button" class="b q" id="xi" onclick={() => picker.click()}>Import settings</button>
  <input type="file" id="xf" accept=".json,application/json,text/plain" hidden bind:this={picker} onchange={picked} />
  <p class="h" id="xn">
    {#if !lan}In a phone’s sign-in sheet, files may not save or open. Use the text instead, or open
      http://192.168.4.1 in a browser.{/if}
  </p>
  <button type="button" class="lk" id="xp" aria-expanded={pasting} onclick={openPaste}
    >{pasting ? 'Close' : 'Paste a file’s text instead'}</button
  >
  <div hidden={!pasting}>
    <textarea
      id="xt"
      aria-label="The settings file’s text"
      autocomplete="off"
      autocapitalize="off"
      spellcheck="false"
      bind:value={pasted}
      bind:this={pasteBox}
    ></textarea>
    <button type="button" class="b q" id="xg" disabled={!pasted.trim()} onclick={() => take(pasted)}
      >Import this text</button
    >
  </div>
  <p class="err" id="xr" role="alert">{error}</p>
  <div id="xm" role="status">
    {#each notes as n}<p class="h">{n}</p>{/each}
  </div>
  <p class="h warn" id="xd">{saved}</p>
  {#if text}
    <button type="button" class="lk" id="xw" aria-expanded={showText} onclick={() => (showText = !showText)}
      >{showText ? 'Hide the text' : 'No file? Show the text'}</button
    >
  {/if}
  <div hidden={!showText}>
    <textarea id="xj" aria-label="The settings file’s text" readonly value={text} bind:this={textBox}></textarea>
    <button type="button" class="b q" id="xy" onclick={copy}>Copy</button>
    <p class="h" id="xk">{copied}</p>
  </div>
</div>

{#if asking}
  <div class="mo" id="xx">
    <div role="dialog" aria-modal="true" aria-labelledby="xh" aria-describedby="xb">
      <h3 id="xh">Export settings?</h3>
      <div id="xb">
        <p>The file holds your <b>Wi-Fi password</b> and your <b>API key</b>, as plain text.</p>
        <p>Anyone with the file can join your network and use the key. Keep it somewhere private.</p>
      </div>
      {#if hasBt}
        <!-- Off each time the dialog opens: the pairings are worth more to a thief than the rest. -->
        <label class="o" id="xpl">Include the Bluetooth pairing<input type="checkbox" id="xpb" bind:checked={withBonds} /></label>
        <p class={withBonds ? 'h warn' : 'h'} id="xph">
          With it, anyone with the file can also pose as this keyboard to the computer paired with it, and type into
          that computer. It restores the pairing only onto this same device.
        </p>
      {/if}
      <button type="button" class="b" id="xo" bind:this={okButton} onclick={go}>OK</button>
      <button type="button" class="b q" id="xc" onclick={cancel}>Cancel</button>
    </div>
  </div>
{/if}
