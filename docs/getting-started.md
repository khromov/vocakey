# Getting started

VocaKey is a keyboard you talk to. Hold the button, speak, and let go. Your
words are typed on your computer, where the cursor is.

This guide takes you from a new board to your first dictation.

## What you need

- **The board.** Waveshare's
  [ESP32-S3-Touch-AMOLED-1.8](https://www.waveshare.com/esp32-s3-touch-amoled-1.8.htm?&aff_id=202794)
  (affiliate link), about $30. Waveshare sells only the **V2** now, and that
  is the one VocaKey runs on. An older V1 had the same name: if you buy
  second-hand, [Hardware](boards.md) says how to tell them apart.
- **A USB-C cable that carries data.** Some cables only charge.
- **A computer with the Chrome or Edge browser.** You install VocaKey from
  it.
- **A phone**, or anything else with Wi-Fi. You set VocaKey up from it.
- **An API key from OpenAI.** VocaKey sends each recording to a speech service
  on the internet, which turns it into text. An API key is a long code that
  works as a password: it lets VocaKey use the service on your account. You
  make one at
  [platform.openai.com/api-keys](https://platform.openai.com/api-keys), and
  OpenAI charges for what you use. Another service, or one you run at home,
  works too: see [Custom endpoints](custom-endpoints.md).

## 1. Install VocaKey

The board has two buttons on its right edge: **BOOT** above the USB port, and
**PWR** below it. You only need them here if something goes wrong.

1. Plug the board into your computer.
2. On the computer, open the [install page](https://vocakey.dev/#install) in
   Chrome or Edge.
3. Click **Install VocaKey**.
4. The browser shows a list. Pick the board in it, and click **Connect**.
5. A window opens. Click **Install VocaKey** in it.
6. It asks whether to erase the device. Tick the **Erase device** box: this
   clears whatever the board had on it before. Then click **Next**.
7. Click **Install**, and wait a minute or two.

When the installer says the install is complete, wait a few seconds. The
board starts VocaKey by itself.

**If something goes wrong**

- **The board is not in the list, or the installer can't connect to it.**
  Check the cable first: some only charge. Then hold PWR until the screen goes
  dark. Hold BOOT, tap PWR, and let go of BOOT. The screen stays dark, and the
  board waits for an install. Start again from step 3.
- **The screen stays dark after the install.** Hold PWR for six seconds, to
  switch the board off. Then tap PWR, to switch it on. If you bought the board
  without a battery, you can unplug the cable and plug it in again instead.

## 2. Set it up

VocaKey needs to know your Wi-Fi and your API key. You tell it from your
phone.

The first time it starts, VocaKey makes a small Wi-Fi network of its own (a
hotspot), and shows how to join it:

![The setup screen: a QR code, the hotspot's name, VocaKey-5E1A, and its password](../web/src/lib/screen/frames/still-setup.webp)

1. Point your phone's camera at the QR code, and join the hotspot it offers.
   You can also join it by hand: its name and password are under the code. The
   name is `VocaKey-` and four letters or digits.
2. A setup page opens on your phone. If it doesn't, open `http://192.168.4.1`
   in the phone's browser.
3. Under **Wi-Fi**, pick your network from the list, or type its name. Then
   enter its password.
4. Under **Transcription**, paste your **API key**.
5. Under **Keyboard**, pick the layout your computer is set to. That is its
   keyboard language: English (US), Deutsch and so on. You find it in your
   computer's keyboard settings. If the two don't match, some letters and
   symbols come out wrong.
6. Tap **Save and connect**.

VocaKey saves your settings and joins your Wi-Fi. When its screen says
**Ready**, it is set up. If it says **Not ready** and **No computer
connected**, that is fine: connecting it is the next step.

VocaKey keeps your Wi-Fi password and your API key. Keep that in mind if you
lose it or give it away: [Security](what-is-saved.md) says what to do then.

**If something goes wrong**

- **Your Wi-Fi network is not in the list.** VocaKey can only join 2.4 GHz
  Wi-Fi. Almost every router has it, sometimes under a second network name.
- **The screen says Not ready and Wi-Fi not connected.** VocaKey could not
  join your Wi-Fi. Check the network and its password: on VocaKey, tap the
  gear button, then Wi-Fi, then **Setup hotspot**. The setup screen comes
  back, and you can do the steps again.

## 3. Connect it to your computer

Your computer sees VocaKey as an ordinary keyboard. There is nothing to
install.

**With the cable:** plug VocaKey into your computer. That is all.

**Over Bluetooth:** open your computer's Bluetooth settings, pick `VocaKey-`
and its four letters or digits, and connect. This is called pairing. You do it
once: after that, the two find each other by themselves. The name is the same
as the hotspot's. VocaKey also shows it on its Bluetooth screen: tap the gear
button, then Bluetooth.

Under **Ready**, the screen says how VocaKey types: **USB keyboard** or
**Bluetooth keyboard**.

Good to know:

- Once a computer is paired over Bluetooth, VocaKey types over Bluetooth only,
  even with the cable plugged in. To type over the cable again, switch
  Bluetooth off on that Bluetooth screen.
- To pair another computer later, tap **Pair a computer** on the same screen.
  You then have three minutes to pair it.
- If you only use the cable, switch Bluetooth off. Until a computer is paired,
  any computer nearby can pair with VocaKey.

## 4. Talk

This is VocaKey's main screen:

![The main screen: Ready and USB keyboard at the top, the big button in the middle with Undo on its left and Send on its right, and the Settings and Phrases buttons below](../web/src/lib/screen/frames/still-usb.webp)

1. On your computer, click where the words should go.
2. Hold the big button in the middle, and speak.
3. When you are done, let go. A moment later, your words are typed.

The two buttons on the board's side work too:

| | On the screen | On the side |
|---|---|---|
| **Talk** | Hold the big button | Hold BOOT |
| **Send** | Tap the paper plane, on the right | Tap BOOT |
| **Undo** | Tap the round arrow, on the left | Tap PWR |
| **Switch off** | | Hold PWR for four seconds |
| **Switch on** | | Press PWR |

- **Talk:** you can talk for two minutes at a time. The ring around the button
  fills as you talk, and turns amber for the last 15 seconds. At two minutes,
  VocaKey stops and types what you said.
- **Send** presses Enter for you, or the Send key you picked in the settings.
  To say more before you send, hold the button and talk again.
- **Undo** deletes what was just typed. Tap it again to delete what was typed
  before that, as far back as your last Send.
- Send and Undo light up once something is typed.
- **Phrases** are texts you use often. You save up to ten on the settings
  page, under **Phrases**. On VocaKey, tap the speech-bubble button, then tap
  a phrase. VocaKey types it and sends it.

## 5. Change settings

**On VocaKey:** tap the gear button, at the left under the big button. It
opens Settings: Wi-Fi, Bluetooth, Transcription (which speech service to use,
if you saved more than one), Keyboard, Send key, Display, Battery saver, Sound,
Updates and About.

**From a browser:** the setup page is on your Wi-Fi too.

1. On VocaKey, tap the gear button, then Wi-Fi. The screen shows the page's
   address and a six-digit PIN.
2. On a phone or computer on the same Wi-Fi, open that address in a browser.
3. Enter the PIN. Your browser remembers it for next time.
4. Change what you want, and tap **Save**.

If the page doesn't open while VocaKey's screen is off, tap the screen to wake
it, then load the page again. This can happen when Battery saver is on.

After five wrong PINs, the page locks. To unlock it, open that Wi-Fi screen on
VocaKey again. **New PIN** on that screen gives you a new PIN.

**Keep a copy:** on the settings page, under **Settings file**, **Export
settings** saves your settings to a file. The file holds your Wi-Fi password
and your API key, so keep it somewhere safe. **Import settings** fills the
page in from a file. Then save.

## 6. Update

New versions install from the same
[install page](https://vocakey.dev/#install). Your settings stay.

1. Leave VocaKey switched on, and plug it into your computer.
2. Open the install page, and click **Install VocaKey**.
3. Pick VocaKey in the list, and click **Connect**.
4. VocaKey asks on its screen whether to restart. Tap **Restart**.
5. The first time you update from a browser, the page asks you to pick VocaKey
   once more. Click **Continue**, pick it, and click **Connect**.
6. A window opens. Click **Install VocaKey** in it.
7. It asks whether to erase the device. Leave the **Erase device** box
   unticked, and click **Next**. Ticking it erases all your settings.
8. Click **Install**, and wait. VocaKey starts again with your settings.

**If something goes wrong**

- **VocaKey doesn't ask to restart.** Its version is too old to ask. Use the
  buttons instead: hold PWR until the screen goes dark, then hold BOOT, tap
  PWR, and let go of BOOT. Then click **Install VocaKey** again.
- **The screen stays dark after the update.** Switch VocaKey off and on, as in
  [Install](#1-install-vocakey).

**Starting fresh:** after an erase, VocaKey shows its setup screen again, as
in [Set it up](#2-set-it-up). If you kept a settings file, **Import settings**
on the setup page fills everything in. If your phone can't open the file
there, use **Paste a file's text instead**. Bluetooth is not in the file:
remove VocaKey from your computer's Bluetooth settings, and pair it again.

## Where to go next

- [Custom endpoints](custom-endpoints.md): another speech service, or one you
  run at home.
- [Security](what-is-saved.md): what VocaKey saves, and what to do if you lose
  it.
- [Hardware](boards.md): the board VocaKey runs on.
- [The README](../README.md): for developers.
