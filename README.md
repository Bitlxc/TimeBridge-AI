# TimeBridge-AI

A native AI chat client that runs on **Windows 95 / 98 / Me**. It talks to
DeepSeek, OpenAI, Moonshot (Kimi), Zhipu GLM, and any other
OpenAI-compatible `/chat/completions` endpoint. Streaming responses,
Markdown rendering, and a clean self-drawn UI — all in a single small
native EXE with no .NET, no modern runtime.

## Why this is built the way it is

The hard problem on Win9x is **not** the UI — it's HTTPS. Every modern AI
API requires TLS 1.2+ with ECDHE/AES-GCM cipher suites. The TLS stack that
ships with Win9x (WinInet / SChannel) tops out at SSL3 / TLS 1.0 with no
modern ciphers, so the handshake is rejected by every provider.

The fix that drives the whole architecture: **we do TLS ourselves in user
space** with a bundled, trimmed [mbedTLS], running on top of a raw Winsock2
TCP socket. Nothing here touches the system TLS provider.

Everything else follows from staying strictly within the Win9x API surface:
IPv4-only `gethostbyname` (no `getaddrinfo`), ANSI APIs, `GetTickCount`,
GDI self-drawing (no theme engine), and RichEdit for text rendering.

## Project layout

```
src/
  str.[ch]        dynamic length-prefixed byte buffer (no raw strcpy anywhere)
  json.[ch]       tiny recursive-descent JSON parser + string builder
  compat.[ch]     Win9x shims, OS detection, build-wide settings
  config.[ch]     INI load/save, built-in provider profiles, key obfuscation
  net.[ch]        Winsock2 TCP + mbedTLS user-space TLS (the critical layer)
  http.[ch]       HTTP/1.1 client, chunked + SSE (text/event-stream) parsing
  agent.[ch]      chat session model + OpenAI-compatible request orchestration
  mdrtf.[ch]      Markdown -> RTF converter + UTF-8 <-> ANSI codepage helpers
  worker.[ch]     background request thread; marshals to UI via PostMessage
  ui.c            main window, self-drawn modern chat shell, settings dialog
  app.rc          settings dialog resource
  resource.h      control / menu IDs
  mbedtls_config.h trimmed mbedTLS config (TLS1.2 client, ECDHE+AES-GCM)
Makefile.wat      Open Watcom build  (recommended)
Makefile.vc6      Visual C++ 6.0 build (period-correct fallback)
third_party/      <- you place mbedTLS here (see below)
assets/           <- cacert.pem ships next to the EXE
```

## Layered design

```
            +---------------------------------------------+
   UI thread|  ui.c  (window, RichEdit, owner-drawn paint) |
            +----------------^----------------------------+
                             | PostMessage(WM_AGENT_*)
            +----------------+----------------------------+
 worker     |  worker.c  (one request thread, never touches GUI)
 thread     +----------------^----------------------------+
                             | callbacks (on_token / on_done)
            +----------------+----------------------------+
            |  agent.c   session + OpenAI-compatible body  |
            +----------------^----------------------------+
            |  http.c    HTTP/1.1 + SSE framing            |
            +----------------^----------------------------+
            |  net.c     Winsock2 TCP + mbedTLS handshake  |
            +---------------------------------------------+
```

The single most important stability rule: **only the UI thread touches
GUI/GDI objects.** The worker thread does blocking network/TLS work and
reports progress exclusively through `PostMessage`. This is what keeps the
window responsive (the ECDHE handshake alone can take 1-2s on a Pentium)
and avoids the cross-thread GDI corruption that plagues naive Win9x apps.

## Build prerequisites

### 1. Get mbedTLS

Download a mbedTLS 3.x release and unpack it so the layout is:

```
third_party/mbedtls/include/mbedtls/*.h
third_party/mbedtls/library/*.c
```

> Note on versions: the makefiles list the mbedTLS object files for a 3.x
> release. If you use a different version and a listed source file doesn't
> exist (or a new one is required), adjust the `TLS_OBJS` list in the
> makefile. The `mbedtls_config.h` we ship is what trims the library down
> to a TLS-1.2 client with the cipher suites modern endpoints negotiate.

### 2. Pick a compiler

**Open Watcom C/C++ (recommended).** Actively maintained, targets Win9x
cleanly, good C99 support. Install it and open a Watcom build shell.

**Visual C++ 6.0 (fallback).** The native Win9x-era toolchain; its static
CRT (`/MT`) links with no NT-only imports. Most "period-correct" option.

Both produce a Win32 PE that runs on Win95/98/Me. (Modern MSVC is **not**
usable — its CRT calls `EncodePointer`, `GetTickCount64`, etc., which don't
exist on Win9x and crash at load.)

### 3. Get a CA bundle

The TLS layer verifies server certificates against a CA root bundle. For a
**single-file EXE**, the bundle is compiled into the binary. Generate the
embedded header before building a release:

