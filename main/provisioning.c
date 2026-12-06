#include "provisioning.h"

#include <stdlib.h>
#include <string.h>

#include "app_sm.h"
#include "config_store.h"
#include "core/dnsreply.h"
#include "core/formdec.h"
#include "core/jsonesc.h"
#include "core/keymap.h"
#include "core/phrases.h"
#include "ble_kbd.h"
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include <stdbool.h>
#include "esp_wifi.h"
#include "net_wifi.h"
#include "ui.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

static const char *TAG = "prov";

#define AP_CHANNEL 1
#define AP_MAX_CONN 2
#define AP_IP "192.168.4.1"
#define DNS_PORT 53
/* Every form value may expand to %XX. The endpoint and provider key are the
 * largest of the settings, so leave enough room to reject overlong values
 * cleanly; then the phrases: each "&phN=", and their space as %XX, twice over
 * for what the device tidies away (doubled spaces, the ends), so that phrases
 * a little over their space are refused as that, with how far over, and not
 * as a body too large. 26 KB in all, taken from PSRAM only while a save is
 * read (post_save). */
#define MAX_BODY_SETTINGS 2300
#define MAX_BODY (MAX_BODY_SETTINGS + PHRASES_MAX * 6 + 3 * 2 * PHRASES_BYTES_MAX)

static httpd_handle_t s_httpd;

/* What the setup screen shows, kept for a second ACT_PROV_START and for an
 * erase, which puts the screen up again without its Back button. */
static prov_info_t s_info;

/* Portal lifecycle, shared between provisioning_start and provisioning_stop so
 * the AP->STA switch can happen in place (no reboot -- see provisioning_stop). */
static bool          s_started;    /* the portal is up */
/* The same server, run on the home network once the device has joined it: the
 * settings page. Saving there needs the PIN shown on the device's Wi-Fi screen,
 * because anyone on the LAN can reach the page. */
static bool          s_lan;
static esp_netif_t  *s_ap_netif;   /* the SoftAP netif, destroyed on stop */
static volatile bool s_dns_stop;   /* asks the dns task to close and exit */

/* ------------------------------------------------------------------ page */

/* The page starts with its mode on the <html> tag, sent ahead of PAGE_FORM, so
 * the stylesheet picks the view before anything paints: the settings on the
 * setup hotspot, the PIN step first on the home network.
 *
 * PAGE_FORM is generated: its source is tools/portal/form.html, and
 * tools/portal_page.py writes it here. Edit the HTML, not the literal. */
static const char PAGE_TOP_AP[]  = "<!doctype html><html lang=en class=ap>";
static const char PAGE_TOP_LAN[] = "<!doctype html><html lang=en class=lan>";

