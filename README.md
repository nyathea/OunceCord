# OunceCord
WIP Discord Client for Switch 2 (KaiHEN)

> [!WARNING]
>
> All 3rd-party clients are technically against Discord's ToS. while this app pretends to be Discord as much as possible. there is still a big risk to using this.

## Current Features

- Log in with your email or phone number and password, with two-factor authentication
- Log in by scanning a QR code with the Discord app
- Sending messages
- Reactions under messages
- Sending screenshots and video clips from the console's album
- Playing videos in chat on the console's hardware video decoder
- Voice support
- Dictation: speak a message into the console's microphone (whisper.cpp, on the GPU)
- Speed boost: faster CPU, GPU and memory clocks (through `clkrst`) only while dictating, sending a file or playing
  a video, then the system's clocks again. Settings > Experimental turns it off. Clocks that the ovrclock
  plugin holds for the running game are left to it.

## Building

Clone with the Lucide and Twemoji submodules (`git clone --recursive`, or `git submodule update --init` in an
existing clone), install the Switch 2 devkit ([ounce-devkit](https://github.com/ouncebrew/ounce-devkit)), then run:

```sh
make
```

The first `make` also downloads and cross-builds the voice libraries (libdave, MLS++ and OpenSSL) into
`.voice-deps/` with `tools/voice/build_deps.sh`. That needs `cmake`, `ninja`, `perl` and `curl`, and the Opus
portlib from devkitPro (`switch-libopus`). Later builds reuse them.

It also builds FFmpeg (for videos, into `.media-deps/`) and whisper.cpp (for dictation, into `.speech-deps/`).
whisper.cpp's GPU backend compiles its shaders with `glslc`: install it with `brew install shaderc` (macOS) or
`apt install glslc` (Debian/Ubuntu).

The fonts and icons are built in from `data/assets.bin`. After changing the font or icon lists in
`tools/pack_assets.py`, regenerate it with `python3 tools/pack_assets.py` (it needs
`pip install cairosvg fonttools pillow` to draw the icons and cut down the backup fonts).

## Signing in

Log in with your Discord email (or phone number) and password, or scan the QR code with the Discord mobile app.

If your account has two-factor authentication, choose an
authenticator app code, a text message code or a backup code next.

## Third-party code

Videos are read and their sound decoded by [FFmpeg](https://ffmpeg.org/) 7.1, under the
[LGPL 2.1](https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html): only its LGPL parts are built (no GPL or
non-free code). The normal `make` downloads the pinned FFmpeg source, checks it, and builds it into
`.media-deps` with `tools/ffmpeg/build.sh` (configure options there); `tools/ffmpeg/horizon.patch`, from
[KaiVideo](https://github.com/mizuiroame/kaivideo) (MIT), lets it target the Switch. FFmpeg is linked
statically: to use a modified FFmpeg, change its version, source or options in `tools/ffmpeg/build.sh` and run
`make` again, which rebuilds FFmpeg and relinks OunceCord against it.

Dictation uses [whisper.cpp](https://github.com/ggml-org/whisper.cpp) (MIT) v1.9.6, built by the normal `make`
with `tools/whisper/build.sh` into `.speech-deps`. It runs on the GPU through ggml's Vulkan backend on OunceVK, built with Khronos's
[Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) and [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers) (Apache 2.0 / MIT). Its speech models (OpenAI's Whisper, MIT) are not part of the
app: they are downloaded from [Hugging Face](https://huggingface.co/ggerganov/whisper.cpp) to
`sdmc:/switch/OunceCord/models` the first time they are needed, and checked against their SHA-256.

Emoji names and categories come from GitHub's [gemoji](https://github.com/github/gemoji) (MIT), packed into `data/assets.bin`; emoji images are [Twemoji](https://github.com/jdecked/twemoji) v15.1.0 (graphics CC-BY 4.0), built in from the `third_party/twemoji` submodule.

Voice uses [libdave](https://github.com/discord/libdave) (MIT) for DAVE, with
[MLS++](https://github.com/cisco/mlspp) (BSD-2-Clause), [nlohmann/json](https://github.com/nlohmann/json) (MIT) and [OpenSSL](https://www.openssl.org/) 3 (Apache 2.0),
and [Opus](https://opus-codec.org/) (BSD-3-Clause) from devkitPro's portlibs.

Icons are from [Lucide](https://github.com/lucide-icons/lucide) (ISC), in the `third_party/lucide` submodule.
The font is [Open Sans](https://github.com/googlefonts/opensans) (SIL Open Font License 1.1). Symbols and
"fancy" letters it lacks come from cut-down copies of [DejaVu Sans](https://dejavu-fonts.github.io/)
(Bitstream Vera license), [Noto Sans Math](https://github.com/notofonts/math) and
[Noto Sans Symbols](https://github.com/notofonts/symbols) (both SIL Open Font License 1.1), in `font/fallback`
with their licenses.
