# SkyCord
WIP Discord Client for Switch 1 & 2

> [!WARNING]
>
> All 3rd-party clients are technically against Discord's ToS. while this app pretends to be Discord as much as possible. there is still a risk to using this software.

## Current Features

- Log in with your email or phone number and password, with two-factor authentication
- Sending messages
- Reactions under messages
- Sending screenshots and video clips from the console's album
- Playing videos in chat on the console's hardware video decoder
- Voice support

## Building

Clone with the Lucide and Twemoji submodules (`git clone --recursive`, or `git submodule update --init` in an
existing clone), install the Switch 2 devkit ([ounce-devkit](https://github.com/ouncebrew/ounce-devkit)), then run:

```sh
make
```

The first `make` also downloads and cross-builds the voice libraries (libdave, MLS++ and OpenSSL) into
`.voice-deps/` with `tools/voice/build_deps.sh`. That needs `cmake`, `ninja`, `perl` and `curl`, and the Opus
portlib from devkitPro (`switch-libopus`). Later builds reuse them.

The fonts and icons are built in from `data/assets.bin`. After changing the font or icon lists in
`tools/pack_assets.py`, regenerate it with `python3 tools/pack_assets.py` (it needs
`pip install cairosvg fonttools pillow` to draw the icons and cut down the backup fonts).

## Signing in

Log in with your Discord email (or phone number) and password.

If your account has two-factor authentication, choose an
authenticator app code, a text message code or a backup code next.
