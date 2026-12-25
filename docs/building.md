# Building from source

## Requirements

- [VitaSDK](https://vitasdk.org), with the `VITASDK` environment variable set
- CMake 3.16 or newer, and Make or Ninja
- The VitaSDK packages linked in `CMakeLists.txt`, among them vita2d, curl, OpenSSL, libass, HarfBuzz, FriBidi, FreeType, libarchive, bzip2, zstd, libpng, zlib, libjpeg-turbo and debugnet

Prebuilt headers and static libraries for libmpv (with GXM rendering), FFmpeg and Jansson are included in `build/vita-media/`.

## Build

From the repository root:

```bash
cmake -B build -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake"
cmake --build build -j4
```

The result is `build/VitaTube.vpk`.

To clean a previous build, do not delete `build/vita-media/`. The build cannot link without it.

## Deploying over FTP

After the VPK has been installed once, `deploy.sh` can update the console: it rebuilds, copies `eboot.bin` and the LiveArea assets over FTP, and restarts the app through VitaCompanion.

```bash
VITA_IP=<address of your Vita> ./deploy.sh
```

The script expects the repository at `/workspace` and an already configured `build/` folder. It does not copy the fonts, so install a new VPK if those change.

## Common build errors

If CMake reports that `VITASDK` is not set, or cannot find `mpv`, `avcodec` or `jansson`: export `VITASDK`, install the VitaSDK packages above, and check that `build/vita-media/include` and `build/vita-media/lib` exist.