static const char PAGE_FORM[] =
    "<meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<meta name=color-scheme content=dark>"
    "<title>VocaKey setup</title>"
    /* The device's own look (main/ui/ui.cpp): black, warm white text, grey
     * #2E3034 cards that are fully round pills, one emerald accent, amber for
     * warnings, the settings list's disc colours. A system face, rounded where
     * the platform has one: the phone on the setup hotspot has no internet to
     * fetch a font from. No flex gap and no :focus-within: old captive-portal
     * web views lack them. */
    "<style>"
    "*{box-sizing:border-box}"
    "body{margin:0;padding:32px 16px 48px;background:#000;color:#FFF8EE;-webkit-text-size-adjust:100%;"
    "font:500 16px/1.45 ui-rounded,'SF Pro Rounded','Google Sans Flex','Google Sans',Nunito,system-ui,"
    "-apple-system,'Segoe UI',Roboto,sans-serif}"
    "main{display:block;max-width:440px;margin:0 auto}"
    /* class=ap or class=lan arrives on <html> from the server; the script adds
     * chk while it tries a remembered PIN and in once the device has accepted
     * one. */
    "[hidden],.ap .l,.lan .a,.ap #gate,.in #gate,.lan:not(.in) #set,.c2,.chk .c1,"
    ".chk #gf,.chk #gate .n{display:none!important}"
    ".chk .c2{display:inline!important}"
    "h1{margin:0;font-size:30px;line-height:1.2}"
    "h1,.sub,.err,.n{text-align:center}"
    ".sub,.h,.n,.f label,.sm span,.lk{color:#9E9E9E}"
    ".sub{margin:8px 0 0}"
    "h2{display:flex;align-items:center;margin:36px 0 12px;font-size:20px}"
    ".d{flex:none;width:40px;height:40px;margin-right:12px;padding:9px;border-radius:50%}"
    "svg{display:block;width:22px;height:22px;fill:none;stroke:#1B1B1F;stroke-width:2.2;"
    "stroke-linecap:round}"
    ".k{fill:#1B1B1F;stroke:none}"
    "input,select,button{font:inherit;color:inherit}"
    /* A field is a pill with its name inside: small at the top once it holds
     * something, or centred like the device's own one-line pills while it is
     * empty. Where :placeholder-shown is missing the name just stays at the top. */
    ".f{position:relative;margin-top:8px}"
    ".f label{position:absolute;left:24px;top:11px;font-size:13px;font-weight:600;"
    "pointer-events:none;transition:.15s}"
    ".f input:not(:focus):placeholder-shown+label{top:20px;font-size:17px;color:#FFF8EE}"
    ".f input:not(:focus)::placeholder{color:transparent}"
    "::placeholder{color:#8E9099}"
    ".f input,.f select,.sm,.o{display:block;width:100%;min-height:64px;margin:0;border:0;"
    "border-radius:32px;background:#2E3034;font-size:17px;-webkit-appearance:none;appearance:none}"
    ".f input,.f select{padding:28px 24px 9px;outline:0}"
    ".f select{padding-right:52px;color:#34D399;font-weight:600}"
    ".f input:focus,.f select:focus{box-shadow:inset 0 0 0 2px #34D399}"
    ".w input{padding-right:96px}"
    /* A field that holds something other than its default is marked ch, which
     * shows its reset button (an emerald arrow inside, on the right) and makes
     * room for it. */
    ".ch input{padding-right:64px}"
    ".rb{display:none;position:absolute;right:10px;top:10px;width:44px;height:44px;padding:11px;"
    "border:0;border-radius:22px;background:none}"
    ".ch .rb{display:block}"
    ".rb svg{stroke:#34D399}"
    /* A phrase's own button removes it: the same place and size, an x in grey. */
    ".rx svg{stroke:#C4C7C5}"
    /* A switch that does nothing for now (the certificate one, without an
     * https:// endpoint). */
    ".o.off{color:#66706A}"
    ".o input:disabled{opacity:.4}"
    ".s:after,.sm:after{content:'';position:absolute;right:28px;top:25px;width:8px;height:8px;"
    "border:solid #34D399;border-width:0 2.5px 2.5px 0;transform:rotate(45deg);pointer-events:none}"
    ".t{position:absolute;right:10px;top:10px;height:44px;min-width:64px;padding:0 14px;border:0;"
    "border-radius:22px;background:none;color:#34D399;font-weight:700;line-height:44px;"
    "text-align:center}"
    "#nb select{position:absolute;left:0;top:0;width:100%;height:100%;opacity:0}"
    "#nb:focus-within{outline:2px solid #34D399}"
    ".h{margin:6px 24px 0;font-size:14px}"
    ".h:empty,.err:empty{display:none}"
    "code{font-size:13px;color:#FFF8EE}"
    ".sm{position:relative;margin-top:8px;padding:11px 56px 11px 24px;list-style:none}"
    ".sm::-webkit-details-marker{display:none}"
    ".sm b{display:block;font-weight:600}"
    ".sm span{display:block;overflow:hidden;font-size:14px;white-space:nowrap;text-overflow:ellipsis}"
    "[open]>.sm:after{top:30px;transform:rotate(-135deg)}"
    /* A switch, as on the device: grey and off, or emerald with a dark knob. */
    ".o{display:flex;align-items:center;justify-content:space-between;margin-top:8px;"
    "padding:0 12px 0 24px;font-weight:600}"
    ".o input{flex:none;position:relative;width:52px;height:32px;margin-left:12px;border-radius:16px;"
    "background:#45474D;-webkit-appearance:none;appearance:none;outline:0}"
    ".o input:before{content:'';position:absolute;left:6px;top:6px;width:20px;height:20px;"
    "border-radius:50%;background:#8E9099;transition:.15s}"
    ".o input:focus{box-shadow:0 0 0 2px #000,0 0 0 4px #34D399}"
    ".o input:checked{background:#34D399}"
    ".o input:checked:before{background:#064E3B;transform:translateX(20px)}"
    ".b{display:block;width:100%;height:56px;margin-top:28px;border:0;border-radius:28px;"
    "background:#34D399;color:#022C22;font-size:18px;font-weight:700}"
    ".b:disabled{opacity:.6}"
    ".x{margin-top:40px;background:none;color:#FF5449;box-shadow:inset 0 0 0 2px #45474D}"
    ".x.warn{color:#FFB95C;box-shadow:inset 0 0 0 2px #FFB95C}"
    /* The device's own grey pills, for what acts at once rather than on Save. */
    ".q{margin-top:8px;background:#2E3034;color:#FFF8EE}"
    ".q.warn{color:#FFB95C}"
    "button:focus,summary:focus{outline:2px solid #34D399;outline-offset:2px}"
    "button:focus:not(:focus-visible),summary:focus:not(:focus-visible){outline:0}"
    ".err{margin:16px 0 0;color:#FFB95C;font-weight:600}"
    ".n{margin:20px 8px 0;font-size:13px}"
    "#gate .n{margin-top:28px;font-size:15px}"
    ".lk{display:block;min-height:44px;margin:8px auto 0;border:0;background:none;font-size:14px;"
    "text-decoration:underline}"
    /* The PIN: one real input, laid transparently over six boxes it draws into.
     * Paste, the keyboard's one-time-code suggestion and backspace all work as
     * in any text field. */
    ".pin{position:relative;max-width:336px;margin:32px auto 0}"
    "#bx{display:flex;justify-content:center}"
    "#bx i{flex:1;max-width:48px;height:64px;margin:0 4px;border-radius:24px;background:#2E3034;"
    "color:#34D399;font-size:30px;font-style:normal;font-weight:700;line-height:64px;text-align:center}"
    "#bx .on{box-shadow:inset 0 0 0 2px #34D399}"
    ".e #bx i{box-shadow:inset 0 0 0 2px #FFB95C}"
    "#pi{position:absolute;left:0;top:0;width:100%;height:100%;border:0;background:none;"
    "color:transparent;caret-color:transparent;font-size:16px;outline:0}"
    "#pi::selection{background:none}"
    /* The device's own Settings button, as it looks on the main screen: a pill
     * with a gear. */
    ".wb{display:inline-block;width:52px;height:26px;margin:0 2px;border-radius:13px;"
    "background:#373C39;vertical-align:middle;text-align:center;line-height:0}"
    ".wb svg{display:inline;width:16px;height:16px;margin-top:5px;stroke:#FFF8EE;stroke-width:2.8}"
    /* How much of their shared space the phrases use: a thin bar under the
     * title, emerald, red past the end. */
    ".ub{height:8px;margin:0 24px 6px;border-radius:4px;background:#2E3034;overflow:hidden}"
    ".ub i{display:block;height:100%;width:0;border-radius:4px;background:#34D399;transition:width .15s}"
    ".ub.over i{background:#FF5449}"
    ".h.warn{color:#FFB95C}"
    "@media(min-width:600px){body{padding-top:72px}}"
    "</style>"
    "<main>"
    "<h1>VocaKey <span class=a>setup</span><span class=l>settings</span></h1>"
    "<div id=gate>"
    "<p class=sub><span class=c1>Enter the PIN the device shows.</span>"
    "<span class=c2>Checking the saved PIN\xe2\x80\xa6</span></p>"
    /* No name on the PIN box, and a POST: a form sent without the script carries
     * nothing, and a PIN must never land in a URL. */
    "<form id=gf method=post action=/unlock>"
    "<div class=pin id=pn><input id=pi inputmode=numeric pattern='[0-9]*' autocomplete=one-time-code"
    " aria-label=PIN><span id=bx aria-hidden=true><i></i><i></i><i></i><i></i><i></i><i></i></span></div>"
    "<p class=err id=gm role=alert></p>"
    "<button class=b>Unlock</button></form>"
    /* The gear: a ring, and a second one of eight dashes for its teeth. */
    "<p class=n>On the device, tap"
    " <i class=wb role=img aria-label='the Settings button'><svg viewBox='0 0 24 24'>"
    "<circle cx=12 cy=12 r=5.6 /><circle cx=12 cy=12 r=9.2 stroke-width=3.6"
    " stroke-dasharray='3.61 3.61' stroke-linecap=butt /></svg></i>, then Wi-Fi, to see the PIN."
    " <span id=gr>This browser remembers it.</span></p>"
    "<noscript><style>#gf,#gate .n,#gate .sub{display:none}</style>"
    "<p class=err>This page needs JavaScript to check the PIN.</p></noscript>"
    "</div>"
    "<div id=set>"
    "<p class='sub a'>Connect it to your Wi-Fi and to a transcription service.</p>"
    /* autocomplete=on plus a username/current-password pair is what makes a
     * password manager offer to fill and to save. */
    "<form id=sf method=POST action=/save autocomplete=on>"
    "<h2><i class=d aria-hidden=true style='background:#A8C7FA'><svg viewBox='0 0 24 24'>"
    "<path d='M3 9.6a13 13 0 0 1 18 0M6.4 13a8 8 0 0 1 11.2 0M9.8 16.4a3.2 3.2 0 0 1 4.4 0'/>"
    "<circle class=k cx=12 cy=19.4 r=1.7 /></svg></i>Wi-Fi</h2>"
    /* The SSID stays a real <input>, not a <select>: password managers look for
     * a text field marked autocomplete=username next to a password field, and a
     * <select> breaks that detection. The scan's picker sits inside it and
     * writes into it instead. Each input comes before its label, for the
     * floating-name rule above. */
    "<div class='f w'><input id=ssid name=ssid maxlength=32 required placeholder=' '"
    " autocomplete=username autocapitalize=off autocorrect=off spellcheck=false>"
    "<label for=ssid>Network</label>"
    "<span class='t a' id=nb hidden>Nearby<select id=netsel aria-label='Nearby networks'></select>"
    "</span></div>"
    "<p class=h id=hint></p>"
    "<div class='f w'><input id=pass name=pass type=password maxlength=64 placeholder=' '"
    " autocomplete=current-password autocapitalize=off autocorrect=off spellcheck=false>"
    "<label for=pass>Password</label>"
    "<button type=button class=t id=tp aria-label='Show password' aria-pressed=false>Show</button></div>"
    "<h2><i class=d aria-hidden=true style='background:#34D399'><svg viewBox='0 0 24 24'>"
    "<rect x=9 y=3 width=6 height=11 rx=3 />"
    "<path d='M5.5 11a6.5 6.5 0 0 0 13 0M12 17.5V21'/></svg></i>Transcription</h2>"
    /* The endpoint, the model, the language and the key, one under the other.
     * The pattern is the server's own rule: printable ASCII, no '@'. The
     * endpoint's and the model's value attributes are the firmware's defaults,
     * CONFIG_DEFAULT_STT_URL and CONFIG_DEFAULT_STT_MODEL in
     * main/config_store.h: change them together (tools/portal_page.py fails
     * while they differ). A fresh device shows them, and each field's reset
     * button puts its own back. */
    "<div class=f><input id=url name=url type=url maxlength=255 required placeholder=' '"
    " pattern='https?://[!-?A-~]+' title='An http:// or https:// address' autocapitalize=off"
    " autocorrect=off spellcheck=false value='https://api.openai.com/v1/audio/transcriptions'>"
    "<label for=url>OpenAI-compatible transcription endpoint</label>"
    "<button type=button class=rb id=ru aria-label='Reset the endpoint to the default'>"
    "<svg viewBox='0 0 24 24'><path d='M4.5 12a7.5 7.5 0 1 0 2.2-5.3L4.5 9M4.5 4.5V9H9'/></svg>"
    "</button></div>"
    "<p class=h>A <code>/v1/audio/transcriptions</code> URL.</p>"
    "<div class=f><input id=model name=model maxlength=63 required placeholder=' ' autocapitalize=off"
    " autocorrect=off spellcheck=false value='gpt-transcribe'>"
    "<label for=model>Model</label>"
    "<button type=button class=rb id=rm aria-label='Reset the model to the default'>"
    "<svg viewBox='0 0 24 24'><path d='M4.5 12a7.5 7.5 0 1 0 2.2-5.3L4.5 9M4.5 4.5V9H9'/></svg>"
    "</button></div>"
    "<div class=f><input id=lang name=lang maxlength=15 placeholder='Detected from speech'"
    " autocapitalize=off autocorrect=off spellcheck=false>"
    "<label for=lang>Language</label></div>"
    "<p class=h>Optional: a code such as en or pt.</p>"
    /* The device sends the stored key with the other settings, and the script
     * fills it in: Show shows it. Saved as it is, it stays; changed, it is
     * replaced; emptied, the script asks the device to delete it (clearkey).
     * Without the script the field starts empty, and empty keeps the stored key,
     * as it does for a page cached from older firmware. */
    "<div class='f w'><input id=key name=key type=password maxlength=255 placeholder='sk-\xe2\x80\xa6'"
    " autocomplete=off autocapitalize=off autocorrect=off spellcheck=false>"
    "<label for=key>API key</label>"
    "<button type=button class=t id=tk aria-label='Show API key' aria-pressed=false>Show</button></div>"
    "<p class=h id=kh>Not needed by most local servers.</p>"
    /* What few people need, behind a switch of its own. The switch has no name,
     * so it is not part of the form; the script shows it, and opens it by itself
     * when something in it is on. Without the script the switch stays hidden and
     * the options show. */
    "<label class=o id=ao hidden>Advanced options<input type=checkbox id=adv></label>"
    "<div id=advs>"
    /* For a server with a self-signed certificate. Only an https:// endpoint has
     * one: for any other the script disables the switch, so that a save turns it
     * off. */
    "<label class=o id=ib>Accept any certificate<input type=checkbox id=ins name=insecure value=1>"
    "</label>"
    "<p class=h>For your own https:// server with a self-signed certificate.</p>"
    "</div>"
    "<h2><i class=d aria-hidden=true style='background:#FDD663'><svg viewBox='0 0 24 24'>"
    "<rect x=2 y=6 width=20 height=12 rx=3 />"
    "<path d='M6 10h.01M10 10h.01M14 10h.01M18 10h.01M8 14h8'/></svg></i>Keyboard</h2>"
    /* The HOST decodes our keystrokes through its own layout, so this must match
     * the computer being typed into, not a preference. */
    "<div class='f s'><select id=layout name=layout>"
    /* US has no AltGr layer, so one table is right on every OS. The rest are per
     * OS: Windows and Linux share the national layouts these tables come from
     * (tools/gen_keymap.py); macOS arranges its Option layer its own way, so its
     * tables come from macOS itself (tools/gen_keymap_mac.py). */
    "<option value=us>English (US) \xe2\x80\x94 any computer</option>"
    "<optgroup label='Windows / Linux'>"
    "<option value=uk>English (UK)</option>"
    "<option value=us-intl>English (US International)</option>"
    "<option value=de>Deutsch</option>"
    /* A \x escape swallows every hex digit after it, so "\xb1a" would be one
     * out-of-range escape and "Espa\xc3\xb1a" invalid UTF-8 (a replacement glyph
     * in the browser). Closing the literal right after the escape keeps a
     * following a-f letter out of it. */
    "<option value=es>Espa\xc3\xb1ol \xe2\x80\x94 Espa\xc3\xb1" "a</option>"
    "<option value=es-la>Espa\xc3\xb1ol \xe2\x80\x94 Latinoam\xc3\xa9rica</option>"
    "<option value=fr>Fran\xc3\xa7" "ais (AZERTY)</option>"
    "<option value=it>Italiano</option>"
    "<option value=abnt2>Portugu\xc3\xaas \xe2\x80\x94 Brasil (ABNT2)</option>"
    "<option value=pt>Portugu\xc3\xaas \xe2\x80\x94 Portugal</option>"
    "<option value=se>Svenska</option>"
    /* Українська */
    "<option value=ua>\xd0\xa3\xd0\xba\xd1\x80\xd0\xb0\xd1\x97\xd0\xbd\xd1\x81\xd1\x8c\xd0\xba\xd0\xb0 (Enhanced)</option>"
    "</optgroup>"
    "<optgroup label=macOS>"
    "<option value=se-mac>Svenska (Swedish - Pro)</option>"
    /* Українська */
    "<option value=ua-mac>\xd0\xa3\xd0\xba\xd1\x80\xd0\xb0\xd1\x97\xd0\xbd\xd1\x81\xd1\x8c\xd0\xba\xd0\xb0 (Ukrainian)</option>"
    "</optgroup>"
    "</select><label for=layout>Layout of the computer</label></div>"
    "<p class=h>It must match the computer's own setting, or accented letters come out wrong.</p>"
    /* What the on-screen Send button strikes. The value is the send_key_t index,
     * so these options must stay in the enum's order. */
    "<div class='f s'><select id=sendkey name=sendkey>"
    "<option value=0>Enter</option>"
    "<option value=1>Cmd / Win + Enter</option>"
    "<option value=2>Ctrl + Enter</option>"
    "<option value=3>Shift + Enter</option>"
    "</select><label for=sendkey>Send key</label></div>"
    "<p class=h>What the device's Send button types.</p>"
    /* Phrases, typed from the device's own list (the button beside Settings),
     * each then sent with the Send key above. All ten fields are in the markup,
     * so the form works without the script, which shows only those in use and
     * one empty one. The device tidies each as it does a transcript (no line
     * breaks, spaces collapsed, ends trimmed) and closes the gaps. They share
     * one space, PHRASES_BYTES_MAX bytes in
     * components/core/include/core/phrases.h: every field's maxlength is that
     * (no one phrase can be longer), tools/portal_page.py checks it, and the
     * script reads the space from it for the bar under the title. */
    "<h2><i class=d aria-hidden=true style='background:#C58AF9'><svg viewBox='0 0 24 24'>"
    "<path d='M5 4.5h14a2 2 0 0 1 2 2V15a2 2 0 0 1-2 2h-8l-4 3.5V17H5a2 2 0 0 1-2-2V6.5a2 2 0 0 1 2-2z'/>"
    "<circle class=k cx=8 cy=10.8 r=1.3 /><circle class=k cx=12 cy=10.8 r=1.3 />"
    "<circle class=k cx=16 cy=10.8 r=1.3 /></svg></i>Phrases</h2>"
    "<div class=ub id=ub hidden><i id=ubf></i></div>"
    "<p class=h id=ubt hidden></p>"
    "<div id=phs>"
    "<div class=f><input id=ph0 name=ph0 maxlength=4000 placeholder=' ' autocomplete=off>"
    "<label for=ph0>Phrase 1</label>"
    "<button type=button class='rb rx' aria-label='Remove phrase 1'><svg viewBox='0 0 24 24'>"
    "<path d='M7 7l10 10M17 7L7 17'/></svg></button></div>"
    "<div class=f><input id=ph1 name=ph1 maxlength=4000 placeholder=' ' autocomplete=off>"
    "<label for=ph1>Phrase 2</label>"
    "<button type=button class='rb rx' aria-label='Remove phrase 2'><svg viewBox='0 0 24 24'>"
    "<path d='M7 7l10 10M17 7L7 17'/></svg></button></div>"
    "<div class=f><input id=ph2 name=ph2 maxlength=4000 placeholder=' ' autocomplete=off>"
    "<label for=ph2>Phrase 3</label>"
    "<button type=button class='rb rx' aria-label='Remove phrase 3'><svg viewBox='0 0 24 24'>"
    "<path d='M7 7l10 10M17 7L7 17'/></svg></button></div>"
    "<div class=f><input id=ph3 name=ph3 maxlength=4000 placeholder=' ' autocomplete=off>"
    "<label for=ph3>Phrase 4</label>"
    "<button type=button class='rb rx' aria-label='Remove phrase 4'><svg viewBox='0 0 24 24'>"
    "<path d='M7 7l10 10M17 7L7 17'/></svg></button></div>"
    "<div class=f><input id=ph4 name=ph4 maxlength=4000 placeholder=' ' autocomplete=off>"
    "<label for=ph4>Phrase 5</label>"
    "<button type=button class='rb rx' aria-label='Remove phrase 5'><svg viewBox='0 0 24 24'>"
    "<path d='M7 7l10 10M17 7L7 17'/></svg></button></div>"
    "<div class=f><input id=ph5 name=ph5 maxlength=4000 placeholder=' ' autocomplete=off>"
    "<label for=ph5>Phrase 6</label>"
    "<button type=button class='rb rx' aria-label='Remove phrase 6'><svg viewBox='0 0 24 24'>"
    "<path d='M7 7l10 10M17 7L7 17'/></svg></button></div>"
    "<div class=f><input id=ph6 name=ph6 maxlength=4000 placeholder=' ' autocomplete=off>"
    "<label for=ph6>Phrase 7</label>"
    "<button type=button class='rb rx' aria-label='Remove phrase 7'><svg viewBox='0 0 24 24'>"
    "<path d='M7 7l10 10M17 7L7 17'/></svg></button></div>"
    "<div class=f><input id=ph7 name=ph7 maxlength=4000 placeholder=' ' autocomplete=off>"
    "<label for=ph7>Phrase 8</label>"
    "<button type=button class='rb rx' aria-label='Remove phrase 8'><svg viewBox='0 0 24 24'>"
    "<path d='M7 7l10 10M17 7L7 17'/></svg></button></div>"
    "<div class=f><input id=ph8 name=ph8 maxlength=4000 placeholder=' ' autocomplete=off>"
    "<label for=ph8>Phrase 9</label>"
    "<button type=button class='rb rx' aria-label='Remove phrase 9'><svg viewBox='0 0 24 24'>"
    "<path d='M7 7l10 10M17 7L7 17'/></svg></button></div>"
    "<div class=f><input id=ph9 name=ph9 maxlength=4000 placeholder=' ' autocomplete=off>"
    "<label for=ph9>Phrase 10</label>"
    "<button type=button class='rb rx' aria-label='Remove phrase 10'><svg viewBox='0 0 24 24'>"
    "<path d='M7 7l10 10M17 7L7 17'/></svg></button></div>"
    "</div>"
    "<button type=button class='b q' id=pa hidden>Add phrase</button>"
    /* The device's own Bluetooth screen: the switch, what the link is doing,
     * pairing, forgetting. None of it belongs to the form (no names): each
     * control acts at once through /bt, as its twin on the device does. Hidden
     * until the device says it has a Bluetooth keyboard, and without the script,
     * which is what works it. */
    "<div id=bt hidden>"
    "<h2><i class=d aria-hidden=true style='background:#78D9EC'><svg viewBox='0 0 24 24'>"
    "<path d='M7 7.5l10 9-5 4.5V3l5 4.5-10 9'/></svg></i>Bluetooth</h2>"
    "<label class=o>Bluetooth keyboard<input type=checkbox id=bo></label>"
    "<p class=h id=bs></p>"
    "<button type=button class='b q' id=bp>Pair a computer</button>"
    "<button type=button class='b q' id=bf>Forget computer</button>"
    "<p class=err id=be role=alert></p>"
    "</div>"
    "<h2><i class=d aria-hidden=true style='background:#FFB030'><svg viewBox='0 0 24 24'>"
    "<circle cx=12 cy=12 r=8.5 />"
    "<path class=k d='M12 3.5a8.5 8.5 0 0 1 0 17z'/></svg></i>Display</h2>"
    /* The values are orient_t's stored integers (2 and 3 are retired; the server
     * reads them back as 0 and 1). The names are the device's own, from Display,
     * Rotation. */
    "<div class='f s'><select id=orient name=orient>"
    "<option value=0>Upright</option>"
    "<option value=1>Upside down</option>"
    "<option value=4>Automatic</option>"
    "</select><label for=orient>Rotation</label></div>"
    "<p class=err id=se role=alert></p>"
    "<button class=b id=sb>Save and connect</button></form>"
    "<form id=ef method=POST action=/erase>"
    "<button class='b x' id=eb>Erase stored credentials</button>"
    "<p class=err id=ee role=alert></p></form>"
    "<p class=n>The API key and endpoint are stored unencrypted. Anyone with this device and a USB"
    " cable can read them. Erase them before you lend it.</p>"
    "<button type=button class='lk l' id=fp>Forget the PIN on this browser</button>"
    /* Filled from the stored configuration. Which commit built this firmware:
     * handy when reporting a bug or confirming a flash. */
    "<p class=n id=fw></p>"
    "</div></main>"
    "<script>"
    "var D=document,H=D.documentElement,C=H.classList,lan=C.contains('lan'),PIN='',sc,busy,"
    "NET='Could not reach the device. Try again.',"
    "LOCK='Too many wrong PINs. Open Settings, then Wi-Fi, on the device, then enter the PIN again.';"
    "function $(i){return D.getElementById(i)}"
    "var ssid=$('ssid'),pi=$('pi'),sb=$('sb'),eb=$('eb'),bx=$('bx').children;"
    /* The PIN is fixed until replaced on the device, so the browser keeps it.
     * Storage can be missing or refuse writes (private windows, captive-portal
     * sheets); the page works without it, the PIN is just asked for every time.
     * The key keeps the project's old name, so browsers that remember the PIN
     * from before the rename still go straight in. */
    "function got(){try{return localStorage.getItem('taptalk.pin')||''}catch(e){return ''}}"
    "function put(v){try{v?localStorage.setItem('taptalk.pin',v):localStorage.removeItem('taptalk.pin')}"
    "catch(e){}}"
    /* XMLHttpRequest rather than fetch: older captive-portal web views have only
     * the former. */
    "function rq(m,u,b,f){var x=new XMLHttpRequest();x.open(m,u);x.timeout=15000;"
    "if(b)x.setRequestHeader('Content-Type','application/x-www-form-urlencoded');"
    "x.onreadystatechange=function(){if(x.readyState==4)f(x.status,x.responseText||'')};x.send(b)}"
    "function js(t){try{return JSON.parse(t)||{}}catch(e){return {}}}"
    "function tog(b,i){b.onclick=function(){var p=i.type=='password';i.type=p?'text':'password';"
    "b.textContent=p?'Hide':'Show';b.setAttribute('aria-pressed',p)}}"
    "tog($('tp'),$('pass'));tog($('tk'),$('key'));"
    /* The device sends the stored Wi-Fi password with the other settings, as it
     * does the key, and the script fills it in: Show shows it. It belongs to the
     * stored network: another name in the network field takes it out of the
     * password field (if it is still there), so a new password is not typed
     * after it unseen, and the stored name puts it back into an empty one.
     * Emptied for the stored network, the script asks the device to delete it
     * (clearpass: an open network now). Without the script the field starts
     * empty, and empty keeps it. */
    "var pw=$('pass');"
    "function ph(){if(!sc||!sc.has_pass)return;var same=ssid.value==sc.ssid;"
    "if(!same&&pw.value==sc.pass)pw.value='';else if(same&&!pw.value)pw.value=sc.pass||''}"
    "ssid.oninput=ph;"
    /* The ch mark on each field that differs from its default. The certificate
     * switch is only for https://, the server's own test. It vouches for one
     * server: an endpoint on another host, or no longer https://, turns it off,
     * so that a new service typed in never inherits it. */
    "var ins=$('ins'),uh=tls();"
    "function host(v){return v.replace(/^\\w+:\\/\\//,'').split('/')[0]}"
    "function tls(){var v=$('url').value;return v.slice(0,8)=='https://'?host(v):''}"
    "function sv(){var u=$('url'),m=$('model'),h=tls();if(h!=uh)ins.checked=false;uh=h;"
    "ins.disabled=!h;$('ib').className=h?'o':'o off';"
    "[u,m].forEach(function(i){i.parentNode.className=i.value==i.defaultValue?'f':'f ch'})}"
    "$('url').oninput=$('model').oninput=ins.onchange=sv;"
    "function adv(){$('advs').hidden=!$('adv').checked}"
    "$('adv').onchange=adv;$('ao').hidden=false;adv();"
    "var key=$('key');"
    /* defaultValue is the markup's value attribute, which nothing here writes:
     * the default. A reset is an edit like any other and takes Save to keep. The
     * button then hides, so if it had the focus, the focus goes to its field
     * rather than off the page. The default service is checked like any other,
     * so the endpoint's reset turns the certificate switch off too. */
    "function rs(b,i){b.title='Reset to '+i.defaultValue;b.onclick=function(){"
    "if(D.activeElement==b)i.focus();i.value=i.defaultValue;if(i.id=='url')ins.checked=false;sv()}}"
    "rs($('ru'),$('url'));rs($('rm'),$('model'));"
    /* Prefill from the stored configuration, so changing one field does not mean
     * retyping -- or silently resetting -- the others. A fresh device returns
     * empty strings and the compiled-in defaults above stand. Both selects too,
     * or saving from a reopened form silently resets them: the layout to US, the
     * send chord to Enter. */
    "function fill(c){sc=c;if(c.fw)$('fw').textContent='Firmware '+c.fw;"
    "'ssid url model lang layout sendkey orient'.split(' ').forEach(function(k){if(c[k])$(k).value=c[k]});"
    "if(Array.isArray(c.phrases)){PH.forEach(function(p,i){p.disabled=false;p.value=c.phrases[i]||''});"
    "phn=Math.min(c.phrases.length,PH.length)}phs();"
    "if(c.has_key){key.value=c.key||'';$('kh').textContent='Clear the field to delete the stored key.'}"
    "if(c.has_pass)pw.value=c.pass||'';"
    "uh=tls();ins.checked=!!c.insecure;ph();sv();if(c.insecure){$('adv').checked=true;adv()}bt(c.bt)}"
    /* Phrases: the first phn fields show, the stored phrases to begin with, and
     * no empty one; Add phrase opens the next, up to ten. Every field that shows
     * is marked ch, which shows its x (as the reset buttons show), so one opened
     * by mistake closes again. A field left empty, or only spaces, is sent
     * empty, and the device drops it on save. Without the script all ten show.
     * They stay disabled, and so out of a save, until the device's list has
     * arrived (fill): a save after a failed or garbled load would otherwise
     * store ten empty fields over the phrases. A form with no phrase fields
     * keeps the stored ones. */
    "var PH=[],phn=0;for(var i=0;i<10;i++){PH.push($('ph'+i));PH[i].disabled=true}"
    "function phs(){PH.forEach(function(p,i){p.parentNode.hidden=i>=phn;p.parentNode.className='f ch'});"
    "$('pa').hidden=PH[0].disabled||phn>=PH.length;ubar()}"
    "$('pa').onclick=function(){if(phn<PH.length){phn++;phs();PH[phn-1].focus()}};"
    /* The x removes its phrase, and those under it move up one: what Save sends
     * is then what the device will list, in the same order and with the same
     * numbers. It takes Save, as every edit here does (reload the page to have
     * it back). A focused x whose field goes (the last one) hands the focus to
     * Add phrase rather than off the page. */
    "PH.forEach(function(p,i){var x=p.parentNode.querySelector('.rx');x.onclick=function(){"
    "var f=D.activeElement==x;for(var j=i;j<PH.length-1;j++)PH[j].value=PH[j+1].value;"
    "PH[PH.length-1].value='';phn--;phs();if(f)(i<phn?PH[i]:$('pa')).focus()}});"
    /* The space they take, counted as the device counts it: each tidied as it
     * will tidy it (control characters out, then whitespace runs one space, the
     * ends trimmed), in bytes of UTF-8, and a byte between each two. A string
     * the encoder refuses (a lone surrogate) counts three a unit. */
    "var PHMAX=PH[0].maxLength;"
    "function tidy(v){return v.replace(/[\\x00-\\x08\\x0b\\x0c\\x0e-\\x1f]/g,'').replace(/[ \\r\\n\\t\\u00a0]+/g,' ')"
    ".replace(/^ | $/g,'')}"
    "function u8(v){try{return unescape(encodeURIComponent(v)).length}catch(e){return v.length*3}}"
    "function phu(){var n=0,k=0;PH.forEach(function(p){var t=tidy(p.value);if(t){n+=u8(t)+(k++?1:0)}});"
    "return n}"
    "function ubar(){if(PH[0].disabled)return;var u=phu(),c=Math.ceil(u*100/PHMAX),o=u>PHMAX;"
    "$('ub').hidden=$('ubt').hidden=false;$('ub').className=o?'ub over':'ub';"
    "$('ubf').style.width=Math.min(100,u*100/PHMAX)+'%';$('ubt').className=o?'h warn':'h';"
    "$('ubt').textContent=o?c+'% of the space for phrases: shorten them to save.':"
    "c+'% of the space for phrases used.'}"
    "PH.forEach(function(p){p.oninput=ubar});phs();"
    "function boxes(){var v=pi.value,a=D.activeElement==pi?Math.min(v.length,5):-1;"
    "for(var i=0;i<6;i++){bx[i].textContent=v.charAt(i);bx[i].className=i==a?'on':''}}"
    "function gm(t){$('gm').textContent=t;$('pn').className=t?'pin e':'pin'}"
    /* The device checks the PIN and answers with the settings. This gate only
     * spares the user a form they could not save: /save and /erase check the PIN
     * again themselves. A remembered PIN that fails is forgotten at once, so it
     * costs one of the five tries, not one per visit. */
    "function unlock(v,quiet){if(busy)return;busy=1;"
    "rq('POST','/unlock','pin='+v,function(s,r){var j=js(r),n=j.left;busy=0;C.remove('chk');"
    "pi.value='';boxes();if(s==200){PIN=v;put(v);C.add('in');if(sc)bt(j.bt);else fill(j);return}"
    "if(j.error=='pin')put('');gm(s!=403?r||NET:j.error=='locked'?LOCK:quiet?"
    "'The saved PIN no longer works. Enter the one the device shows.':"
    "'Wrong PIN.'+(n>0?' '+n+(n>1?' tries':' try')+' left.':''));pi.focus()})}"
    "pi.oninput=function(){var v=pi.value.replace(/\\D/g,'').slice(0,6);if(v!=pi.value)pi.value=v;"
    "if(v)gm('');boxes();if(v.length==6)unlock(v)};"
    /* Keep the caret at the end, where the next digit goes. */
    "pi.onfocus=pi.onblur=pi.onclick=pi.onkeyup=function(){var n=pi.value.length;"
    "try{pi.setSelectionRange(n,n)}catch(e){}boxes()};"
    "$('gf').onsubmit=function(){if(pi.value.length<6){gm('Enter all six digits.');pi.focus()}"
    "else unlock(pi.value);return false};"
    /* Sends a form in the background, so a refusal shows next to its button with
     * nothing typed lost; a success replaces the page with the device's answer.
     * Without XMLHttpRequest, or if anything here throws, the form goes as a
     * plain POST. A refused PIN (replaced on the device meanwhile, or locked)
     * goes back to the PIN step, the form kept as it was. */
    "function back(r){clearTimeout(bw);put('');C.remove('in');gm(r);pi.value='';boxes();scrollTo(0,0);"
    "pi.focus()}"
    /* The key and the Wi-Fi password go as described where their fields are:
     * emptied, as clearkey and clearpass. And the key trimmed: one copied with a
     * space or a line break around it is still the key (the device refuses one
     * with either in it). A password is not: a space at either end of one is
     * part of it. */
    "function send(f,b,t,idle,err){try{var a=[],e=f.elements,i,x,v;"
    "for(i=0;i<e.length;i++){x=e[i];v=x.value;if(x==key){"
    "v=v.replace(/^\\s+|\\s+$/g,'');if(!v&&sc&&sc.has_key)a.push('clearkey=1')}"
    "if(x==pw&&!v&&sc&&sc.has_pass&&ssid.value==sc.ssid)a.push('clearpass=1');"
    "if(x.name&&!x.disabled&&(x.type!='checkbox'||x.checked))"
    "a.push(encodeURIComponent(x.name)+'='+encodeURIComponent(v))}"
    "if(lan)a.push('pin='+PIN);b.disabled=true;b.textContent=t;err.textContent='';"
    "rq('POST',f.getAttribute('action'),a.join('&'),function(s,r){"
    "if(s==200){D.open();D.write(r);D.close();return}"
    "b.disabled=false;b.textContent=idle;"
    "if(s==403&&lan)back(r);else err.textContent=s?r:NET});return false}catch(z){return true}}"
    /* Bluetooth, as the device's own screen has it. b is what the device says:
     * on (the switch), bonded (a computer is paired), st (0 nothing, 1 a new
     * computer may pair now, 2 a paired one is connected). While a computer is
     * still expected the page asks again every three seconds, so one that pairs
     * or comes back shows by itself; not while the tab is hidden, and never
     * again after a refused PIN (back() stops it), since every refusal counts
     * toward the lock. */
    "var BT,bw,bo=$('bo'),bp=$('bp'),bf=$('bf');"
    "function bt(b){if(!b||b.on==null)return;BT=b;var on=b.on,c=b.st==2,p=b.st==1;"
    "$('bt').hidden=false;bo.checked=!!on;"
    "$('bs').textContent=!on?'Off. Typing goes over USB.':c?"
    "'Connected.':b.bonded?p?"
    "'Pairing is open: another computer can pair now.':"
    "'The paired computer is away, or has Bluetooth off.':p?"
    "'Ready to pair. Find VocaKey Keyboard in your computer\\u2019s Bluetooth settings.':"
    "'Turning on\\u2026';"
    "bp.disabled=!on||c||p;bp.textContent=on&&p?'Pairing is open':'Pair a computer';"
    "bf.disabled=!on||!b.bonded;clearTimeout(bw);"
    "if(on&&!c)bw=setTimeout(function(){D.hidden?bt(BT):bq('status',1)},3000)}"
    "function bq(d,quiet){rq('POST','/bt','do='+d+(lan?'&pin='+PIN:''),function(s,r){"
    "if(s==200){$('be').textContent='';bt(js(r))}else if(s==403&&lan)back(r);"
    "else if(quiet)bt(BT);else{$('be').textContent=s?r:NET;bt(BT)}})}"
    "bo.onchange=function(){bq(bo.checked?'on':'off')};"
    "bp.onclick=function(){bq('pair')};"
    /* Forgetting cannot be undone from here, so it takes a second tap, as on the
     * device. */
    "var fa,FL=bf.textContent;"
    "bf.onclick=function(){if(!fa){bf.textContent='Tap again to forget';bf.className='b q warn';"
    "fa=setTimeout(function(){fa=0;bf.textContent=FL;bf.className='b q'},4000);return}"
    "clearTimeout(fa);fa=0;bf.textContent=FL;bf.className='b q';bq('forget')};"
    /* Erasing cannot be undone, so it takes a second tap, as Forget does on the
     * device. */
    "var arm,EL=eb.textContent;"
    "$('ef').onsubmit=function(){if(!arm){eb.textContent='Tap again to erase';eb.className='b x warn';"
    "arm=setTimeout(function(){arm=0;eb.textContent=EL;eb.className='b x'},4000);return false}"
    "clearTimeout(arm);arm=0;eb.className='b x';return send(this,eb,'Erasing\\u2026',EL,$('ee'))};"
    "$('fp').onclick=function(){put('');location.reload()};"
    "if(lan){D.title='VocaKey settings';sb.textContent='Save';"
    "try{localStorage.length}catch(e){$('gr').hidden=true}"
    "var p=got();if(/^\\d{6}$/.test(p)){C.add('chk');unlock(p,1)}else pi.focus()}"
    "else{"
    /* On the hotspot: the networks found before the hotspot came up, and the
     * stored settings. */
    "rq('GET','/scan',null,function(s,r){var n=js(r),sel=$('netsel'),o,i;"
    "if(!(n.length>0)){$('hint').textContent=s==200?'No networks found nearby. Type the name.':"
    "'Type the network name.';return}"
    "o=D.createElement('option');o.value='';o.textContent='Choose a network';sel.appendChild(o);"
    /* textContent, never innerHTML: an SSID is 32 bytes of anything. */
    "for(i=0;i<n.length;i++){o=D.createElement('option');o.value=n[i].s;"
    "o.textContent=n[i].s+(n[i].p?' \\ud83d\\udd12':'');sel.appendChild(o)}"
    "$('nb').hidden=false;sel.onchange=function(){if(sel.value){ssid.value=sel.value;ph();"
    "$('pass').focus()}}});"
    "rq('GET','/config',null,function(s,r){if(s==200)fill(js(r))})}"
    "var SL=sb.textContent;"
    /* Phrases over their space: the device would refuse the save, so it is not
     * sent. */
    "$('sf').onsubmit=function(){if(!PH[0].disabled&&phu()>PHMAX){"
    "$('se').textContent='The phrases are too long together. Shorten them to save.';return false}"
    "return send(this,sb,'Saving\\u2026',SL,$('se'))};"
    "</script>";

