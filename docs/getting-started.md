# Getting started

VocaKey is a keyboard you talk to. Hold the button, speak, let go, and your
words are typed wherever your cursor is. This guide takes you from a new board
to your first dictation.

## What you need

- **The board:** Waveshare's
  [ESP32-S3-Touch-AMOLED-1.8](https://www.waveshare.com/esp32-s3-touch-amoled-1.8.htm?&aff_id=202794),
  about $30. Get the **V2**: Waveshare sells two boards under that name, and
  VocaKey runs on V2 only ([how to tell them apart](hardware.md#which-board)).
  The board's link is an affiliate link: buying through it supports VocaKey at
  no extra cost to you. Or use a
  [non-affiliate link](https://www.waveshare.com/esp32-s3-touch-amoled-1.8.htm).
- **A USB-C cable that carries data.** Some cables only charge.
- **Chrome or Edge on a computer**, to install it.
- **A speech service:** an OpenAI API key, another OpenAI-compatible service,
  or a server on your own network, which may need no key at all.
- **A phone**, or anything else with Wi-Fi, for the setup.

## 1. Install VocaKey

1. Plug the board into your computer.
2. Open the [install page](https://vocakey.dev/#install) in
   Chrome or Edge, and click **Install VocaKey**.
3. Pick the board in the list the browser shows, and click **Connect**.
4. In the installer's window, click **Install VocaKey**.
5. The installer asks whether to erase the device first. On a board that is
   new to you (new, second-hand, or one that ran other firmware), tick **Erase
   device**, so nothing of its old firmware or its last owner stays behind.
   Then click **Next**.
6. Click **Install**, and let the install finish. It takes a minute or two.

Both buttons are on the board's right edge: **BOOT** above the USB port, and
**PWR** below it. If the installer can't connect to the board, start it in
download mode and try again: switch it off (hold PWR until the screen goes
dark), then hold BOOT, tap PWR, and let go of BOOT.

A few seconds after the installer says the install is complete, the board
starts VocaKey by itself. If the screen stays dark, switch the board off
and on: hold PWR for six seconds, then tap it. Without a battery, unplugging the
cable and plugging it in again does the same.

## 2. Set it up

The first time it starts, VocaKey has no Wi-Fi to join. So it makes a Wi-Fi
hotspot of its own and shows how to join it:

![The setup screen: a QR code, the hotspot's name, VocaKey-5E1A, and its password](../web/src/lib/screen/frames/still-setup.webp)

1. Scan the QR code with your phone's camera to join the hotspot. Or join it
   by hand: its name and password are under the code. The name is `VocaKey-`
   and four characters. It belongs to this device and never changes. The
   password is new every time the device starts.
2. A setup page opens by itself. If it doesn't, open `http://192.168.4.1`, as
   the screen says.
3. Fill in the page:
   - **Wi-Fi:** pick your network from the list (or type its name), and
     enter its password.
   - **Transcription:** paste your **API key**. The defaults are for OpenAI. For
     another service, or a server of your own, change the endpoint and the
     model too ([custom endpoints](custom-endpoints.md)).
   - **Keyboard:** pick the layout your *computer* is set to. The two must
     match, or accented letters and symbols come out wrong.
4. Tap **Save and connect**. The device saves your settings and joins your
   Wi-Fi. When its screen says **Ready**, it's set up. If it isn't plugged
   into a computer, it says **Not ready** and **No computer connected** until
   you [connect it](#3-connect-it-to-your-computer).

**Your API key is stored unencrypted on the device.** Anyone who has the
device and a USB cable can read the key. Use a key made just for VocaKey, with a spending
limit if your provider offers one, and erase the device (**Erase stored
credentials** on the settings page) before it leaves your hands.
[Security](security.md) explains why.

## 3. Connect it to your computer

**Over USB:** plug it in. Your computer sees an ordinary keyboard, so there is
nothing to install.

**Over Bluetooth:** open your computer's Bluetooth settings and pair with
`VocaKey-` and its four characters, the same name as the hotspot. A computer
can pair:

- while nothing is paired yet;
- in the first three minutes after the device is switched on;
- for three minutes after you tap **Pair a computer** in Settings → Bluetooth.

Once a computer is paired, and while Bluetooth is on, VocaKey types over
Bluetooth only, even with a USB cable plugged in.

The line under **Ready** says where it types: **USB keyboard** or **Bluetooth
keyboard**.

Bluetooth is on by default, and until a computer is paired, anyone nearby can
pair with it. So pair yours straight away. If you only use USB, switch
Bluetooth off in Settings → Bluetooth.
[More on Bluetooth](security.md#bluetooth).

## 4. Talk

- **Talk:** hold the big button on the screen, or BOOT, and speak. Let go,
  and your words are typed where your cursor is. A recording can last two
  minutes. The ring around the button fills as you talk, and turns amber for
  the last 15 seconds.
- **Send:** once something is typed, the **Send** and **Undo** buttons beside
  the big button light up. Send presses Enter, or the Send key you picked in
  the settings. A tap of BOOT sends too. To say more before you send, hold
  BOOT again.
- **Undo:** Undo deletes what was just typed. Tap it again to delete the
  dictation before that, as far back as your last Send. A tap of PWR is Undo
  too.
- **Phrases:** save up to ten texts you use often on the settings page, under
  **Phrases**. On the device, the speech-bubble button next to Settings opens
  them. Tap one to type it and send it.
- **Switch off:** hold PWR for four seconds. A ring on the screen counts down.
  A short press of PWR switches it on again.

## 5. Change settings

**On the device:** the gear button, at the left under the big button, opens
Settings: Wi-Fi, Bluetooth, the keyboard layout, the Send key, Display, Sound,
Updates and About.

**From a browser:** the setup page is on your network too, behind a PIN. On
the device, open Settings → Wi-Fi to see the page's address and its six-digit
PIN. Open that address in a browser on the same network, and enter the PIN.
Your browser remembers it for next time. Five wrong PINs lock the page until
you open that Wi-Fi screen on the device again, and **New PIN** there gives you
a new one.

On your network the page isn't encrypted. To change your API key without
sending it across the network, tap **Setup hotspot** on that same screen and
change it from the setup page.

**Keep a copy:** **Export settings**, under **Settings file** on the page,
saves your settings to a file. It holds your Wi-Fi password and API key as
plain text, so keep it as safe as the key. **Import settings** fills the page
in from a file.

## 6. Update

New versions install from the same
[install page](https://vocakey.dev/#install), and your settings
stay: Wi-Fi, API key, PIN, phrases, preferences and the Bluetooth pairing.

1. Leave the device on, plugged into your computer.
2. Click **Install VocaKey**, pick VocaKey in the list, and click **Connect**.
3. The page asks the device to restart for the update. Tap **Restart** on its
   screen. (If it is set to update without asking, it restarts by itself.)
4. The first time, the page then asks you to pick it once more: click
   **Continue**, pick it, and click **Connect**. Your browser remembers it after
   that.
5. In the installer's window, click **Install VocaKey**.
6. When the installer asks whether to erase the device, leave **Erase device**
   unticked, and click **Next**. Ticking it erases everything, your settings
   included, for a fresh start.
7. Click **Install**. The device starts again with your settings. If the
   screen stays dark, switch it off and on as in [Install](#1-install-vocakey).

No question on its screen? Its firmware is older than the question. Start it in
download mode with the buttons instead, as in [Install](#1-install-vocakey):
switch it off (hold PWR until the screen goes dark), then hold BOOT, tap PWR,
and let go of BOOT. Then click **Install VocaKey**.

A copy of your settings is still worth keeping: **Export settings**, as above.
After an erase, the device starts with its setup screen, and **Import
settings** on the setup page fills everything in from the file. If your phone
can't open the file there, use **Paste a file's text instead**. The Bluetooth
pairing is never in the file: remove VocaKey from your computer's Bluetooth
settings and pair it again.

Building VocaKey yourself? `tools/flash.sh` updates it over the same cable and
keeps your settings. It asks the device first: tap **Restart** on its screen.
See [Flash](../README.md#flash) in the README.

## Where to go next

- [Custom endpoints](custom-endpoints.md): another speech service, or a
  server of your own.
- [Security](security.md): where your key is kept, and who could read it.
- [Hardware](hardware.md): the board, its pins, and how VocaKey drives it.
- [The README](../README.md): build the firmware yourself.
