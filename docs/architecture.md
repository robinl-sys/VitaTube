# How it works

```text
vita2d interface (src/ui/)
   ├── Sign-in (src/auth/)                       -->  Google OAuth 2.0 device flow
   ├── Feeds, search, Shorts, comments           -->  YouTube InnerTube API
   ├── History and watch time                    -->  youtube.com/api/stats/{playback,watchtime}
   ├── Parallel HLS download and MPEG-TS muxer   -->  libcurl and OpenSSL
   └── Playback (src/player/)                    -->  libmpv (GXM), FFmpeg, SceVideodec
```

## Account and data

- Sign-in uses the OAuth 2.0 device flow, so no password is typed on the console. Access tokens are renewed automatically.
- Metadata, feeds, comments and history sync go straight to YouTube InnerTube (`src/innertube/`).
- Watched time is reported for videos, live streams and Shorts, so it shows up in the account's history on other devices.

## Playback and performance

- HLS manifests and segments are downloaded with libcurl over a 4 MB `sceNet` pool. H.264 video and AAC audio are interleaved by timestamp into MPEG-TS in real time and passed to libmpv through a `vts://` protocol. In between it is kept in 32 MB of memory (`stream_ring.c`), not on the memory card; a jump out of what is held opens the stream again at the new position.
- Video is decoded in hardware (`hwdec=vita`) and drawn at 960x544. The main loop does not wait for a frame to be due (`MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME` is 0), as it would then miss changes of the screen.
- Core 0 is left for drawing. Download and muxing threads run on core 2, the threads of libmpv and FFmpeg on cores 1 and 2, and the one that hands over the sound on core 1 before all others (`threads.c`).
- When a video is closed, the log gets a line that starts with `[VideoPlayer] Playback:`, with dropped frames, stalls and drawing times.
- The app uses a 192 MB heap, a 2 MB stack and the stock clocks (444 MHz CPU, 222 MHz GPU and bus, 166 MHz crossbar).
- Live streams start at the live edge, at 480p and 30 fps for stability.

## Project layout

| Path | Contents |
|---|---|
| `CMakeLists.txt` | Build configuration (title ID `VTTB00001`) |
| `src/main.c` | Entry point, heap, stack and clock settings |
| `src/app.c` | Main loop, input and module lifecycle |
| `src/audio.c` | Interface sound effects |
| `src/i18n.c` | Translations |
| `src/log.c` | Log files |
| `src/auth/auth.c` | Google sign-in and token storage |
| `src/innertube/innertube.c` | InnerTube client |
| `src/ui/home.c` | Screens, touch and button handling, Shorts and player interface |
| `src/ui/text.c` | Text rendering: Noto Sans and Noto Emoji from `assets/fonts` (the emoji font is a cut-down copy with U+1F000 to U+1FAFF moved to U+E000), Japanese, Korean and Chinese from the system fonts |
| `src/ui/shape.c` | Layout of Thai, Arabic, Hebrew and Devanagari with HarfBuzz, drawn from a texture of its own; `text.c` puts right-to-left text into order with FriBidi |
| `src/ui/svg.c` | Draws SVG files into textures with NanoSVG (`src/ui/nanosvg/`), used for the logo |
| `src/ui/names.c` | Alphabetical order of channel names |
| `src/youtube/youtube.c` | Settings, catalogue, subscriptions, ratings, streams and thumbnail cache |
| `src/youtube/account.c` | The signed-in account: subscriptions, likes, "Watch later", name and picture |
| `src/youtube/history.c` | Local watch history |
| `src/network/http.c` | HTTP client, parallel HLS download and MPEG-TS muxer |
| `src/player/video_player.c` | libmpv player |
| `src/player/stream_ring.c` | The part of the video that is held in memory |
| `src/player/threads.c` | Which cores the threads of libmpv run on |
| `src/player/format.c` | Makes up for number formats that the C library of the Vita lacks |
| `assets/` | Logo, LiveArea files, button icons and fonts |
| `assets/logo/` | The logo as SVG, see [Changing the logo](building.md#changing-the-logo) |
| `build/vita-media/` | Prebuilt libmpv, FFmpeg and Jansson |