/* The result pages share this head, sent ahead of each one's own title and
 * text. The check mark is drawn by the stylesheet: no images, no fonts, since
 * the phone on the hotspot has no internet. */
static const char PAGE_MSG_TOP[] =
    "<!doctype html><html lang=en><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<style>body{margin:0;padding:72px 24px;background:#000;color:#FFF8EE;text-align:center;"
    "font:500 17px/1.5 ui-rounded,'SF Pro Rounded','Google Sans Flex','Google Sans',Nunito,"
    "system-ui,-apple-system,'Segoe UI',Roboto,sans-serif}"
    "main{display:block;max-width:400px;margin:0 auto}"
    "h1{margin:24px 0 8px;font-size:30px;line-height:1.2}p{margin:0 0 12px;color:#9E9E9E}"
    "i{display:block;position:relative;width:64px;height:64px;margin:0 auto;border-radius:50%;"
    "background:#34D399}"
    "i:after{content:'';position:absolute;left:24px;top:14px;width:12px;height:26px;"
    "border:solid #022C22;border-width:0 5px 5px 0;transform:rotate(45deg)}"
    "a{display:block;margin-top:32px;padding:16px;border-radius:28px;background:#2E3034;"
    "color:#FFF8EE;font-weight:700;text-decoration:none}"
    "a:focus{outline:2px solid #34D399;outline-offset:2px}</style>";

