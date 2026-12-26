# Building from source

## Requirements

- [VitaSDK](https://vitasdk.org), with the `VITASDK` environment variable set
- CMake 3.16 or newer, and Make or Ninja
- `rsvg-convert` and `pngquant`, which draw the icon and the LiveArea pictures (Debian and Ubuntu: `librsvg2-bin` and `pngquant`, Fedora: `librsvg2-tools` and `pngquant`)
- The VitaSDK packages linked in `CMakeLists.txt`, among them vita2d, curl, OpenSSL, libass, HarfBuzz, FriBidi, FreeType, libarchive, bzip2, zstd, libpng, zlib and libjpeg-turbo

Prebuilt headers and static libraries for libmpv (with GXM rendering), FFmpeg and Jansson are included in `build/vita-media/`.

## Build

From the repository root:

```bash
cmake -B build -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake"
cmake --build build -j4
```

The result is `build/VitaTube.vpk`.

To clean a previous build, do not delete `build/vita-media/`. The build cannot link without it.

## Changing the logo

The logo is made of SVG files in `assets/logo/`, which can be edited in Inkscape or a text editor. The console itself only takes PNGs for its home screen, so the build makes those from the SVGs. Inside the app, the SVGs are drawn directly.

| File | Contents |
|---|---|
| `play.svg` | The play button. Used by the app, the icon and the start button |
| `text.svg` | The name, as outlines. Used by the app, the icon and the start button |
| `icon0.svg` | Icon on the home screen, 128 x 128, shown as a circle |
| `startup.svg` | Start button on the LiveArea page, 280 x 158 |
| `bg.svg` | Background of the LiveArea page, 840 x 500. The start button covers the middle |

`icon0.svg` and `startup.svg` only place `play.svg` and `text.svg` on a background, as linked images. A change to one of those two shows up everywhere; to move or resize them, edit the picture in question, or for the loading screen the `SPLASH_` values in `src/ui/home.c`. Keep the links relative and the page sizes as they are.

`play.svg` and `text.svg` have to stay simple, because the app's SVG reader (NanoSVG) knows shapes, paths and gradients, but no text, linked images, masks or filters.

## Deploying over FTP

After the VPK has been installed once, `deploy.sh` can update the console: it rebuilds, copies `eboot.bin` and the LiveArea assets over FTP, and restarts the app through VitaCompanion.

```bash
VITA_IP=<address of your Vita> ./deploy.sh
```

The script expects the repository at `/workspace` and an already configured `build/` folder. It does not copy the fonts, so install a new VPK if those change.

## Common build errors

If CMake reports that `VITASDK` is not set, or cannot find `mpv`, `avcodec` or `jansson`: export `VITASDK`, install the VitaSDK packages above, and check that `build/vita-media/include` and `build/vita-media/lib` exist.
