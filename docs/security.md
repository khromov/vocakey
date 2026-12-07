# Security

Read this before you put a real API key on the device.

## The key is not protected at rest

The transcription API key is stored in **plaintext in NVS**, which lives in the
board's unencrypted SPI flash.

**Anyone with physical access to the board and a USB cable can read it:**

```sh
esptool --chip esp32s3 --port /dev/cu.usbmodem101 read-flash 0x9000 0x6000 nvs.bin
strings nvs.bin | grep sk-
```

That is not a bug. It is the consequence of a deliberate choice:

- ESP32-S3 flash encryption would protect the key, but it **burns eFuses
  irreversibly**. In Release mode it also stops plaintext reflashing, which is
  what the browser-based installer depends on, and it makes a bricked board
  unrecoverable.
- The alternative — a relay server holding the key, with the device carrying
  only a short-lived token — is the right answer for published firmware, and
  is on the roadmap. It is not the right answer for getting one device working
  on your desk this week.

### What follows from that

- **Treat the board as you would treat the key itself.** Do not lend it,
  leave it in a shared office, or sell it without erasing first.
- **Use "Erase stored credentials"** on the settings page before the board
  leaves your hands. It clears the whole NVS namespace (credentials, endpoint,
  settings PIN, phrases, the device's own preferences) and forgets every
  paired Bluetooth computer.
- **A settings file is the key too.** **Export settings** on the settings page
  writes the Wi-Fi password and the API key into the file as plain text (see
  [The settings file](#the-settings-file)). Keep it where you would keep the
  key, and delete it when you no longer need it.
- **Phrases are not secret either.** They are stored in plaintext beside the
  settings, the settings page hands them back to whoever may see the settings,
  and the device shows their start on screen. A phrase is typed and then sent,
  which is exactly how a password is entered: do not keep one as a phrase.
- **Never distribute a firmware binary built from a tree containing
  `main/secrets.h`.** That file is gitignored, and `config_store.c` only reads
  it to seed NVS on a development build, but a binary built with it has your
  credentials compiled in.
- **Scope the key.** Create a provider key used only by this device, with a
  spend limit where the provider supports one, so a leak is bounded and
  revocable. A local endpoint may not need a key at all.

## The setup portal

When the device has no stored SSID, or when you ask for it (Settings → Wi-Fi →
Setup hotspot), it raises a Wi-Fi access point and serves a form. Your Wi-Fi
password, endpoint, and API key cross that link.

- The AP is **WPA2-PSK**, not open. The passphrase is **regenerated from the
  hardware RNG on every boot** and shown only on the device's screen. It is
  never stored and never reused.
- The form itself is served over **plain HTTP**, not HTTPS. A self-signed
  certificate on `192.168.4.1` produces a browser warning that trains users to
  click through warnings, which is worse than the thing it prevents. The WPA2
  link is the confidentiality boundary.
- At most **two clients** may associate.
- Reopening setup prefills the form from the stored configuration (`GET
  /config`): SSID, endpoint, model, language, whether any certificate is
  accepted, keyboard layout, Send key, orientation, phrases, firmware version,
  **the API key and the Wi-Fi password**, the device's name (`VocaKey-XXXX`)
  and the preferences set on the device itself (brightness, dimming, the
  tones' volume, the Bluetooth switch), and the state of the Bluetooth
  keyboard (switched on, a computer paired, connected). The page shows both
  secrets, so they can be checked and copied: the owner's choice. Whoever may
  open the page could in any case point the endpoint at a server of their own
  and receive the key with the next dictation. Emptying a field deletes what
  it held (the password: for the stored network, which is then open). On the
  hotspot the hotspot's password is the only gate; on your own network the
  same settings need the PIN (below).

### What the portal parses

Everything the portal reads is untrusted input from whatever joined the AP (or,
on your network, whatever loaded the page), so the parsers are pure functions in
`components/core/`, tested on the host rather than trusted on the device:

| Code | Test | Guards against |
|---|---|---|
| `core/formdec.c` | `test_formdec.c` (97 checks) | buffer overflow; truncated `%` escapes reading past the body; a NUL (`%00`) cutting a stored value short; `pass` matching `password` and swapping two credentials; a number with a sign, a space or more digits than it may have (`form_get_uint`, the device's own preferences) |
| `core/dnsreply.c` | `test_dnsreply.c` (8639 checks, incl. 4096 fuzz cases) | out-of-bounds writes; DNS compression-pointer loops; label lengths that run off the packet |
| `core/bonds.c` | `test_bonds.c` (13,065 checks, and 300,000 random lines) | a settings file's Bluetooth pairings: a line cut short or too long, any byte changed, a key where its flag says there is none, an address that is no identity, a subscription to handle 0 or twice |

`form_get()` **refuses to truncate**. An over-long value is rejected with a 400
rather than silently clipped into a credential that then fails to authenticate
for reasons nobody can see.

## The settings page on your network

Once the device has joined your Wi-Fi, the same page is served at its address,
over plain HTTP, to anything on the network. Without the PIN, a visitor gets
the page itself, which is the same for every device and holds no settings, and
a step that asks for the PIN. **Seeing the settings, saving and erasing all
need a six-digit PIN** that only the device shows, under Settings → Wi-Fi.

- The page sends the PIN to `POST /unlock`, which answers with the settings
  above, the API key and Wi-Fi password included (403 for a wrong PIN).
  `GET /config`, which serves them on the setup hotspot, answers 403 on your
  network. The PIN travels in a request body, never in a URL, and no answer
  may be cached.
- The PIN step in the page is a convenience, not the protection: `/save`,
  `/erase`, `/bt` and `/bonds` check the PIN themselves on every request.
- `POST /bt` is the device's Bluetooth screen, from the page: the switch,
  **Pair a computer**, **Forget computer**, and what the link is doing. With
  the PIN, then, someone on your network can open the three-minute pairing
  window. They still have to be in radio range to pair, and could already
  point your dictations at a server of their choosing; it is the same trust.
  While the page waits for a computer to pair it asks the device again every
  three seconds, PIN included; a refused PIN stops that at once, so a replaced
  PIN costs one of the five tries here too.
- The PIN is drawn from the hardware RNG and kept in NVS, so it survives
  restarts. **New PIN** on the same screen replaces it; erasing the device
  removes it.
- Five wrong PINs, counted together across `/unlock`, `/save`, `/erase`,
  `/bt` and `/bonds`, lock all five until someone opens that Wi-Fi screen on the device again,
  which bounds guessing at five tries per visit to the device. A right PIN does
  not reset the count.
- The browser keeps the PIN in its local storage for the device's address, so
  the next visit goes straight in. A remembered PIN that has since been
  replaced costs one of the five tries, and the page then forgets it. **Forget
  the PIN on this browser**, at the bottom of the page, removes it: use it on a
  shared computer.
- The page is plain HTTP. On the LAN, the PIN and anything typed into the form
  (a new Wi-Fi password, a new API key) cross the network unencrypted. Change
  the key from the setup hotspot (Settings → Wi-Fi → **Setup hotspot**) if you
  do not trust the other devices on your network. So do the device's answers,
  the settings file's included: an export with **Include the Bluetooth
  pairing** receives the pairing keys over the LAN in the clear (`/bonds`), and
  an import sends them back in the save. Whoever can read that traffic then
  holds what the file holds, and can pose as the keyboard to the paired
  computer. Export and import the pairings from the setup hotspot if you do
  not trust the other devices on your network.

## The settings file

**Export settings** on the settings page saves what the device has stored to a
JSON file: the Wi-Fi network and **its password**, the endpoint, model and
**API key**, the layout, the Send key, the phrases, "Update firmware without
asking", and the preferences set on the device itself. Everything in it is
plain text. The page builds the file itself, from the same answer that fills
the form (`/config` on the hotspot, `/unlock` with the PIN on your network), so
whoever may export could already read every value on the page: the export
gives no one anything new. What it changes is where the secrets end up: in a
downloads folder, a backup, a synced drive. So the page asks first, in a
dialog of its own that says the file holds the Wi-Fi password and the API key,
and saves nothing until OK. The settings PIN is never in the file.

**Import settings** reads a file into the form, and nothing more: the device
changes only on **Save**, through the same `/save` as anything typed, with the
same PIN check on your network and the same checks of every field. A file is
untrusted input (anyone can write one), so the page refuses a file that is not
one, is of a version it does not know, or has a value of the wrong type, too
long for the device, or out of range. It shows every value as text, never as
markup. The device's own preferences, which the page has no fields for, go
with that save as five whole numbers; the device refuses the save if any is
not a plain number in its range (`form_get_uint`, `core/formdec.c`), and
applies them only once nothing is being dictated.

A file can carry another endpoint (where your recordings, and the API key with
each of them, would then go) and can switch on "Update firmware without
asking". The page says so when an import changes either, before you save. Only
import a file you made, or one whose source you trust as you would trust
someone typing into the page.

### Bluetooth pairings in the file

The export's dialog has a box, **Include the Bluetooth pairing**, off each
time it opens. Ticked, the page asks the device for its pairings
(`POST /bonds`, behind the PIN on your network) and the file holds, for each
paired computer, the keys the two exchanged when it paired: the long-term key
(LTK) that encrypts every link between them, both identity resolving keys
(IRKs), and which characteristics the computer subscribed to. Also the
device's own Bluetooth address, which computers know the keyboard by.

**Whoever has a file with the pairing can pose as this keyboard to that
computer, and type into it**, from any Bluetooth LE device in range, without
the keyboard, for as long as the computer keeps the pairing. That is more than
the Wi-Fi password and the key give, so it is the person's choice each time,
and the dialog says so beside the box. The way to undo it is to remove the
keyboard on the computer (Bluetooth settings, Forget or Remove) and pair it
again: the new keys are not in the file.

Who can export them could already do much the same: the hotspot's password is
on the device's screen, and the PIN is on its Wi-Fi screen, so an exporter has
had the device in hand, and the device is itself a keyboard paired with that
computer. What the file adds is doing it later, and without the device.

**Importing restores a pairing without the pairing window.** The window
(above) is the gate for a new computer; a pairing written from a file does not
pass through it, and once written the computer reconnects and is typed into as
if it had never been forgotten. The device writes pairings only:

- onto the device they were made with: the file records the device's
  Bluetooth address, and the device compares it with its own before it writes
  anything. A computer knows its keyboard by that address, so pairings from
  another device would be of no use, and are left out (the page says so; the
  rest of the file is imported);
- for a computer it has no pairing with: one it is paired with keeps the
  pairing it has, which is newer than the file's;
- where there is room: none is ever removed to make some.

**A pairing line is not signed.** Nothing ties it to a pairing this device
really made: the address it is checked against is the one the device
advertises, and `/config` and `/unlock` send it. So whoever can save settings
(with the PIN on your network, or on the hotspot) can write a line for a
computer of their own, with keys they chose, and that computer can then
connect and receive dictations, without the pairing window and without being
in radio range when they save. Their computer must still be in range later to
connect, and it takes the one connection slot, so your own computer cannot
connect meanwhile. That is no more than the same person can do already: open
the pairing window from the page and pair (in range), or point your
dictations at a server of their choosing. The trust needed to import does not
move, but the import is a second way in besides the window, and it is written
down here for that reason.

The pairings travel in a save as `btid` (the address) and `bond0`, `bond1`,
... (one line each, `core/bonds.h`), and the device reads them as strictly as
the rest: one exact grammar, every length fixed, then every value checked as a
pairing must be (`bond_from_text`, `test_bonds.c`: every line cut short, every
byte of a line changed to each of the 256 values, 300,000 random lines). A
line that is not a pairing refuses the save. They are written through the
Bluetooth stack's own store functions on its own task, as a pairing is, and
only once nothing is being dictated.

## Bluetooth

With Bluetooth switched on, a paired computer receives every dictation, so
pairing is gated. A new computer can pair only while nothing is paired yet,
in the first three minutes after power-on, or for three minutes after **Pair a
computer** in the device's Bluetooth settings or on its settings page (behind
the PIN there, on your network). Outside that window the board is
not discoverable, and a computer that tries anyway is dropped. **Forget
computer** on the same screen (tap it twice) deletes every pairing; so does
erasing the device. The switch on that screen turns Bluetooth off altogether:
the board stops advertising, drops the connection and types over USB. The one
way past the window is a pairing written from a settings file, which takes the
same trust as a save: the PIN on your network, or the hotspot (see
[Bluetooth pairings in the file](#bluetooth-pairings-in-the-file)).

**Bluetooth is on by default, and a device with nothing paired can be paired
by anyone in radio range.** Pairing is "Just Works": the board has no way to
ask for a confirmation, so the window above is the only gate, and while
nothing is paired the window does not close. That is the state of a new
device, and of one that has just been erased. Whoever pairs first becomes the
keyboard's host: from then on every dictation is typed into their computer,
over Bluetooth and nowhere else, even with a USB cable plugged into yours. The
same holds for a device updated from firmware that preferred USB: if it has a
pairing, it now types over Bluetooth.

This is a known, accepted trade-off: Bluetooth works out of the box, with no
switch to find first. What it asks of you:

- **If you type over USB only, switch Bluetooth off** (Settings → Bluetooth).
  Nothing can pair with it then.
- **If you use Bluetooth, pair your own computer straight away** after setup
  or an erase. Once it is paired the window shuts.
- **Pair the device you mean to.** The computer lists it as `VocaKey-XXXX`,
  the name its Bluetooth screen shows under the title (its setup hotspot's
  too): with two in range, the name tells them apart. It comes from the Wi-Fi
  MAC address, and says no more than the fixed Bluetooth address the board
  already advertises from.
- **Check what is paired if typing goes missing.** The Bluetooth screen says
  "Connected" or "Not connected" when a computer is paired, and the main
  screen says where typing goes ("USB keyboard" / "Bluetooth keyboard"). A
  pairing you did not make is removed with **Forget computer**; then pair
  again, or switch Bluetooth off.

## What is not logged

The API key is never written to the log. `config_mask_key()` renders it as
`sk-proj-…4a9f` for the status line and for `ESP_LOGI`. Serial console output
is readable by anyone with the board, so this matters.

The setup AP's own passphrase is logged by bring-up builds only, whose console
is the developer's. A shipping build's console is the computer the keyboard is
plugged into, and the passphrase would let it join the hotspot, where the
settings page asks for no PIN: it would have the settings, and could switch on
"Update firmware without asking" (below). Whoever is at the device sees the
passphrase on its screen, in words and in the QR code.

The console takes one line of input on the shipping build, and nothing else:
`vocakey update`, the request to restart into the ROM bootloader so that a
computer can flash the device (`tools/flash.sh`). The device does not act on it.
It asks on its screen, and only a tap on **Restart** restarts it; **Not now**
(or the bottom hardware button), or half a minute without an answer, and
nothing happens. Restart is a tap and never a hardware button: upright, the
top button is BOOT, the Send and dictation key that is pressed without
looking, and the computer chooses when the question is up (it reads the log,
and may ask again and again). For the same reason the "Without asking"
switch on the device takes a tap, not a button. A computer that could
restart its keyboard into the bootloader by itself could flash it with firmware
of its own: one that types commands into the next computer it is plugged into,
or reads the stored key and Wi-Fi password. So a person at the device decides,
each time. Anything else written to the console is read and dropped
(`core/updreq.h` matches the line a byte at a time and keeps no buffer, only
how far the current line has matched, so no input can overrun it; the host
tests feed it every byte value and lines of thousands of bytes).
The exception is the first second or two after the device is switched on.
Until the keyboard starts (the last step of boot), the USB port is the chip's
own USB-Serial-JTAG controller, and a computer can reset the chip into its
bootloader through it, as esptool does with a bring-up build, with no tap.
That is how the ESP32-S3 is made, not something this firmware does; only
burning an eFuse would close it, and that would also close the way
`tools/flash.sh` flashes. After a restart the keyboard holds the port, so the
window is at power-on: switch the device on while it is plugged into a
computer you trust, or not plugged in.

**Update firmware without asking** (Settings → Updates on the device, or
Advanced options on the settings page; off by default) takes that question
away: the device restarts into its bootloader as soon as a computer asks. Then
any computer it is plugged into can flash it, unseen, with firmware of its own.
Turn it on only for a device that is only ever plugged into computers you
trust, and turn it off before you plug it in anywhere else. Whether to ask is
read from the stored settings when the request arrives, so switching it off
takes effect at once. The settings page sends it only when it was changed on
that page, so a page opened before it was switched off on the device does not
switch it on again with its next save. "Erase stored credentials" turns it off
with the rest.

The display engine has commands for taps, swipes and screenshots, and they only
work on a bring-up build (`sdkconfig.bringup`), whose console is the
USB-Serial-JTAG port. On the shipping build the console is a CDC interface of
the keyboard itself, and any computer it is plugged into could otherwise drive
the screen and take screenshots of it, the settings PIN included.

The POST body is zeroed with `memset` immediately after parsing, since it holds
both the Wi-Fi password and the key in plaintext.

## Threat model, stated plainly

| Attacker | Outcome |
|---|---|
| On your Wi-Fi network | Sees a page asking for the PIN, and nothing else. Without the PIN from the device's screen, cannot read the settings (network name, endpoint, model, layout), change anything, or touch Bluetooth, and gets five guesses per visit to the device. With the PIN, can read the API key (as they could capture it anyway, by pointing the endpoint at their own server) and the Wi-Fi password, and can write a Bluetooth pairing for a computer of their own with a settings file (see Bluetooth pairings in the file). Can see what a save sends, PIN included, since the page is plain HTTP. |
| Near the device during setup | Must break WPA2 with a random per-boot passphrase they cannot see. |
| In Bluetooth range of a device with nothing paired (new, or just erased) and Bluetooth on | **Can pair, and then receives every dictation** instead of your computer, until you forget the pairing. Cannot once a computer is paired, except in the three minutes after power-on or after **Pair a computer**. See Bluetooth above. |
| The computer the device is plugged into (or software on it) | Can read the log. Can ask the device to restart into its bootloader, to be flashed: once the device is up, it restarts only if someone at the device taps **Restart**. **In the second or two after the device is switched on, can reset it into its bootloader without asking** (the chip's own USB port, above). **With "Update firmware without asking" on, can flash it at any time.** Flashed, it can make it type anything into the next computer, or read the stored key and Wi-Fi password. Cannot drive the screen or read it. |
| Holding the device for 60 seconds with a USB cable | **Has your API key and endpoint.** |
| Holding a settings file you exported | **Has your Wi-Fi password and API key.** With the Bluetooth pairing in it, **can also pose as the keyboard to the paired computer and type into it**, until that computer forgets the pairing. |
| Holding the device, flash encryption enabled | Does not have the key. Not implemented; see above. |

## If a key leaks

Revoke it with the provider. Then erase the device via the settings page and
provision a new key. The Wi-Fi password is the other sensitive value worth
rotating.