static const char PAGE_SAVED[] =
    "<title>Saved</title><main><i></i><h1>Saved</h1>"
    "<p>The device is joining your network, and this hotspot is going away.</p>"
    "<p>To change a setting later, open Settings, then Wi-Fi, on the device. It shows the "
    "settings page's address and its PIN.</p></main>";

static const char PAGE_SAVED_LAN[] =
    "<title>Saved</title><main><i></i><h1>Saved</h1>"
    "<p>The device is using the new settings now.</p><a href=/>Back to settings</a></main>";

static const char PAGE_SAVED_LAN_NET[] =
    "<title>Saved</title><main><i></i><h1>Saved</h1>"
    "<p>The device is joining the new Wi-Fi network, so this page will stop responding.</p>"
    "<p>If it cannot join, open Settings, then Wi-Fi, on the device and start its setup "
    "hotspot.</p></main>";

static const char PAGE_ERASED_LAN[] =
    "<title>Erased</title><main><i></i><h1>Erased</h1>"
    "<p>The stored Wi-Fi and API credentials and the Bluetooth pairings are gone.</p>"
    "<p>The device is opening its setup hotspot. Join it to set the device up again.</p></main>";

static const char PAGE_ERASED[] =
    "<title>Erased</title><main><i></i><h1>Erased</h1>"
    "<p>The stored Wi-Fi and API credentials and the Bluetooth pairings are gone.</p>"
    "<p>This hotspot stays up, so you can set the device up again.</p>"
    "<a href=/>Set it up again</a></main>";

/* ------------------------------------------------------------------ scan */

#define MAX_APS 20
#define SCAN_RECORDS 40

typedef struct {
    char ssid[33];
    bool secure;
    int8_t rssi;
} ap_entry_t;

static ap_entry_t s_aps[MAX_APS];
static size_t s_ap_count;

/* Scanned ONCE, before the access point is serving anyone. A scan makes the
 * radio hop channels, which would drop the very phone that asked for it, so
 * there is no rescan button: if a network is missing, the user types it. */