```
python tools/embed_ca.py cacert.pem > src/cacert_data.h
```

Download the current Mozilla CA bundle as PEM first (e.g. the `cacert.pem`
published by the curl project). The repo ships an **empty** `cacert_data.h`
placeholder so the project compiles out of the box; with an empty bundle,
TLS verification fails until you embed real roots (or use the file refresh
path below).

**Updating roots without rebuilding:** CA roots expire. If a `cacert.pem`
exists next to the EXE at runtime, it is loaded *in addition* to the
embedded bundle. So you can ship a single EXE and, years later, drop a
fresh `cacert.pem` beside it instead of recompiling. As a last resort,
*Tools → Allow insecure TLS* disables verification (with a loud status-bar
warning); avoid it.

## Building

### Open Watcom

```
wmake -f Makefile.wat
```

### Visual C++ 6.0

```
nmake -f Makefile.vc6
```

Both emit `agent.exe` in the project root and intermediate objects under
`build/`. `wmake -f Makefile.wat clean` (or the nmake equivalent) removes
build artifacts.

## Running

1. Copy `agent.exe` to the Win9x machine (or VM). With a CA bundle
   embedded at build time, **that single file is all you need** — no
   `cacert.pem` required alongside it.
2. On Win95 only: install the **Winsock 2 Update** (`w95ws2setup.exe`) and
   the **RichEdit / common controls** redistributable if `riched20.dll` is
   absent. Win98/Me already include both.
3. Launch, open **Tools → Providers / API Keys**, pick a provider, paste
   your API key, click **Save**.
4. Type a message; **Send** or **Ctrl+Enter**. Responses stream in and
   render as Markdown. **New Chat** clears the session; the provider
   dropdown in the toolbar switches vendors live.

On first run, `agent.ini` is created next to the EXE to store your settings
(it is generated, not a distribution dependency). The API key is stored
XOR+hex obfuscated there (not real encryption — Win9x has no keystore —
just to keep it out of plain sight).

> Single-file note: the EXE links the CRT statically (`/MT` on VC6) so
> there is no runtime DLL to ship. `riched20.dll` and the common controls
> are part of Win98/Me. `agent.ini` is created at runtime. An external
> `cacert.pem`, if present, is an optional refresh source — never required.

## Switching / adding providers

Most vendors are OpenAI `/chat/completions`-compatible, so a provider is
pure configuration: `host`, `port`, `path`, `model`, `api_key`, `stream`.
Built-in defaults (DeepSeek, OpenAI, Moonshot, Zhipu) are created on first
run with empty keys. Edit them, or add a new `[provider.<id>]` section to
`agent.ini` by hand:

```ini
[general]
active=deepseek

[provider.deepseek]
label=DeepSeek
host=api.deepseek.com
port=443
path=/chat/completions
model=deepseek-chat
stream=1
api_key=<set via the Settings dialog>
```

## Testing on emulated / real hardware

Recommended: **86Box** or **PCem** (cycle-accurate, exposes real old-CPU
timing) running **Windows 98 SE**. VMware/VirtualBox also work for
functional testing.

Things worth checking specifically on Win9x:

- **TLS handshake success** against your provider — this is the make-or-break
  step. If it fails, the status bar shows the mbedTLS diagnostic (cert
  verify vs. cipher mismatch vs. timeout).
- **Long-running GDI leak watch** — leave it open through many turns and
  confirm the GDI resource count is stable (Win9x has a small 16-bit GDI
  heap; every Pen/Brush/Font in the self-drawn code is paired with a
  delete, but old hardware is where leaks surface).
- **Low-memory behavior** (32–64 MB): `session_trim` bounds history to 40
  messages to cap RAM on long chats.
- **Network recovery**: disconnect mid-stream; the worker should surface a
  timeout/IO error and the UI should return to Ready, not hang.

## Known limitations

- **Emoji / rare glyphs** won't render without a font that has them; on a
  Chinese Win9x (CP936/GBK) normal CJK text displays fine.
- **TLS 1.3** is off by default (TLS 1.2 is enough for current providers
  and lighter on old CPUs). Enable it in `mbedtls_config.h` if a provider
  ever requires it.
- **Entropy**: Win9x has no modern OS RNG; the PRNG is seeded from mbedTLS
  entropy + pid + tick. Adequate for a client whose security rests on
  verifying the server certificate, but documented here for honesty.
- **Tool/function calling** is not implemented — this is a chat client.
  The agent layer is structured to add it later.

## Fallback if user-space TLS can't be made to work

If a specific provider or a specific Win95 box refuses to complete the
mbedTLS handshake, run a TLS-terminating proxy (e.g. `stunnel`) on a modern
machine on the LAN and point a plain-HTTP provider profile at it. This
trades "pure Win9x" for guaranteed connectivity. The net/http layers are
unchanged; only `host`/`port` and the `stream` plaintext path differ.

[mbedTLS]: https://github.com/Mbed-TLS/mbedtls
