<script lang="ts">
  // The device's own Bluetooth screen: the switch, what the link is doing, pairing, forgetting. None of it belongs
  // to the form (no names): each control acts at once through /bt, as its twin on the device does. Hidden until the
  // device says it has a Bluetooth keyboard.
  import type { Bt } from '../lib/device';
  import { json, lan, NET, rq } from '../lib/net';

  let {
    pin,
    onrefused,
  }: {
    /** the PIN the device accepted, sent along on the home network */
    pin: () => string;
    /** the device refused the PIN (replaced on the device meanwhile, or locked): its words */
    onrefused: (message: string) => void;
  } = $props();

  // What the device last said, and the switch, which a tap moves before the device answers.
  let info = $state<Bt | null>(null);
  let on = $state(false);
  let error = $state('');
  let forgetArmed = $state(false);
  let poll: ReturnType<typeof setTimeout> | undefined;
  let gone = false;
  let disarm: ReturnType<typeof setTimeout> | undefined;

  const linked = $derived(info?.st == 2);
  const pairable = $derived(info?.st == 1);
  const status = $derived(
    !info?.on
      ? 'Off. Typing goes over USB.'
      : linked
        ? 'Connected.'
        : info.bonded
          ? pairable
            ? 'Pairing is open: another computer can pair now.'
            : 'The paired computer is away, or has Bluetooth off.'
          : pairable
            ? 'Ready to pair. Find VocaKey Keyboard in your computer’s Bluetooth settings.'
            : 'Turning on…',
  );

  /** Shows what the device says. While a computer is still expected the page asks again every three seconds, so
   *  one that pairs or comes back shows by itself; not while the tab is hidden, and never again after a refused
   *  PIN (stop()), since every refusal counts toward the lock. */
  export function show(b: Bt | null | undefined) {
    if (gone || !b || b.on == null) return;
    info = b;
    on = !!b.on;
    clearTimeout(poll);
    if (b.on && b.st != 2) poll = setTimeout(() => (document.hidden ? show(info) : ask('status', true)), 3000);
  }

  export function stop() {
    clearTimeout(poll);
  }

  /** The page has been replaced by the device's answer: no more asking, not even for an answer still on its way. */
  export function end() {
    gone = true;
    clearTimeout(poll);
  }

  /** A quiet ask (the poll) shows no error: the next one may get through. */
  function ask(what: string, quiet = false) {
    rq('POST', '/bt', 'do=' + what + (lan ? '&pin=' + pin() : ''), (s, r) => {
      if (s == 200) {
        error = '';
        show(json<Bt>(r));
      } else if (s == 403 && lan) onrefused(r);
      else {
        if (!quiet) error = s ? r : NET;
        show(info);
      }
    });
  }

  // Forgetting cannot be undone from here, so it takes a second tap, as on the device.
  function forget() {
    clearTimeout(disarm);
    if (!forgetArmed) {
      forgetArmed = true;
      disarm = setTimeout(() => (forgetArmed = false), 4000);
      return;
    }
    forgetArmed = false;
    ask('forget');
  }
</script>

<div id="bt" hidden={!info}>
  <h2>
    <i class="d" aria-hidden="true" style="background:#78D9EC"
      ><svg viewBox="0 0 24 24"><path d="M7 7.5l10 9-5 4.5V3l5 4.5-10 9" /></svg></i
    >Bluetooth
  </h2>
  <label class="o"
    >Bluetooth keyboard<input
      type="checkbox"
      id="bo"
      bind:checked={on}
      onchange={(e) => ask(e.currentTarget.checked ? 'on' : 'off')}
    /></label
  >
  <p class="h" id="bs">{info ? status : ''}</p>
  <button type="button" class="b q" id="bp" disabled={!info?.on || linked || pairable} onclick={() => ask('pair')}
    >{info?.on && pairable ? 'Pairing is open' : 'Pair a computer'}</button
  >
  <button type="button" class={forgetArmed ? 'b q warn' : 'b q'} id="bf" disabled={!info?.on || !info.bonded} onclick={forget}
    >{forgetArmed ? 'Tap again to forget' : 'Forget computer'}</button
  >
  <p class="err" id="be" role="alert">{error}</p>
</div>