static void scan_networks(void)
{
    const wifi_scan_config_t cfg = {.show_hidden = false};
    if (esp_wifi_scan_start(&cfg, true) != ESP_OK) {
        ESP_LOGW(TAG, "scan failed; the user can still type a network name");
        return;
    }

    uint16_t n = SCAN_RECORDS;
    wifi_ap_record_t *recs = calloc(SCAN_RECORDS, sizeof(wifi_ap_record_t));
    if (recs == NULL || esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) {
        free(recs);
        return;
    }

    for (uint16_t i = 0; i < n && s_ap_count < MAX_APS; i++) {
        const char *ssid = (const char *)recs[i].ssid;
        if (ssid[0] == '\0') {
            continue; /* hidden */
        }
        /* The air is full of duplicates: mesh nodes, repeaters, both bands.
         * Keep the strongest sighting of each name. */
        bool dup = false;
        for (size_t j = 0; j < s_ap_count; j++) {
            if (strcmp(s_aps[j].ssid, ssid) == 0) {
                if (recs[i].rssi > s_aps[j].rssi) {
                    s_aps[j].rssi = recs[i].rssi;
                }
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        snprintf(s_aps[s_ap_count].ssid, sizeof(s_aps[s_ap_count].ssid), "%s", ssid);
        s_aps[s_ap_count].rssi   = recs[i].rssi;
        s_aps[s_ap_count].secure = recs[i].authmode != WIFI_AUTH_OPEN;
        s_ap_count++;
    }
    free(recs);

    /* Strongest first: the network you are standing next to should be at top. */
    for (size_t i = 1; i < s_ap_count; i++) {
        const ap_entry_t k = s_aps[i];
        size_t j = i;
        while (j > 0 && s_aps[j - 1].rssi < k.rssi) {
            s_aps[j] = s_aps[j - 1];
            j--;
        }
        s_aps[j] = k;
    }

    ESP_LOGI(TAG, "scan found %u networks", (unsigned)s_ap_count);
}

/* ------------------------------------------------------------------ http */

/* Every page goes out in pieces straight from flash: a head, then the body.
 * The page carries a Wi-Fi password field; keep it out of any cache. */
static esp_err_t send_page(httpd_req_t *req, const char *top, const char *body, ssize_t len)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send_chunk(req, top, HTTPD_RESP_USE_STRLEN);
    httpd_resp_send_chunk(req, body, len);
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t send_form(httpd_req_t *req)
{
    return send_page(req, s_lan ? PAGE_TOP_LAN : PAGE_TOP_AP, PAGE_FORM, sizeof(PAGE_FORM) - 1);
}

/* A result page: one of the PAGE_SAVED / PAGE_ERASED bodies under the shared head. */
static esp_err_t send_result(httpd_req_t *req, const char *body)
{
    return send_page(req, PAGE_MSG_TOP, body, HTTPD_RESP_USE_STRLEN);
}

/* A short JSON answer with a status of its own, for the page's script. */
static void send_json(httpd_req_t *req, const char *status, const char *json)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, json);
}

/* Serves the form for every GET, whatever the path. Android probes
 * /generate_204, Apple probes /hotspot-detect.html, Windows /connecttest.txt;
 * answering all of them with HTML rather than a 204 is what makes the phone
 * pop the "sign in to network" sheet. */
static esp_err_t get_any(httpd_req_t *req)
{
    /* A phone decides it is behind a captive portal by fetching a known URL and
     * checking it got the expected answer. Apple wants a page titled "Success",
     * Android wants a bare 204, Windows wants "Microsoft Connect Test".
     *
     * Answering all of them with our form gives the right verdict but the wrong
     * behaviour: iOS marks the network as captive and then waits to be
     * redirected. A 302 to the portal is what actually opens the sheet. */
    if (s_lan) {
        /* On the home network there is no captive portal to trigger. The page
         * itself is the same for everyone and holds no settings: it asks for
         * the PIN, and only /unlock hands the settings over. */
        return send_form(req);
    }

    char host[64] = {0};
    httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host));

    if (strcmp(host, AP_IP) != 0) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://" AP_IP "/");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        httpd_resp_send(req, NULL, 0);
        ESP_LOGD(TAG, "probe for \"%s\" -> 302", host);
        return ESP_OK;
    }
    return send_form(req);
}

/* [{"s":"name","p":1},...] — `p` is protected, i.e. show a padlock.
 * Each SSID goes through json_escape(): those 32 bytes came off the air. */
static esp_err_t get_scan(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    httpd_resp_sendstr_chunk(req, "[");
    for (size_t i = 0; !s_lan && i < s_ap_count; i++) {
        char esc[sizeof(s_aps[i].ssid) * 2 + 1];
        if (json_escape(s_aps[i].ssid, strlen(s_aps[i].ssid), esc, sizeof(esc)) < 0) {
            continue; /* unrepresentable; drop it rather than emit broken JSON */
        }
        char item[sizeof(esc) + 32];
        snprintf(item, sizeof(item), "%s{\"s\":\"%s\",\"p\":%d}", i ? "," : "", esc,
                 s_aps[i].secure ? 1 : 0);
        httpd_resp_sendstr_chunk(req, item);
    }
    httpd_resp_sendstr_chunk(req, "]");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

/* Scratch for handlers that need the stored configuration. File-scope rather
 * than a local: the struct is ~700 bytes, too much for the httpd task's
 * stack alongside everything else post_save holds. esp_http_server runs every
 * handler on its single server task, so nothing races it. It briefly holds
 * both secrets, hence the wipe after every use. */
static app_config_t s_stored;

/* One "key":"value", pair. A value that cannot be escaped into the buffer
 * becomes "", which the page treats the same as nothing-stored. */
#define CFG_ESC_SLICE 64
static void send_cfg_field(httpd_req_t *req, const char *key, const char *val)
{
    /* Escaped a slice at a time, as the phrases are (send_phrases): json_escape
     * maps every byte on its own, so nothing can fail to fit and go as "" --
     * which for the key would be worse than wrong: a page that saved it back
     * would delete the key. The slice is wiped after: it held the key. */
    char esc[CFG_ESC_SLICE * 6 + 1];
    httpd_resp_sendstr_chunk(req, "\"");
    httpd_resp_sendstr_chunk(req, key);
    httpd_resp_sendstr_chunk(req, "\":\"");
    for (size_t at = 0, len = strlen(val); at < len; at += CFG_ESC_SLICE) {
        const size_t n = len - at < CFG_ESC_SLICE ? len - at : CFG_ESC_SLICE;
        if (json_escape(val + at, n, esc, sizeof(esc)) >= 0) {
            httpd_resp_sendstr_chunk(req, esc);
        }
    }
    httpd_resp_sendstr_chunk(req, "\",");
    memset(esc, 0, sizeof(esc));
}

#if CONFIG_VOCAKEY_ENABLE_BLE
/* The Bluetooth keyboard as the device's own Bluetooth screen sees it, for the
 * page's copy of that screen: {"on":1,"bonded":0,"st":1}. `on` is the switch;
 * `bonded`, a computer is paired; `st` is ble_kbd_status_t -- 0 nothing, 1 a
 * new computer may pair now, 2 a paired one is connected. `on` 0 or 1 says the
 * switch has just been thrown that way: the link follows a moment later, and
 * the answer should not say otherwise meanwhile. */
#define BT_JSON_CAP 48
static void bt_json(char *out, size_t cap, int on)
{
    snprintf(out, cap, "{\"on\":%d,\"bonded\":%d,\"st\":%d}",
             on >= 0 ? on : ble_kbd_enabled() ? 1 : 0, ble_kbd_bonded() ? 1 : 0,
             (int)ble_kbd_status());
}
#endif

/* What /config and /save need of PSRAM for as long as they run, and no
 * longer: the stored phrases (4 KB), and the form's body. */
static void *scratch(size_t size)
{
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
}

/* "phrases":["...",...] -- each escaped like every other value. A slice at
 * a time: json_escape() maps every byte on its own (a UTF-8 letter's bytes
 * pass through as they are), so a phrase escapes in pieces exactly as it
 * would whole, and no buffer has to hold the worst a whole one can grow to
 * (C0 bytes as \u00XX: none survive the tidying on save, but the store is
 * not the place to trust that). */
#define PHRASE_ESC_SLICE 64
static void send_phrases(httpd_req_t *req, phrases_t *ph)
{
    (void)config_load_phrases(ph, NULL); /* failure leaves none: "nothing stored" */
    httpd_resp_sendstr_chunk(req, ",\"phrases\":[");
    const char *t;
    size_t len;
    for (int i = 0; phrases_get(ph, i, &t, &len); i++) {
        httpd_resp_sendstr_chunk(req, i ? ",\"" : "\"");
        for (size_t at = 0; at < len; at += PHRASE_ESC_SLICE) {
            char esc[PHRASE_ESC_SLICE * 6 + 1];
            const size_t n = len - at < PHRASE_ESC_SLICE ? len - at : PHRASE_ESC_SLICE;
            if (json_escape(t + at, n, esc, sizeof(esc)) >= 0) {
                httpd_resp_sendstr_chunk(req, esc);
            }
        }
        httpd_resp_sendstr_chunk(req, "\"");
    }
    httpd_resp_sendstr_chunk(req, "]");
}

/* Stored values for the form to prefill, so reconfiguring one field does not
 * silently reset the rest to compiled-in defaults. The API key and the Wi-Fi
 * password among them, so the page can show them (the owner's choice): whoever
 * may have these could in any case point the endpoint at a server of their own
 * and receive the key with the next dictation. Every value was typed by a user
 * once, so it is escaped like the off-the-air SSIDs in /scan.
 *
 * Who may have them: anyone on the setup hotspot (its password, shown only on
 * the device, was the gate), and on the home network whoever sends /unlock
 * the PIN. */
static esp_err_t send_config(httpd_req_t *req)
{
    /* Before a byte goes out. Without it the answer would have to leave the
     * phrases out, and a page that then saved would delete them. */
    phrases_t *ph = scratch(sizeof(*ph));
    if (ph == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "The device is out of memory. Try again.");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    memset(&s_stored, 0, sizeof(s_stored));
    (void)config_load(&s_stored); /* failure leaves empty fields: "nothing stored" */

    httpd_resp_sendstr_chunk(req, "{");
    send_cfg_field(req, "fw", esp_app_get_description()->version); /* release+githash */
    send_cfg_field(req, "ssid", s_stored.wifi_ssid);
    send_cfg_field(req, "url", s_stored.stt_url);
    send_cfg_field(req, "model", s_stored.stt_model);
    send_cfg_field(req, "lang", s_stored.stt_language);
    send_cfg_field(req, "layout", s_stored.kbd_layout);
    send_cfg_field(req, "key", s_stored.api_key);
    send_cfg_field(req, "pass", s_stored.wifi_pass);
    char flags[96];
    snprintf(flags, sizeof(flags),
             "\"sendkey\":%d,\"orient\":%d,\"insecure\":%d,\"has_pass\":%d,\"has_key\":%d,"
             "\"lan\":%d",
             (int)s_stored.send_key, (int)s_stored.orientation, s_stored.stt_insecure ? 1 : 0,
             s_stored.wifi_pass[0] ? 1 : 0, s_stored.api_key[0] ? 1 : 0, s_lan ? 1 : 0);
    memset(&s_stored, 0, sizeof(s_stored));
    httpd_resp_sendstr_chunk(req, flags);
    send_phrases(req, ph);
    free(ph);
#if CONFIG_VOCAKEY_ENABLE_BLE
    /* The page shows its Bluetooth section only when this is here. */
    char bt[BT_JSON_CAP];
    bt_json(bt, sizeof(bt), -1);
    httpd_resp_sendstr_chunk(req, ",\"bt\":");
    httpd_resp_sendstr_chunk(req, bt);
#endif
    httpd_resp_sendstr_chunk(req, "}");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

/* On the home network the settings are not for anyone who can reach the
 * address: the network name, the endpoint (where your audio goes) and the
 * layout say more than a stranger needs, and a page from another site could
 * read them through DNS rebinding. The PIN gets them, from POST /unlock. */
static esp_err_t get_config(httpd_req_t *req)
{
    if (s_lan) {
        send_json(req, "403 Forbidden", "{\"error\":\"pin\",\"lan\":1}");
        return ESP_OK;
    }
    return send_config(req);
}

/* A body that stops arriving is given up on after this many recv timeouts in a
 * row (recv_wait_timeout, 5 s, each): 10 s without a byte, 15 s when part of
 * it came with the headers (httpd hands those bytes over only once a recv for
 * the rest has timed out). httpd has a single worker, so until then nobody
 * else is served. A lost segment on a live Wi-Fi link is resent within a few
 * seconds, and the page's own requests (rq() in form.html) give up after 15 s:
 * a client that is still there gets the answer before it stops listening. */
#define BODY_STALLS 2

static esp_err_t read_body(httpd_req_t *req, char *buf, size_t cap, size_t *out_len)
{
    const size_t total = req->content_len;
    if (total == 0 || total >= cap) {
        return ESP_ERR_INVALID_SIZE;
    }
    size_t got = 0;
    int stalls = 0;
    while (got < total) {
        const int n = httpd_req_recv(req, buf + got, total - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++stalls >= BODY_STALLS) {
                ESP_LOGW(TAG, "request body stalled at %u of %u bytes; dropping the client", (unsigned)got,
                         (unsigned)total);
                memset(buf, 0, got); /* part of a PIN or a key, maybe */
                return ESP_ERR_TIMEOUT;
            }
            continue;
        }
        if (n <= 0) {
            memset(buf, 0, got);
            return ESP_FAIL;
        }
        stalls = 0;
        got += (size_t)n;
    }
    buf[got] = '\0';
    *out_len = got;
    return ESP_OK;
}

/* Answers a request whose body read_body() refused, and returns what its
 * handler returns. A stalled one gets ESP_FAIL, which closes the socket now:
 * on ESP_OK httpd would first spend another recv timeout reading what is left
 * of the body, still holding the worker. */
static esp_err_t body_refused(httpd_req_t *req, esp_err_t err)
{
    if (err == ESP_ERR_TIMEOUT) {
        httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "The form stopped arriving. Try again.");
        return ESP_FAIL;
    }
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "The form arrived empty or too large.");
    return ESP_OK;
}

