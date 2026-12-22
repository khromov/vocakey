import { compileDeclarativeMatchers, type DeepsecPlugin } from "deepsec/config";

const specs = [
  {
    "version": 1,
    "slug": "sveltekit-page-options",
    "description": "SvelteKit route-level page options that decide how a route is built and served: prerender, ssr, csr, trailingSlash and the EntryGenerator list of prerendered dynamic entries. Flipping one of these turns a static page into a live server route (or an API route into a prerendered file), so every change to them is a change to the route's exposure.",
    "noiseTier": "precise",
    "filePatterns": [
      "src/routes/**/+page.ts",
      "src/routes/**/+page.js",
      "src/routes/**/+page.server.ts",
      "src/routes/**/+layout.ts",
      "src/routes/**/+layout.server.ts",
      "src/routes/**/+server.ts"
    ],
    "requires": {
      "tech": [
        "sveltekit"
      ]
    },
    "patterns": [
      {
        "source": "^export const prerender\\s*=",
        "flags": "m",
        "label": "prerender flag"
      },
      {
        "source": "^export const (ssr|csr)\\s*=",
        "flags": "m",
        "label": "ssr/csr flag"
      },
      {
        "source": "^export const trailingSlash\\s*=",
        "flags": "m",
        "label": "trailingSlash option"
      },
      {
        "source": "^export const entries\\s*:\\s*EntryGenerator",
        "flags": "m",
        "label": "prerendered entry list"
      }
    ],
    "excludeFilePatterns": [
      "**/node_modules/**",
      ".svelte-kit/**",
      "build/**"
    ],
    "examples": [
      "export const prerender = true;",
      "export const trailingSlash = 'always';",
      "export const prerender = false;",
      "export const entries: EntryGenerator = () => DOCS.map(({ slug }) => ({ slug }));"
    ],
    "closesSurfaceIds": [
      "site-and-docs-pages"
    ]
  },
  {
    "version": 1,
    "slug": "svelte-html-block",
    "description": "Svelte's {@html} block, which inserts a string into the page as markup instead of text. The docs pages put build-time-rendered repository Markdown in this way, so whatever the renderer lets through becomes live HTML.",
    "noiseTier": "precise",
    "filePatterns": [
      "src/routes/**/*.svelte",
      "src/lib/**/*.svelte"
    ],
    "requires": {
      "tech": [
        "svelte"
      ]
    },
    "patterns": [
      {
        "source": "\\{@html\\s",
        "label": "{@html} raw markup block"
      }
    ],
    "excludeFilePatterns": [
      "**/node_modules/**",
      ".svelte-kit/**",
      "build/**"
    ],
    "examples": [
      "{@html doc.html}"
    ],
    "closesSurfaceIds": [
      "site-and-docs-pages"
    ]
  },
  {
    "version": 1,
    "slug": "svelte-noindex-route",
    "description": "A SvelteKit page component that asks crawlers to skip it with a robots noindex meta tag. Such pages (the share-image artboard, the placeholder photo booth) are internal build fixtures that nothing links to, yet they are prerendered and published with the rest of the site, so the tag is all that hides them.",
    "noiseTier": "precise",
    "filePatterns": [
      "src/routes/**/+page.svelte",
      "src/routes/**/+layout.svelte"
    ],
    "requires": {
      "tech": [
        "sveltekit"
      ]
    },
    "patterns": [
      {
        "source": "<meta\\s+name=\"robots\"\\s+content=\"[^\"]*noindex",
        "flags": "i",
        "label": "robots noindex on a published page"
      }
    ],
    "excludeFilePatterns": [
      "**/node_modules/**",
      ".svelte-kit/**",
      "build/**"
    ],
    "examples": [
      "<meta name=\"robots\" content=\"noindex\" />"
    ],
    "closesSurfaceIds": [
      "site-and-docs-pages"
    ]
  },
  {
    "version": 1,
    "slug": "bun-serve-front-wrapper",
    "description": "The wrapper placed around adapter-bun's call to Bun.serve: the instrumentation file replaces Bun.serve, and front.ts wraps the adapter's route table and fetch handler to set Cache-Control and charset on every response and to serve the firmware binaries from disk by a name taken out of the request path.",
    "noiseTier": "precise",
    "filePatterns": [
      "src/instrumentation.server.ts",
      "src/lib/server/front.ts"
    ],
    "requires": {
      "tech": [
        "bun"
      ],
      "sentinelFiles": [
        "src/lib/server/front.ts"
      ]
    },
    "patterns": [
      {
        "source": "Bun\\.serve\\s*=",
        "label": "Bun.serve replaced"
      },
      {
        "source": "const serve = Bun\\.serve",
        "label": "original Bun.serve kept"
      },
      {
        "source": "export function front\\b",
        "label": "front() over the adapter's serve options"
      },
      {
        "source": "function (wrapRoute|serveFirmware|readFirmware|encodingFor)\\(",
        "label": "route wrapper / firmware file serving"
      },
      {
        "source": "decodeURIComponent\\(name\\)",
        "label": "request path decoded into a file name"
      }
    ],
    "examples": [
      "Bun.serve = ((options: ServeOptions) =>",
      "const serve = Bun.serve;",
      "export function front<T extends ServeOptions>(options: T, { base, firmwareDir }: FrontOptions): T {",
      "function serveFirmware(request: Request, firmware: FirmwareFile): Response {",
      "name = decodeURIComponent(name);"
    ],
    "closesSurfaceIds": [
      "bun-server-front"
    ]
  },
  {
    "version": 1,
    "slug": "stt-worker-thread-protocol",
    "description": "The message protocol between the transcription engine and its model worker threads: the engine starts workers and posts clip/abort/stop messages, and the worker side answers ready/text/error/stopped. A clip, its abort and the thread's stop all cross this boundary, and a mishandled message leaves a slot held or a clip answered to the wrong caller.",
    "noiseTier": "normal",
    "filePatterns": [
      "src/lib/server/stt/*.ts"
    ],
    "requires": {
      "sentinelFiles": [
        "src/lib/server/stt/types.ts"
      ]
    },
    "patterns": [
      {
        "source": "from 'node:worker_threads'",
        "label": "worker thread module"
      },
      {
        "source": "serveSlot\\(",
        "label": "slot protocol entry point"
      },
      {
        "source": "new Worker\\(",
        "label": "model slot thread started"
      },
      {
        "source": "(port|worker)\\.postMessage\\(",
        "label": "clip/abort/stop message"
      },
      {
        "source": "\\bparentPort\\b",
        "label": "worker side of a slot"
      }
    ],
    "examples": [
      "import { parentPort, workerData } from 'node:worker_threads';",
      "export async function serveSlot(port: SlotPort, load: () => Promise<ClipTranscriber>): Promise<void> {",
      "const worker = new Worker(script, { workerData: data });",
      "slot.worker.postMessage({ type: 'stop' } satisfies Request);",
      "await serveSlot(parentPort, () => Transcriber.load(modelDir, { threads }));"
    ],
    "closesSurfaceIds": [
      "transcription-queue-and-workers"
    ]
  },
  {
    "version": 1,
    "slug": "stt-wav-decode-offload",
    "description": "Where an uploaded WAV is actually parsed into samples. The service may only read the header; the conversion of untrusted audio belongs on an engine thread (the model worker, or the mock engine where it is called), never on the main thread that also serves the website.",
    "noiseTier": "precise",
    "filePatterns": [
      "src/lib/server/stt/*.ts",
      "src/routes/v1/**/+server.ts"
    ],
    "requires": {
      "sentinelFiles": [
        "src/lib/server/stt/wav.ts"
      ]
    },
    "patterns": [
      {
        "source": "decodeWav\\(",
        "label": "untrusted WAV decoded to samples"
      },
      {
        "source": "audio instanceof Float32Array",
        "label": "samples-or-uploaded-file clip"
      }
    ],
    "examples": [
      "const pcm = audio instanceof Float32Array ? audio : decodeWav(audio.bytes, audio.wav);",
      "export function decodeWav(bytes: Uint8Array, wav: WavFormat): Float32Array {"
    ],
    "closesSurfaceIds": [
      "transcription-queue-and-workers"
    ]
  },
  {
    "version": 1,
    "slug": "sveltekit-server-init-hook",
    "description": "The server's lifecycle: SvelteKit's init hook starting the transcription service, and the signal and shutdown handlers that stop it. A stop that returns before the engine's threads have let go kills the process mid model run; one that never runs leaves requests waiting past the container's grace period.",
    "noiseTier": "precise",
    "filePatterns": [
      "src/hooks.server.ts",
      "src/lib/server/stt/boot.ts"
    ],
    "requires": {
      "tech": [
        "sveltekit"
      ]
    },
    "patterns": [
      {
        "source": "export const init\\s*:\\s*ServerInit",
        "label": "SvelteKit server init hook"
      },
      {
        "source": "process\\.(once|on)\\('SIG(TERM|INT)'",
        "label": "termination signal handler"
      },
      {
        "source": "'sveltekit:shutdown'",
        "label": "adapter shutdown event"
      },
      {
        "source": "export function (startStt|stopStt)\\(",
        "label": "service start/stop"
      }
    ],
    "examples": [
      "export const init: ServerInit = () => {",
      "process.once('SIGTERM', stop);",
      "process.on('sveltekit:shutdown', stop);",
      "export function stopStt(): Promise<void> {"
    ],
    "closesSurfaceIds": [
      "server-boot-and-model-fetch"
    ]
  },
  {
    "version": 1,
    "slug": "stt-settings-from-env",
    "description": "The transcription service's settings read out of the process environment: the engine choice, the model directory, the slot, queue and per-address limits, and the accepted API keys. These values are the admission limits the public endpoint enforces, so a default or a parse that silently widens one widens the service.",
    "noiseTier": "precise",
    "filePatterns": [
      "src/hooks.server.ts",
      "src/lib/server/stt/config.ts"
    ],
    "requires": {
      "sentinelFiles": [
        "src/lib/server/stt/config.ts"
      ]
    },
    "patterns": [
      {
        "source": "export function sttSettings\\(",
        "label": "settings builder"
      },
      {
        "source": "sttSettings\\(process\\.env",
        "label": "settings taken from the environment"
      },
      {
        "source": "env\\.(STT_[A-Z_]+|MODEL_DIR|VOCAKEY_KEYS)",
        "label": "service environment variable"
      },
      {
        "source": "number\\(env, '[A-Z_]+'",
        "label": "numeric limit from the environment"
      }
    ],
    "examples": [
      "export function sttSettings(env: Env, { dev = false } = {}): SttSettings {",
      "startStt(sttSettings(process.env, { dev }));",
      "keys: acceptedKeys(env.VOCAKEY_KEYS)",
      "perAddress: number(env, 'STT_PER_IP', DEFAULTS.perAddress, { integer: true, min: 1 }),"
    ],
    "closesSurfaceIds": [
      "server-boot-and-model-fetch"
    ]
  },
  {
    "version": 1,
    "slug": "esp-web-tools-install-flow",
    "description": "The browser install flow built on ESP Web Tools and Web Serial: the install button's click, the port picker, the restart request written to a running device's console, the wait for its bootloader port, and the hand-off to ESP Web Tools' install dialog. Every step here writes to a serial port the page was handed by the user.",
    "noiseTier": "precise",
    "filePatterns": [
      "src/lib/installer.ts",
      "src/lib/components/*.svelte"
    ],
    "requires": {
      "sentinelFiles": [
        "src/lib/installer.ts"
      ]
    },
    "patterns": [
      {
        "source": "esp-web-tools/dist/",
        "label": "ESP Web Tools module"
      },
      {
        "source": "esp-web-install-button",
        "label": "ESP Web Tools install button"
      },
      {
        "source": "ewt-install-dialog",
        "label": "ESP Web Tools install dialog"
      },
      {
        "source": "navigator\\.serial",
        "label": "Web Serial access"
      },
      {
        "source": "installer\\.(pickPort|pickBootloader|isKeyboard|canAsk|openInstallDialog|askToRestart|waitForBootloader)\\(",
        "label": "install flow step"
      }
    ],
    "examples": [
      "import { requestSerialPort } from 'esp-web-tools/dist/util/serial.js';",
      "<esp-web-install-button manifest=\"manifest.json\">",
      "const dialog = document.createElement('ewt-install-dialog');",
      "navigator.serial.addEventListener('connect', onConnect);",
      "const port = await installer.pickPort(connect);",
      "port = await installer.pickBootloader();"
    ],
    "closesSurfaceIds": [
      "browser-firmware-installer"
    ]
  },
  {
    "version": 1,
    "slug": "esp-serial-watchdog-reset",
    "description": "The replacement for ESP Web Tools' post-install reset: raw register writes through the flasher stub that arm the chip's RTC watchdog, with the RTS reset kept for the error paths, plus the build-time swap that puts this function in place of the library's own. Writing the wrong register, or losing the swap, leaves a freshly installed board dark.",
    "noiseTier": "precise",
    "filePatterns": [
      "src/lib/install-reset.ts",
      "vite.config.ts"
    ],
    "requires": {
      "sentinelFiles": [
        "src/lib/install-reset.ts"
      ]
    },
    "patterns": [
      {
        "source": "esploader\\.writeReg\\(",
        "label": "register write through the flasher stub"
      },
      {
        "source": "RTC_CNTL_WDT",
        "label": "RTC watchdog register"
      },
      {
        "source": "transport\\.setRTS\\(",
        "label": "RTS reset fallback"
      },
      {
        "source": "(startNewFirmware|hardResetDevice)\\b",
        "label": "post-install reset swap"
      }
    ],
    "examples": [
      "await esploader.writeReg(RTC_CNTL_WDTWPROTECT_REG, RTC_CNTL_WDT_WKEY);",
      "const RTC_CNTL_WDTCONFIG0_REG = 0x6000_8098;",
      "await transport.setRTS(true);",
      "export async function startNewFirmware(transport: Transport, esploader: ESPLoader): Promise<void> {"
    ],
    "closesSurfaceIds": [
      "browser-firmware-installer"
    ]
  },
  {
    "version": 1,
    "slug": "playwright-page-capture",
    "description": "Build scripts that drive a headless Chromium over the site's own pages to render the share image, the share video, the favicon and the device placeholder, and then run an external encoder on what they capture. They take the URL and the output path from argv and write committed assets.",
    "noiseTier": "normal",
    "filePatterns": [
      "scripts/*.mjs",
      "scripts/*.ts"
    ],
    "patterns": [
      {
        "source": "from 'playwright'",
        "label": "headless browser driver"
      },
      {
        "source": "chromium\\.launch\\(",
        "label": "browser launched by a build script"
      },
      {
        "source": "browser\\.newPage\\(",
        "label": "page opened for capture"
      },
      {
        "source": "page\\.(goto|screenshot|evaluate)\\(",
        "label": "page driven and captured"
      },
      {
        "source": "execFileSync\\(",
        "label": "external tool run from a build script"
      }
    ],
    "examples": [
      "import { chromium } from 'playwright';",
      "const browser = await chromium.launch();",
      "const page = await browser.newPage({ deviceScaleFactor: 1 });",
      "await page.goto(url, { waitUntil: 'networkidle' });",
      "execFileSync("
    ],
    "closesSurfaceIds": [
      "build-and-image-scripts"
    ]
  },
  {
    "version": 1,
    "slug": "onnx-inference-session",
    "description": "ONNX Runtime sessions: where the speech model's graph files are loaded and fed tensors, in the engine's transcriber and in the image's runtime smoke check. The session options and the file paths decide what native code the server loads and on which threads it runs.",
    "noiseTier": "precise",
    "filePatterns": [
      "scripts/*.ts",
      "src/lib/server/stt/*.ts"
    ],
    "patterns": [
      {
        "source": "from 'onnxruntime-node'",
        "label": "ONNX Runtime import"
      },
      {
        "source": "import\\('onnxruntime-node'\\)",
        "label": "ONNX Runtime loaded at run time"
      },
      {
        "source": "InferenceSession\\.create\\(",
        "label": "model session created"
      },
      {
        "source": "new ort\\.Tensor\\(",
        "label": "tensor fed to the model"
      }
    ],
    "examples": [
      "import * as ort from 'onnxruntime-node';",
      "const ort = await import('onnxruntime-node');",
      "const session = await ort.InferenceSession.create(MODEL, { executionProviders: ['cpu'], logSeverityLevel: 3 });",
      "const encoder = await ort.InferenceSession.create(path.join(modelDir, 'encoder.onnx'), session);"
    ],
    "closesSurfaceIds": [
      "build-and-image-scripts"
    ]
  },
  {
    "version": 1,
    "slug": "docs-link-scheme-policy",
    "description": "The link policy shared by the build-time Markdown renderer and the built-site link check: the set of schemes a link may leave the repository by, the refusal of javascript:, vbscript: and data: addresses, and the GitHub heading ids and entity decoding both sides use to resolve anchors. Widening either side lets an address out of the repository's Markdown and into a rendered page.",
    "noiseTier": "precise",
    "filePatterns": [
      "src/lib/server/docs.ts",
      "src/lib/server/headings.js",
      "scripts/check-links.mjs"
    ],
    "requires": {
      "sentinelFiles": [
        "src/lib/server/headings.js"
      ]
    },
    "patterns": [
      {
        "source": "SCHEMES(\\s*=\\s*new Set\\(|\\.has\\()",
        "label": "allowed link schemes"
      },
      {
        "source": "scheme === '(javascript|vbscript|data):'",
        "label": "dangerous scheme refused"
      },
      {
        "source": "new URL\\(ref\\)\\.protocol",
        "label": "link scheme taken from the address"
      },
      {
        "source": "(anchorsIn|decodeEntities|headingIds)\\(",
        "label": "heading ids and entity decoding"
      }
    ],
    "examples": [
      "const SCHEMES = new Set(['http:', 'https:', 'mailto:']);",
      "if (scheme === 'javascript:' || scheme === 'vbscript:' || scheme === 'data:') {",
      "return new URL(ref).protocol;",
      "export function anchorsIn(source) {",
      "const href = decodeEntities(token.href);"
    ],
    "closesSurfaceIds": [
      "site-and-docs-pages",
      "build-and-image-scripts"
    ]
  }
];

export const generatedMatchersPlugin: DeepsecPlugin = {
  name: "deepsec-generated-matchers",
  matchers: compileDeclarativeMatchers(specs),
};
