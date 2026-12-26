<p align="center">
  <img src="assets/logo/play.svg" alt="VitaTube logo" width="128">
</p>

<h1 align="center">VitaTube</h1>

<p align="center">A homebrew YouTube client for the PlayStation Vita.</p>

VitaTube connects directly to YouTube, with no server of its own in between. You can browse and search, watch videos, live streams and Shorts, and optionally sign in with your Google account to get your own feed and subscriptions.

This is an unofficial, non-commercial project. It is not affiliated with YouTube or Google.

This repository is a fork of [DIGP1/VitaTube](https://github.com/DIGP1/VitaTube).

<p align="center">
  <img src="docs/screenshots/home.png" alt="Home screen" width="480">
  <img src="docs/screenshots/settings.png" alt="Settings screen" width="480">
</p>

## Features

- Home, Trending, Subscriptions, Shorts, search with suggestions, comments and channel pages
- Hardware-accelerated playback up to 720p at 60 fps, including live streams
- Shorts in a normal view or rotated to fill the whole screen
- Google sign-in with a code you enter on your phone or PC; subscriptions, likes, Watch later and watch history are those of your account
- Buttons and touch controls
- Videos resume where you left them
- Interface in English, German, Spanish, Portuguese, French, Italian, Russian and Japanese

### What this fork changes

- Larger, easier to read text with two videos per row, and bigger sidebar icons
- Smooth touch scrolling, with an option to turn off the rear touch pad
- A region setting for Trending and the signed-out Home feed
- Confirm and back buttons follow the console's setting (relevant for Japanese consoles)
- Smoother playback, above all at 60 fps, with the video kept in memory instead of on the memory card
- Thumbnails are cached on the memory card
- A redesigned player with larger buttons, real suggested videos, autoplay and a left-handed mode
- A search screen with a phone-like keyboard for each language, within reach of the thumb on the right or on the left
- Pages for your subscribed channels, with quick scrolling by letter, and for your playlists
- Subscribing, liking and saving to Watch later change your YouTube account, not just the console
- Lists to pick the region and display language from
- Titles in Korean, Chinese, Thai, Arabic, Hebrew and Hindi, and with emoji
- Settings in groups, a clock and a battery symbol
- Improved translations, especially German
- Timestamped logs from the last three runs

## Installation

Download `VitaTube.vpk` from the [releases of this fork](https://github.com/robinl-sys/VitaTube/releases), or [build it yourself](docs/building.md).

1. Copy `VitaTube.vpk` to your Vita and install it with VitaShell.
2. Connect the Vita to Wi-Fi and check that its date and time are correct.
3. Start VitaTube. To sign in, open Settings and choose "Account".

## Documentation

- [Controls](docs/controls.md)
- [Building from source](docs/building.md)
- [How it works](docs/architecture.md)
- [Stored data, logs and troubleshooting](docs/troubleshooting.md)
- [More screenshots](docs/screenshots.md)

## Credits

VitaTube was created by the authors of [DIGP1/VitaTube](https://github.com/DIGP1/VitaTube). It is built with [VitaSDK](https://vitasdk.org), [vita2d](https://github.com/xerpi/vita2d), [libmpv](https://mpv.io/), [FFmpeg](https://ffmpeg.org/), [libcurl](https://curl.se/libcurl/), [OpenSSL](https://www.openssl.org/), [Jansson](https://digip.org/jansson/), [cJSON](https://github.com/DaveGamble/cJSON) and [NanoSVG](https://github.com/memononen/nanosvg). The interface font is Noto Sans, with its Thai, Arabic, Hebrew and Devanagari versions, and emoji come from Noto Emoji, all under the SIL Open Font License ([Noto Sans](assets/fonts/NotoSans-LICENSE.txt), [other scripts](assets/fonts/NotoSansScripts-LICENSE.txt), [Noto Emoji](assets/fonts/NotoEmoji-LICENSE.txt)). [HarfBuzz](https://harfbuzz.github.io/) and [FriBidi](https://github.com/fribidi/fribidi) lay out these scripts.