/* Multipart fields are emitted verbatim. Keep user-provided strings to visible
 * ASCII so a CR/LF cannot add a field or header, and URLs cannot be malformed
 * into a surprising request. */
static bool printable_ascii(const char *s)
{
    for (; *s; s++) {
        if ((unsigned char)*s < 0x21 || (unsigned char)*s > 0x7e) {
            return false;
        }
    }
    return true;
}

static bool valid_stt_url(const char *url)
{
    return printable_ascii(url) &&
           (strncmp(url, "https://", 8) == 0 || strncmp(url, "http://", 7) == 0) &&
           strchr(url, '@') == NULL;
}

/* ------------------------------------------------------------------- PIN
 *
 * Anyone on the home network can reach the LAN settings page, so there the
 * settings are shown, saved and erased only for the PIN on the device's Wi-Fi
 * screen: whoever reads or changes the endpoint (and with it, where your audio
 * goes) must have seen the device. The page asks for the PIN first and sends
 * it to /unlock, which answers with the settings; /save and /erase check it
 * again on every request, so the page's own gate is a convenience and never
 * the protection.
 *
 * The PIN is drawn once and kept in NVS, so it survives restarts and a browser
 * can remember it. "Erase stored credentials" wipes it with everything else,
 * and the sheet's "New PIN" button replaces it. PIN_MAX_FAILS wrong guesses,
 * counted together across /unlock, /save, /erase and /bt, lock all four until
 * the sheet is next opened on the device, which bounds guessing at five tries
 * per visit to the device. A right PIN does not reset the count. Only the device
 * creates or replaces the PIN; the web server only reads it, so the two never
 * race to write one. */
#define PIN_LEN       6
#define PIN_MAX_FAILS 5

static portMUX_TYPE s_pin_lock = portMUX_INITIALIZER_UNLOCKED;
static char s_pin[PIN_LEN + 1]; /* cached from NVS; "" until known */
static int  s_pin_fails;
static bool s_pin_locked;

static void pin_set_cached(const char *pin)
{
    taskENTER_CRITICAL(&s_pin_lock);
    snprintf(s_pin, sizeof(s_pin), "%s", pin);
    s_pin_fails  = 0;
    s_pin_locked = false;
    taskEXIT_CRITICAL(&s_pin_lock);
}

static void pin_draw(char pin[PIN_LEN + 1])
{
    for (int i = 0; i < PIN_LEN; i++) {
        pin[i] = (char)('0' + esp_random() % 10);
    }
    pin[PIN_LEN] = '\0';
}

void provisioning_pin(char *out, size_t cap)
{
    char pin[PIN_LEN + 2];
    if (config_load_lan_pin(pin, sizeof(pin)) != ESP_OK || strlen(pin) != PIN_LEN) {
        pin_draw(pin);
        if (config_save_lan_pin(pin) != ESP_OK) {
            ESP_LOGE(TAG, "could not store the PIN; it will change on restart");
        }
    }
    pin_set_cached(pin); /* also unlocks: someone is at the device */
    snprintf(out, cap, "%s", pin);
}

void provisioning_new_pin(char *out, size_t cap)
{
    char pin[PIN_LEN + 1];
    pin_draw(pin);
    if (config_save_lan_pin(pin) != ESP_OK) {
        ESP_LOGE(TAG, "could not store the new PIN; it will change on restart");
    }
    pin_set_cached(pin);
    ESP_LOGI(TAG, "new LAN settings PIN drawn");
    snprintf(out, cap, "%s", pin);
}

typedef enum { PIN_OK, PIN_WRONG, PIN_LOCKED } pin_verdict_t;

/* What a refused PIN is told, on every endpoint. The page shows these as they
 * are, so they say what to do on the device. */
static const char MSG_PIN_WRONG[]  = "Wrong PIN. Open Settings, then Wi-Fi, on the device to see it.";
static const char MSG_PIN_LOCKED[] = "Too many wrong PINs. Open Settings, then Wi-Fi, on the device, "
                                     "then enter the PIN again.";

/* Constant time over the PIN's digits, so response timing says nothing. A
 * wrong guess counts toward the lock whichever endpoint it came to; *left is
 * then how many more may follow before it locks. A guess while locked is not
 * compared at all, so it neither counts nor can succeed. */
static pin_verdict_t pin_try(const char *given, int *left)
{
    char pin[PIN_LEN + 1];
    bool locked;
    taskENTER_CRITICAL(&s_pin_lock);
    memcpy(pin, s_pin, sizeof(pin));
    locked = s_pin_locked;
    taskEXIT_CRITICAL(&s_pin_lock);
    *left = 0;

    if (pin[0] == '\0') {
        /* Not cached since boot: read what the device stored. If it never
         * drew one, nobody has seen a PIN, so nothing can match. */
        char stored[PIN_LEN + 2];
        if (config_load_lan_pin(stored, sizeof(stored)) == ESP_OK && strlen(stored) == PIN_LEN) {
            memcpy(pin, stored, sizeof(pin));
            taskENTER_CRITICAL(&s_pin_lock);
            if (s_pin[0] == '\0') {
                memcpy(s_pin, pin, sizeof(pin));
            }
            taskEXIT_CRITICAL(&s_pin_lock);
        }
    }

    bool ok = !locked && pin[0] != '\0' && strlen(given) == PIN_LEN;
    if (ok) {
        unsigned diff = 0;
        for (int i = 0; i < PIN_LEN; i++) {
            diff |= (unsigned)(pin[i] ^ given[i]);
        }
        ok = diff == 0;
    }
    if (ok) {
        return PIN_OK;
    }

    if (!locked) {
        taskENTER_CRITICAL(&s_pin_lock);
        if (++s_pin_fails >= PIN_MAX_FAILS) {
            s_pin_locked = true;
        }
        locked = s_pin_locked;
        *left  = locked ? 0 : PIN_MAX_FAILS - s_pin_fails;
        taskEXIT_CRITICAL(&s_pin_lock);
    }
    return locked ? PIN_LOCKED : PIN_WRONG;
}

/* The "pin" field of a form body, checked. Anything but six characters (or no
 * field at all) is a wrong guess like any other. */
static pin_verdict_t pin_from_body(const char *body, size_t len, int *left)
{
    char given[PIN_LEN + 2] = {0};
    if (form_get(body, len, "pin", given, sizeof(given)) <= 0) {
        given[0] = '\0';
    }
    return pin_try(given, left);
}

/* For /save and /erase. On failure, answers the request itself (403, the
 * message as plain text) and returns false. */
static bool pin_check(httpd_req_t *req, const char *body, size_t len)
{
    int left = 0;
    const pin_verdict_t v = pin_from_body(body, len, &left);
    if (v == PIN_OK) {
        return true;
    }
    ESP_LOGW(TAG, "settings change refused: %s",
             v == PIN_LOCKED ? "locked after wrong PINs" : "wrong PIN");
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, v == PIN_LOCKED ? MSG_PIN_LOCKED : MSG_PIN_WRONG);
    return false;
}

/* POST /unlock, body "pin=NNNNNN": the page's PIN step. The right PIN gets the
 * settings (the same JSON as /config on the hotspot); a wrong one gets 403
 * {"error":"pin","left":N}, and once locked, 403 {"error":"locked"}. The PIN
 * travels in the body, never in a URL, and nothing here may be cached. On the
 * setup hotspot there is no PIN, so this is simply /config. */
static esp_err_t post_unlock(httpd_req_t *req)
{
    if (!s_lan) {
        return send_config(req);
    }
    static char body[64]; /* "pin=123456" and room to spare; httpd runs one handler at a time */
    size_t len = 0;
    const esp_err_t got = read_body(req, body, sizeof(body), &len);
    if (got != ESP_OK) {
        return body_refused(req, got);
    }
    int left = 0;
    const pin_verdict_t v = pin_from_body(body, len, &left);
    memset(body, 0, sizeof(body));
    if (v == PIN_OK) {
        ESP_LOGI(TAG, "settings page unlocked");
        return send_config(req);
    }
    ESP_LOGW(TAG, "unlock refused: %s", v == PIN_LOCKED ? "locked after wrong PINs" : "wrong PIN");
    if (v == PIN_LOCKED) {
        send_json(req, "403 Forbidden", "{\"error\":\"locked\"}");
    } else {
        char json[40];
        snprintf(json, sizeof(json), "{\"error\":\"pin\",\"left\":%d}", left);
        send_json(req, "403 Forbidden", json);
    }
    return ESP_OK;
}

/* POST /bt, body "do=WHAT" (with "pin=NNNNNN" on the home network): the
 * device's Bluetooth screen, worked from the page. Each control there acts at
 * once, as its twin on the device does, rather than waiting for Save:
 *
 *   status   nothing: only the answer, which the page asks for while it waits
 *            for a computer to pair or to come back
 *   on, off  the switch, stored and applied
 *   pair     opens pairing for BLE_PAIR_WINDOW_S, if Bluetooth is on
 *   forget   deletes every pairing
 *
 * The answer is the state afterwards, as in the settings JSON. On the home
 * network all of it is behind the PIN, the answer included: opening pairing
 * lets a computer in radio range become the keyboard's host, which is for
 * someone who has seen the device to decide. A wrong PIN counts toward the
 * lock like any other, so the page stops asking the moment one is refused. */
static esp_err_t post_bt(httpd_req_t *req)
{
#if CONFIG_VOCAKEY_ENABLE_BLE
    static char body[64]; /* "do=forget&pin=123456"; httpd runs one handler at a time */
    size_t len = 0;
    const esp_err_t got = read_body(req, body, sizeof(body), &len);
    if (got != ESP_OK) {
        return body_refused(req, got);
    }
    if (s_lan && !pin_check(req, body, len)) {
        memset(body, 0, sizeof(body));
        return ESP_OK;
    }
    char what[8] = {0};
    if (form_get(body, len, "do", what, sizeof(what)) <= 0) {
        what[0] = '\0';
    }
    memset(body, 0, sizeof(body));

    int on = -1;
    if (strcmp(what, "on") == 0 || strcmp(what, "off") == 0) {
        on = what[1] == 'n';
        ui_set_bluetooth(on);
        ESP_LOGI(TAG, "Bluetooth switched %s from the settings page", on ? "on" : "off");
    } else if (strcmp(what, "pair") == 0) {
        if (ble_kbd_enabled()) {
            ble_kbd_open_pairing();
            ESP_LOGI(TAG, "pairing opened from the settings page");
        }
    } else if (strcmp(what, "forget") == 0) {
        ble_kbd_forget_all();
        ESP_LOGW(TAG, "paired computers forgotten from the settings page");
    } else if (strcmp(what, "status") != 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "The form arrived malformed.");
        return ESP_OK;
    }
    char json[BT_JSON_CAP];
    bt_json(json, sizeof(json), on);
    send_json(req, "200 OK", json);
