<script lang="ts">
  // Phrases, typed from the device's own list (the button beside Settings), each then sent with the Send key. They
  // share one space, PHRASES_BYTES_MAX bytes (components/core/include/core/phrases.h), which every field also has
  // as its maxlength: no one phrase can be longer.
  //
  // The first `count` fields show, the stored phrases to begin with, and no empty one; Add phrase opens the next,
  // up to PHRASES_MAX. Every field that shows has its x, so one opened by mistake closes again. A field left
  // empty, or only spaces, is sent empty, and the device drops it on save (it tidies each as it does a transcript
  // and closes the gaps). They stay disabled, and so out of a save, until the device's list has arrived: a save
  // after a failed or garbled load would otherwise store empty fields over the phrases. A form with no phrase
  // fields keeps the stored ones.
  import { flushSync } from 'svelte';
  import { DEVICE } from '../lib/device';
  import { used } from '../lib/phrases';

  let {
    values = $bindable(),
    count = $bindable(),
    loaded,
  }: { values: string[]; count: number; loaded: boolean } = $props();

  const MAX = DEVICE.phrasesBytes;
  let fields: HTMLInputElement[] = $state([]);
  let add: HTMLButtonElement;

  const bytes = $derived(used(values));
  const percent = $derived(Math.ceil((bytes * 100) / MAX));
  const over = $derived(bytes > MAX);

  function open() {
    if (count < values.length) {
      flushSync(() => count++);
      fields[count - 1].focus();
    }
  }

  // The x removes its phrase, and those under it move up one: what Save sends is then what the device will list,
  // in the same order and with the same numbers. It takes Save, as every edit here does (reload the page to have
  // it back). A focused x whose field goes (the last one) hands the focus to Add phrase rather than off the page.
  function remove(i: number, x: HTMLButtonElement) {
    const focused = document.activeElement == x;
    flushSync(() => {
      values.splice(i, 1);
      values.push('');
      count--;
    });
    if (focused) (i < count ? fields[i] : add).focus();
  }
</script>

<h2>
  <i class="d" aria-hidden="true" style="background:#C58AF9"
    ><svg viewBox="0 0 24 24"
      ><path d="M5 4.5h14a2 2 0 0 1 2 2V15a2 2 0 0 1-2 2h-8l-4 3.5V17H5a2 2 0 0 1-2-2V6.5a2 2 0 0 1 2-2z" /><circle
        class="k"
        cx="8"
        cy="10.8"
        r="1.3"
      /><circle class="k" cx="12" cy="10.8" r="1.3" /><circle class="k" cx="16" cy="10.8" r="1.3" /></svg
    ></i
  >Phrases
</h2>
<div class={over ? 'ub over' : 'ub'} id="ub" hidden={!loaded}>
  <i id="ubf" style:width="{Math.min(100, (bytes * 100) / MAX)}%"></i>
</div>
<p class={over ? 'h warn' : 'h'} id="ubt" hidden={!loaded}>
  {loaded
    ? over
      ? `${percent}% of the space for phrases: shorten them to save.`
      : `${percent}% of the space for phrases used.`
    : ''}
</p>
<div id="phs">
  {#each values as _, i}
    <div class="f ch" hidden={i >= count}>
      <input
        id="ph{i}"
        name="ph{i}"
        maxlength={MAX}
        placeholder=" "
        autocomplete="off"
        disabled={!loaded}
        bind:value={values[i]}
        bind:this={fields[i]}
      />
      <label for="ph{i}">Phrase {i + 1}</label>
      <button
        type="button"
        class="rb rx"
        aria-label="Remove phrase {i + 1}"
        onclick={(e) => remove(i, e.currentTarget)}
        ><svg viewBox="0 0 24 24"><path d="M7 7l10 10M17 7L7 17" /></svg></button
      >
    </div>
  {/each}
</div>
<button type="button" class="b q" id="pa" hidden={!loaded || count >= values.length} bind:this={add} onclick={open}
  >Add phrase</button
>
