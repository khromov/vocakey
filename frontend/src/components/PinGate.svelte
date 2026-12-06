<script lang="ts">
  // The PIN step, on the home network. The device checks the PIN and answers with the settings; this gate only
  // spares the user a form they could not save: /save, /erase and /bt check the PIN again themselves.
  import { flushSync } from 'svelte';
  import { storageWorks } from '../lib/pin';

  let {
    checking,
    onpin,
  }: {
    /** a remembered PIN is being tried: say so, and hide the boxes meanwhile */
    checking: boolean;
    /** six digits, typed or pasted */
    onpin: (pin: string) => void;
  } = $props();

  let value = $state('');
  let message = $state('');
  let focused = $state(false);
  let input: HTMLInputElement;
  const remembers = storageWorks();

  // The box the next digit goes into, while the field has the focus.
  const active = $derived(focused ? Math.min(value.length, 5) : -1);

  /** Says what went wrong (the boxes turn amber), or clears it given ''. */
  export function say(t: string) {
    message = t;
  }

  export function clear() {
    value = '';
  }

  export function focus() {
    flushSync();
    input.focus();
  }

  function oninput() {
    const v = input.value.replace(/\D/g, '').slice(0, 6);
    if (v != input.value) input.value = v;
    value = v;
    if (v) message = '';
    if (v.length == 6) onpin(v);
  }

  // Keep the caret at the end, where the next digit goes.
  function caret() {
    const n = input.value.length;
    try {
      input.setSelectionRange(n, n);
    } catch {}
  }

  function onsubmit(e: SubmitEvent) {
    e.preventDefault();
    if (value.length < 6) {
      message = 'Enter all six digits.';
      input.focus();
    } else onpin(value);
  }
</script>

<div id="gate">
  <p class="sub">{checking ? 'Checking the saved PIN…' : 'Enter the PIN the device shows.'}</p>
  <!-- No name on the PIN box, and a POST: a form sent without the script carries nothing, and a PIN must never
       land in a URL. -->
  <form id="gf" method="post" action="/unlock" hidden={checking} {onsubmit}>
    <div class={message ? 'pin e' : 'pin'} id="pn">
      <input
        id="pi"
        inputmode="numeric"
        pattern="[0-9]*"
        autocomplete="one-time-code"
        aria-label="PIN"
        bind:this={input}
        {value}
        {oninput}
        onfocus={() => {
          focused = true;
          caret();
        }}
        onblur={() => (focused = false)}
        onclick={caret}
        onkeyup={caret}
      />
      <span id="bx" aria-hidden="true">
        {#each [0, 1, 2, 3, 4, 5] as i}<i class={i == active ? 'on' : ''}>{value.charAt(i)}</i>{/each}
      </span>
    </div>
    <p class="err" id="gm" role="alert">{message}</p>
    <button class="b">Unlock</button>
  </form>
  <!-- The gear: a ring, and a second one of eight dashes for its teeth. -->
  <p class="n" hidden={checking}>
    On the device, tap
    <i class="wb" role="img" aria-label="the Settings button"
      ><svg viewBox="0 0 24 24"
        ><circle cx="12" cy="12" r="5.6" /><circle
          cx="12"
          cy="12"
          r="9.2"
          stroke-width="3.6"
          stroke-dasharray="3.61 3.61"
          stroke-linecap="butt"
        /></svg
      ></i
    >, then Wi-Fi, to see the PIN.
    <span id="gr" hidden={!remembers}>This browser remembers it.</span>
  </p>
</div>