#else
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "This firmware has no Bluetooth keyboard.");
#endif
    return ESP_OK;
}

/* A save's body, the phrases read from it, and room to decode one of them. */
typedef struct {
    char body[MAX_BODY];
    phrases_t phrases;
    char raw[PHRASES_BYTES_MAX + 1];
} save_scratch_t;

static esp_err_t save_form(httpd_req_t *req, save_scratch_t *sc);

static esp_err_t post_save(httpd_req_t *req)
{
    /* Not on the stack: 26 KB of body (2.3 KB was already too much, with the
     * config below: it overflowed the httpd task stack and reset the board on
     * Save). Nor resident, as 2.3 KB once was: saves are rare, so the room
     * is PSRAM's only while one is read. */
    save_scratch_t *sc = scratch(sizeof(*sc));
    if (sc == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "The device is out of memory. Try again.");
        return ESP_OK;
    }
    const esp_err_t ret = save_form(req, sc);
    memset(sc, 0, sizeof(*sc)); /* the body held both passwords, until save_form wiped it */
    free(sc);
    return ret;
}

static esp_err_t save_form(httpd_req_t *req, save_scratch_t *sc)
{
    /* static, not on the stack: a ~700-byte config. The AP serves one client
     * and httpd handles requests serially, so a single shared copy is safe. */
    static app_config_t cfg;
    char *const body = sc->body;
    size_t len = 0;
    const esp_err_t got = read_body(req, body, MAX_BODY, &len);
    if (got != ESP_OK) {
        return body_refused(req, got);
    }

    if (s_lan && !pin_check(req, body, len)) {
        memset(body, 0, MAX_BODY);
        return ESP_OK;
    }

    memset(&cfg, 0, sizeof(cfg));

    /* form_get refuses to truncate: an over-long value is an error, not a
     * silently clipped credential that fails to authenticate later. */
    const int nssid = form_get(body, len, "ssid", cfg.wifi_ssid, sizeof(cfg.wifi_ssid));
    const int npass = form_get(body, len, "pass", cfg.wifi_pass, sizeof(cfg.wifi_pass));
    const int nkey  = form_get(body, len, "key", cfg.api_key, sizeof(cfg.api_key));
    const int nurl = form_get(body, len, "url", cfg.stt_url, sizeof(cfg.stt_url));
    const int nmodel = form_get(body, len, "model", cfg.stt_model, sizeof(cfg.stt_model));
    const int nlang = form_get(body, len, "lang", cfg.stt_language, sizeof(cfg.stt_language));
    const int nlayout = form_get(body, len, "layout", cfg.kbd_layout, sizeof(cfg.kbd_layout));
    char clearv[8];
    const int nclear = form_get(body, len, "clearkey", clearv, sizeof(clearv));
    const int nclearpass = form_get(body, len, "clearpass", clearv, sizeof(clearv));
    /* "Accept any certificate": there only when switched on, as a checkbox
     * is. Absent -- switched off, or a page cached from older firmware --
     * means certificates are checked. */
    char insv[8];
    const int nins = form_get(body, len, "insecure", insv, sizeof(insv));

    /* One digit of send_key_t. A missing or bogus value falls back to Enter,
     * which is what cfg was zeroed to -- a bad dropdown must not block saving
     * Wi-Fi credentials. */
    char skbuf[8] = {0};
    const int nsk = form_get(body, len, "sendkey", skbuf, sizeof(skbuf));
    char orbuf[8] = {0};
    const int nor = form_get(body, len, "orient", orbuf, sizeof(orbuf));
    /* ph0..ph9: tidied, the gaps closed, within their shared space
     * (core/phrases.c). None of them at all is a page from firmware without
     * phrases, or one that could not load them: what is stored stays. */
    size_t ph_need = 0;
    const int nph = phrases_from_form(body, len, &sc->phrases, sc->raw, sizeof(sc->raw), &ph_need);

    /* Wipe the body: it held both passwords in plaintext. */
    memset(body, 0, MAX_BODY);

    if (nsk > 0) {
        const int v = atoi(skbuf);
        if (v >= 0 && v < SEND_KEY_COUNT) {
            cfg.send_key = (send_key_t)v;
        }
    }
    /* Same rule: a missing or bogus value is the default (upright), never a
     * reason to refuse the save. A retired landscape value from a page cached
     * by older firmware becomes its portrait counterpart. */
    if (nor > 0) {
        cfg.orientation = config_orient_from_int(atoi(orbuf));
    }

    /* The page shows a refusal next to its Save button, so it says which
     * field. FORMDEC_BAD is in practice a value over its limit (a browser
     * escapes properly), and an SSID can be over 32 bytes in fewer than 32
     * characters, so it must not be reported as a missing one.
     *
     * The layout: absent (an old cached form) or empty means the default;
     * anything else must name a layout this firmware ships. Storing an unknown
     * token would only surface as silently wrong typing much later.
     * tools/preview_portal.py answers with the same words; change both. */
    const char *refused = NULL;
    if (nssid == FORMDEC_BAD) {
        refused = "The network name is too long.";
    } else if (npass == FORMDEC_BAD) {
        refused = "The Wi-Fi password is too long.";
    } else if (nkey == FORMDEC_BAD) {
        refused = "The API key is too long.";
    } else if (nurl == FORMDEC_BAD) {
        refused = "The endpoint is too long.";
    } else if (nmodel == FORMDEC_BAD) {
        refused = "The model name is too long.";
    } else if (nlang == FORMDEC_BAD) {
        refused = "The language code is too long.";
    } else if (nlayout == FORMDEC_BAD || nclear == FORMDEC_BAD || nclearpass == FORMDEC_BAD ||
               nins == FORMDEC_BAD) {
        refused = "The form arrived malformed.";
    } else if (nph == PHRASES_TOO_LONG) {
        /* The page refuses this itself, with the same bar; what gets here is
         * a page without the script, or a field it could not read. */
        static char msg[80];
        if (ph_need > 0) {
            snprintf(msg, sizeof(msg), "The phrases take %u%% of their space. Shorten them to save.",
                     (unsigned)((ph_need * 100 + PHRASES_BYTES_MAX - 1) / PHRASES_BYTES_MAX));
        } else {
            snprintf(msg, sizeof(msg), "The phrases are too long together. Shorten them to save.");
        }
        refused = msg;
    } else if (nssid <= 0) {
        refused = "Enter the name of the Wi-Fi network.";
    } else if (nurl <= 0 || !valid_stt_url(cfg.stt_url)) {
        refused = "The endpoint must be an http:// or https:// address, with no spaces or @.";
    } else if (nkey > 0 && !printable_ascii(cfg.api_key)) {
        /* It goes into a header as it is ("Bearer <key>"): a line break in it
         * would add a header of its own. No real key has a space either. */
        refused = "The API key must have no spaces.";
    } else if (nmodel <= 0 || !printable_ascii(cfg.stt_model)) {
        refused = "Enter a model name, with no spaces.";
    } else if (!printable_ascii(cfg.stt_language)) {
        refused = "The language code must have no spaces, as in en or pt.";
    } else if (cfg.kbd_layout[0] != '\0' && keymap_by_name(cfg.kbd_layout) == NULL) {
        refused = "This firmware does not have that keyboard layout.";
    }
    /* On only as the page sends it, "1", and only for an https:// endpoint:
     * nothing else has a certificate to accept. */
    cfg.stt_insecure = nins > 0 && strcmp(insv, "1") == 0 && strncmp(cfg.stt_url, "https://", 8) == 0;
    if (refused != NULL) {
        memset(&cfg, 0, sizeof(cfg)); /* it holds both secrets */
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, refused);
        return ESP_OK;
    }

    /* The page fills in the stored key and password, but a page without its
     * script, or one cached from firmware that never sent them, leaves them
     * empty: so an empty secret field means "keep what is stored", and the
     * page says "delete it" with clearkey / clearpass. Two rules on top:
     *  - a Wi-Fi password belongs to its network. If the SSID changed, empty
     *    means an open network, not the old network's password;
     *  - the API key survives endpoint changes (one key often serves several
     *    OpenAI-compatible URLs). */
    memset(&s_stored, 0, sizeof(s_stored));
    (void)config_load(&s_stored);
    if (npass <= 0 && nclearpass <= 0 && strcmp(cfg.wifi_ssid, s_stored.wifi_ssid) == 0) {
        memcpy(cfg.wifi_pass, s_stored.wifi_pass, sizeof(cfg.wifi_pass));
    }
    if (nkey <= 0 && nclear <= 0) {
        memcpy(cfg.api_key, s_stored.api_key, sizeof(cfg.api_key));
    }
    /* On the LAN, a new network means rejoining; anything else applies in place. */
    const bool wifi_changed = strcmp(cfg.wifi_ssid, s_stored.wifi_ssid) != 0 ||
                              strcmp(cfg.wifi_pass, s_stored.wifi_pass) != 0;
    memset(&s_stored, 0, sizeof(s_stored));

    /* The phrases first: they are read when one is typed, so storing them
     * changes nothing else, and a refusal here leaves the rest as it was.
     * They go as one NVS value: the old list or the new one, whole. (If the
     * settings below then fail, the page says so, and a second save stores
     * the same phrases again.) */
    if (nph == PHRASES_OK) {
        if (config_save_phrases(&sc->phrases) != ESP_OK) {
            memset(&cfg, 0, sizeof(cfg));
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                "The device could not store the phrases. Try again.");
            return ESP_OK;
        }
        ui_phrases_changed();
    }

    if (config_save(&cfg) != ESP_OK) {
        memset(&cfg, 0, sizeof(cfg));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "The device could not store the settings. Try again.");
        return ESP_OK;
    }
    memset(&cfg, 0, sizeof(cfg));

    if (s_lan) {
        if (wifi_changed) {
            send_result(req, PAGE_SAVED_LAN_NET);
        } else {
            send_result(req, PAGE_SAVED_LAN);
        }
        vTaskDelay(pdMS_TO_TICKS(500));
        app_sm_post(wifi_changed ? EV_NET_CHANGED : EV_SETTINGS_CHANGED);
        ESP_LOGI(TAG, "settings saved from the LAN%s", wifi_changed ? " (new network)" : "");
        return ESP_OK;
    }

    send_result(req, PAGE_SAVED);

    /* Let the response drain before the radio goes away. */
    vTaskDelay(pdMS_TO_TICKS(500));
    app_sm_post(EV_PROVISIONED);
    return ESP_OK;
}

static esp_err_t post_erase(httpd_req_t *req)
{
    if (s_lan) {
        static char body[64];
        size_t len = 0;
        const esp_err_t got = read_body(req, body, sizeof(body), &len);
        if (got != ESP_OK) {
            return body_refused(req, got);
        }
        const bool ok = pin_check(req, body, len);
        memset(body, 0, sizeof(body));
        if (!ok) {
            return ESP_OK;
        }
        config_erase();
        ble_kbd_forget_all();
        pin_set_cached(""); /* the stored PIN went with the rest; the next look draws a new one */
        send_result(req, PAGE_ERASED_LAN);
        vTaskDelay(pdMS_TO_TICKS(500));
        /* Unprovisioned now: the hotspot is the only way back. */
        app_sm_post(EV_ENTER_SETUP);
        return ESP_OK;
    }

    config_erase();
    ble_kbd_forget_all(); /* a board being handed on must not keep typing to your computer */
    pin_set_cached("");
    /* If setup was entered from a working device its screen offers Back; there
     * is no network to go back to any more. */
    ui_show_setup(&s_info, false);
    send_result(req, PAGE_ERASED);
    /* Stay in setup: an erased device is unprovisioned, which is exactly what
     * the portal is for. Posting EV_PROVISIONED here would try to associate
     * with the credentials we just wiped and fall into the error state. The AP
     * stays up for reconfiguration; the next boot comes up unprovisioned. */
    return ESP_OK;
}

