# Custom transcription endpoints

To use a speech service of your choice, or a server of your own, open the
settings page and, under **Transcription**, choose **Use my server**. The
endpoint, the model and the API key are then yours to fill in, and start as
OpenAI's. Each of the four profiles makes that choice for itself.

VocaKey sends a `multipart/form-data` request compatible with OpenAI's
`POST /v1/audio/transcriptions` endpoint. The form contains:

- `file`: a 16 kHz, 16-bit mono WAV named `audio.wav`. To OpenAI, Groq,
  Together AI and Lemonfox the same recording goes as FLAC, named
  `audio.flac`: the same sound in a little over half the data, so it uploads
  faster
- `model`: the model name configured in setup
- `response_format`: `json`. VocaKey takes the transcript from the `text`
  member of the answer. A server that ignores the format and answers with the
  plain transcript works too.
- `language`: only when configured

When the API-key field is empty, VocaKey leaves out the
`Authorization: Bearer ...` header, so a local server without authentication
works.

## Setup examples

| Backend | Endpoint | Model | API key |
| --- | --- | --- | --- |
| OpenAI (what **Use my server** starts as) | `https://api.openai.com/v1/audio/transcriptions` | `gpt-transcribe` | required |
| Local OpenAI-compatible server | `http://192.168.1.50:8000/v1/audio/transcriptions` | server-specific | optional |
| The same, with a self-signed certificate | `https://192.168.1.50:8443/v1/audio/transcriptions`, **Accept any certificate** on | server-specific | optional |

Use HTTPS for every endpoint outside your trusted home or office network.
Over HTTP, other devices on that network can see the recorded audio and any
bearer token you set. VocaKey allows HTTP only for local servers; that does not
make HTTP safe on a public network.

## HTTPS certificates

An `https://` endpoint's certificate must chain to one of the Mozilla root
certificates built into the firmware, as in a browser. Its dates are not
checked: the device keeps no clock, so it can neither refuse an expired
certificate nor need the time of day before its first dictation. No endpoint
needs internet access beyond the server itself.

If you run your own server with a self-signed certificate, it fails that
check, and the device shows "Server certificate not trusted". For such a
server, switch on
**Accept any certificate**, under **Advanced options** in **Transcription**.
The device then checks nothing about the server it reaches. Anyone who can
come between the two can read your audio and API key, so this is no safer than
plain HTTP, and belongs on the same trusted network. The switch is offered
only for an `https://` endpoint, and applies only to the server it was turned
on for: changing the endpoint to another server, or resetting it to
OpenAI's, turns it off. Each transcription profile has its own switch, for its
own endpoint, so a profile for your own server can accept its certificate
while the others check theirs.
