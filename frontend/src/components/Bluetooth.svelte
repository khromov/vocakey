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
  // Counts stop()s: an answer to a request sent before the latest one belongs to a page that has moved on.
  let round = 0;
  let disarm: ReturnType<typeof setTimeout> | undefined;

  const linked = $derived(info?.st == 2);
  const pairable = $derived(info?.st == 1);
  // Switched on, and its radio did not start: the device tries again by itself, and says so until it has.
  const failed = $derived(info?.st == 3);
  // What the computer's Bluetooth list calls the keyboard: the device's name, as its own Bluetooth screen shows it.
  const name = $derived(info?.name || 'the VocaKey keyboard');
  const status = $derived(
    !info?.on
      ? 'Off. Typing goes over USB.'
      : linked
        ? 'Connected.'
        : failed
          ? 'Bluetooth didn’t start. If it stays like this, switch the device off and on.'
          : info.bonded
          ? pairable
            ? `Pairing is open: another computer can pair now. Find ${name} in its Bluetooth settings.`
            : 'The paired computer is away, or has Bluetooth off.'
          : pairable
            ? `Ready to pair. Find ${name} in your computer’s Bluetooth settings.`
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

  /** Back to the PIN step: no more asking, and an answer still on its way is dropped (it would start the poll
   *  again, with the refused PIN, or send the page back to the PIN step a second time while a new one is typed).
   *  The next show(), after the PIN is accepted, starts afresh. */
  export function stop() {
    round++;
    clearTimeout(poll);
  }

  /** The page has been replaced by the device's answer: no more asking, ever, and no answer acted on. */
  export function end() {
    gone = true;
    stop();
  }

  /** A quiet ask (the poll) shows no error: the next one may get through. An answer that is not the device's
   *  state (cut off, garbled) counts as a failure, so the switch goes back to what the device last said and the
   *  poll goes on. */
  function ask(what: string, quiet = false) {
    const mine = round;
    rq('POST', '/bt', 'do=' + what + (lan ? '&pin=' + pin() : ''), (s, r) => {
      if (gone || mine != round) return;
      const b = s == 200 ? json<Bt>(r) : null;
      if (b && b.on != null) {
        error = '';
        show(b);
      } else if (s == 403 && lan) onrefused(r);
      else {
        if (!quiet) error = s && s != 200 ? r : NET;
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
  <button type="button" class="b q" id="bp" disabled={!info?.on || linked || pairable || failed} onclick={() => ask('pair')}
    >{info?.on && pairable ? 'Pairing is open' : 'Pair a computer'}</button
  >
  <button type="button" class={forgetArmed ? 'b q warn' : 'b q'} id="bf" disabled={!info?.on || !info.bonded} onclick={forget}
    >{forgetArmed ? 'Tap again to forget' : 'Forget computer'}</button
  >
  <p class="err" id="be" role="alert">{error}</p>
</div>
