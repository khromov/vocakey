# Custom transcription endpoints

VocaKey sends a `multipart/form-data` request compatible with OpenAI's
`POST /v1/audio/transcriptions` endpoint. The form contains:

- `file`: a 16 kHz, 16-bit mono WAV named `audio.wav`
- `model`: the model name configured in setup
- `response_format`: `json`. VocaKey takes the transcript from the `text`
  member of the answer. A server that ignores the format and answers with the
  plain transcript works too.
- `language`: only when configured

The `Authorization: Bearer ...` header is omitted when the API-key field is
empty. This makes a local server without authentication usable.

## Setup examples

| Backend | Endpoint | Model | API key |
| --- | --- | --- | --- |
| OpenAI | `https://api.openai.com/v1/audio/transcriptions` | `gpt-transcribe` | required |
| Local OpenAI-compatible server | `http://192.168.1.50:8000/v1/audio/transcriptions` | server-specific | optional |
| The same, with a self-signed certificate | `https://192.168.1.50:8443/v1/audio/transcriptions`, **Accept any certificate** on | server-specific | optional |

Use HTTPS for every endpoint outside your trusted home or office network. HTTP
reveals both the recorded audio and any configured bearer token to other
devices on that network. VocaKey permits HTTP only to support local servers;
it does not make an HTTP connection safe on a public network.

## HTTPS certificates

An `https://` endpoint's certificate must chain to one of the Mozilla root
certificates built into the firmware, as in a browser. Its dates are not
checked: the device keeps no clock, so it can neither refuse an expired
certificate nor need the time of day before its first dictation. No endpoint
needs internet access beyond the server itself.

A server of your own with a self-signed certificate fails that check, and the
device shows "Server certificate not trusted". For such a server, switch on
**Accept any certificate**, under **Advanced options** in **Transcription**.
The device then checks nothing about the server it reaches. Anyone who can
come between the two can read your audio and API key, so this is no safer than
plain HTTP, and belongs on the same trusted network. The switch is offered only for an
`https://` endpoint, and it belongs to the server it was turned on for: an
endpoint on another server, or the reset to the default, turns it off.