/* Not named httpd_start(): that is esp_http_server's own symbol, and shadowing
 * it here turns the call below into unbounded recursion. */
static esp_err_t start_http_server(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 7; /* exactly the seven registered below */
    cfg.lru_purge_enable = true;
    cfg.uri_match_fn     = httpd_uri_match_wildcard;
    /* The default 4 KB is not enough for post_save with a 2.3 KB body and
     * app_config_t past 700 bytes: the handler frame overflows the task stack
     * and the board resets on Save (looks like a power-off). Give it real
     * headroom; the buffers are also off the stack (see post_save), but a
     * comfortable stack is the belt to that brace. */
    cfg.stack_size = 8192;
    /* A short timeout, and read_body() giving up after BODY_STALLS of them,
     * keep a stalled client from holding the single worker. */
    cfg.recv_wait_timeout = 5;
    cfg.send_wait_timeout = 5;

    ESP_RETURN_ON_ERROR(httpd_start(&s_httpd, &cfg), TAG, "httpd");

    const httpd_uri_t save   = {.uri = "/save", .method = HTTP_POST, .handler = post_save};
    const httpd_uri_t erase  = {.uri = "/erase", .method = HTTP_POST, .handler = post_erase};
    const httpd_uri_t unlock = {.uri = "/unlock", .method = HTTP_POST, .handler = post_unlock};
    const httpd_uri_t bt     = {.uri = "/bt", .method = HTTP_POST, .handler = post_bt};
    const httpd_uri_t scan   = {.uri = "/scan", .method = HTTP_GET, .handler = get_scan};
    const httpd_uri_t conf   = {.uri = "/config", .method = HTTP_GET, .handler = get_config};
    const httpd_uri_t any    = {.uri = "/*", .method = HTTP_GET, .handler = get_any};
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &save), TAG, "uri save");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &erase), TAG, "uri erase");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &unlock), TAG, "uri unlock");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &bt), TAG, "uri bt");
    /* Registered before the wildcard handler: matching runs in registration
     * order, and the catch-all would happily swallow "/scan" and "/config". */
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &scan), TAG, "uri scan");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &conf), TAG, "uri config");
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(s_httpd, &any), TAG, "uri any");
    return ESP_OK;
}

void provisioning_lan_start(void)
{
    if (s_started || s_httpd != NULL) {
        return; /* setup's portal is up, or we already are */
    }
    s_lan = true;
    if (start_http_server() != ESP_OK) {
        ESP_LOGE(TAG, "LAN settings page failed to start");
        if (s_httpd != NULL) {
            httpd_stop(s_httpd);
            s_httpd = NULL;
        }
        s_lan = false;
        return;
    }
    ESP_LOGI(TAG, "settings page up on the LAN");
}

static void lan_stop(void)
{
    if (s_lan && s_httpd != NULL) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }
    s_lan = false;
}

/* ------------------------------------------------------------------- dns */

/* Answers every A query with our own address, so whatever hostname the phone
 * probes resolves here and the captive-portal sheet opens by itself. The
 * packet parsing lives in core/dnsreply.c, where it is fuzzed on the host —
 * this is untrusted input from anything that joins the setup AP. */
static void dns_task(void *arg)
{
    (void)arg;

    const int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) {
        ESP_LOGE(TAG, "dns socket");
        vTaskDelete(NULL);
        return;
    }
    const struct sockaddr_in bind_addr = {
        .sin_family = AF_INET,
        .sin_port   = htons(DNS_PORT),
        .sin_addr   = {.s_addr = htonl(INADDR_ANY)},
    };
    if (bind(sock, (const struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        ESP_LOGE(TAG, "dns bind");
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    /* A 1 s receive timeout so recvfrom returns periodically and the loop can
     * notice the stop signal. Without it the task would block forever and
     * provisioning_stop could not retire it when setup returns to STA. */
    const struct timeval rcv_to = {.tv_sec = 1, .tv_usec = 0};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &rcv_to, sizeof(rcv_to));

    static const uint8_t ap_ip[4] = {192, 168, 4, 1};
    uint8_t buf[256];
    for (;;) {
        if (s_dns_stop) {
            close(sock);
            vTaskDelete(NULL);
            return;
        }
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        const int n = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);
        if (n <= 0) {
            continue; /* timeout (re-check the stop flag) or a spurious wakeup */
        }
        const size_t reply = dns_build_reply(buf, (size_t)n, sizeof(buf), ap_ip);
        if (reply > 0) {
            sendto(sock, buf, reply, 0, (struct sockaddr *)&from, from_len);
        }
    }
}

/* -------------------------------------------------------------------- ap */

static void make_identity(prov_info_t *info)
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(info->ssid, sizeof(info->ssid), "VocaKey-%02X%02X", mac[4], mac[5]);

    /* A fresh password every boot, from the hardware RNG. It is displayed on
     * the screen, so there is no reason for it to be guessable or reused. */
    static const char digits[] = "0123456789";
    for (int i = 0; i < 8; i++) {
        info->pass[i] = digits[esp_random() % 10];
    }
    info->pass[8] = '\0';

    snprintf(info->url, sizeof(info->url), "http://%s", AP_IP);
}

esp_err_t provisioning_start(prov_info_t *info)
{
    /* ACT_PROV_START can fire more than once: the user taps Setup from the
     * idle screen, or from the error screen after a wrong password. Creating
     * the AP netif twice, re-binding the DNS socket, or starting an already
     * running HTTP server would each fail in its own way. (s_started lives at
     * file scope now, so provisioning_stop can clear it.) */
    if (s_started) {
        *info = s_info;
        ESP_LOGI(TAG, "setup already running");
        return ESP_OK;
    }

    /* The LAN settings server holds the port; the portal's own server replaces
     * it until the device is back on the network. */
    lan_stop();

    make_identity(info);

    /* We may be associated as a station already. Stop the radio before
     * switching modes; a running STA holds the netif we are about to replace. */
    esp_wifi_stop();
    /* Forget any prior STA run-state so the reconnect after save does a full
     * start rather than trying to re-associate on a stopped driver. */
    net_wifi_sta_forget();
    s_dns_stop = false; /* clear a stale stop from a previous portal session */

    s_ap_netif = esp_netif_create_default_wifi_ap();
    net_wifi_ensure_sta_netif();

    /* Hand the client a DNS server, namely us.
     *
     * ESP-IDF's SoftAP DHCP server does NOT offer one by default. Without it a
     * phone joins, gets an address, and has nowhere to resolve
     * captive.apple.com -- so its probe fails, no portal sheet appears, and the
     * DNS responder we so carefully fuzzed sits on port 53 with nobody asking
     * it anything. The network joins. The page never opens. */
    esp_netif_dns_info_t dns = {.ip = {.type = ESP_IPADDR_TYPE_V4}};
    dns.ip.u_addr.ip4.addr = esp_ip4addr_aton(AP_IP);

    /* DHCP is not running yet, so the stop is a no-op; set_dns_info refuses
     * while it runs, hence the ordering. */
    (void)esp_netif_dhcps_stop(s_ap_netif);
    ESP_RETURN_ON_ERROR(esp_netif_set_dns_info(s_ap_netif, ESP_NETIF_DNS_MAIN, &dns), TAG, "dns info");

    uint8_t offer_dns = 2; /* dhcps_offer_option: OFFER_DNS */
    ESP_RETURN_ON_ERROR(esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                                               &offer_dns, sizeof(offer_dns)),
                        TAG, "dhcps dns option");
    (void)esp_netif_dhcps_start(s_ap_netif);

    wifi_config_t wc = {0};
    /* wc.ap.ssid is 32 bytes with no room for a terminator, so copy by length
     * rather than let snprintf drop the last character. Bound strnlen by the
     * SOURCE size: bounding it by the 32-byte destination would read past the
     * end of the 24-byte prov_info_t field. */
    const size_t ssid_len = strnlen(info->ssid, sizeof(info->ssid));
    const size_t pass_len = strnlen(info->pass, sizeof(info->pass));
    memcpy(wc.ap.ssid, info->ssid, ssid_len);
    memcpy(wc.ap.password, info->pass, pass_len);
    wc.ap.ssid_len       = (uint8_t)ssid_len;
    wc.ap.channel        = AP_CHANNEL;
    wc.ap.max_connection = AP_MAX_CONN;
    /* WPA2 rather than an open network: the form carries the Wi-Fi password
     * and the API key in the clear over plain HTTP. */
    wc.ap.authmode = WIFI_AUTH_WPA2_PSK;

    /* APSTA, not AP: scanning needs the station interface. The STA side never
     * associates -- net_wifi.c gates that on s_want_connect. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_APSTA), TAG, "apsta mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &wc), TAG, "ap config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi start");
    /* The setup-time brownout hit exactly here: a phone joining the AP triggers
     * a TX burst that trips the AXP2101. Cap the power before anyone connects. */
    net_wifi_limit_tx_power();

    ESP_RETURN_ON_ERROR(start_http_server(), TAG, "http");
    xTaskCreatePinnedToCore(dns_task, "dns", 3072, NULL, 4, NULL, 0);

    s_started = true;
    s_info    = *info;

    /* The AP password is printed on the screen anyway, and this log only
     * reaches a serial console. The API key is never logged. */
    ESP_LOGI(TAG, "setup AP up: ssid=%s pass=%s url=%s", info->ssid, info->pass, info->url);
    return ESP_OK;
}

/* The scan runs on its own short-lived task. On the state machine's task it
 * blocked every event for the length of the scan -- about 5 s, measured -- so
 * Back, tapped right after setup opened, did nothing until the scan finished. */
static volatile bool s_scanning;
static SemaphoreHandle_t s_scan_done;

static void scan_task(void *arg)
{
    (void)arg;
    scan_networks();
    s_scanning = false;
    xSemaphoreGive(s_scan_done);
    vTaskDelete(NULL);
}

void provisioning_scan(void)
{
    /* Split out of provisioning_start so the caller can paint the setup screen
     * first: a full-channel scan takes seconds, and running it before the
     * screen switched made entering setup feel frozen. It starts right after
     * the screen is up, before any phone can have joined the AP, so the scan's
     * channel hopping disturbs no one. The /scan endpoint returns the result. */
    if (!s_started || s_scanning) {
        return;
    }
    if (s_scan_done == NULL) {
        s_scan_done = xSemaphoreCreateBinary();
        if (s_scan_done == NULL) {
            return;
        }
    }
    (void)xSemaphoreTake(s_scan_done, 0); /* drop a completion from a previous session */
    s_ap_count = 0;
    s_scanning = true;
    /* Core 0, with the radio it drives. */
    if (xTaskCreatePinnedToCore(scan_task, "wifi_scan", 4096, NULL, 4, NULL, 0) != pdPASS) {
        s_scanning = false;
        ESP_LOGW(TAG, "scan task failed to start; the user can still type a network name");
    }
}

void provisioning_stop(void)
{
    if (!s_started) {
        return;
    }

    /* Back may come while the scan is still running: end it, and wait for its
     * task to let go of the radio before the radio goes. */
    if (s_scanning) {
        (void)esp_wifi_scan_stop();
        if (xSemaphoreTake(s_scan_done, pdMS_TO_TICKS(6000)) != pdTRUE) {
            ESP_LOGW(TAG, "scan did not finish; tearing down anyway");
        }
    }

    /* Tear the portal down so the radio can return to plain STA in place. We do
     * this instead of rebooting because esp_restart() powers this AXP2101 board
     * off (a software reset drops the rails) rather than restarting it. Order:
     * stop serving, retire the DNS task, stop the radio, then drop the AP netif.
     * net_wifi_sta_connect() runs next and does a clean STA start. */
    if (s_httpd != NULL) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }

    /* Ask the DNS task to exit and give it more than its 1 s recv timeout to
     * close the socket, so its port is free if setup is reopened later. */
    s_dns_stop = true;
    vTaskDelay(pdMS_TO_TICKS(1200));

    esp_wifi_stop();

    if (s_ap_netif != NULL) {
        esp_netif_destroy_default_wifi(s_ap_netif);
        s_ap_netif = NULL;
    }

    s_started = false;
    ESP_LOGI(TAG, "setup portal down; returning to station mode");
}
