cmake_minimum_required(VERSION 3.16)

project(VitaTube C)

if(NOT DEFINED ENV{VITASDK})
    message(FATAL_ERROR "VITASDK no esta configurado")
endif()

include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

# Reserva espacio en el segmento 0 para los metadatos de SCE inyectados por vita-elf-create
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--defsym,__sce_headroom=0x8000")
# src/player/threads.c and src/player/format.c
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--wrap=pthread_create -Wl,--wrap=sceAudioOutOutput -Wl,--wrap=vsnprintf")

set(VITA_APP_NAME "VitaTube")
set(VITA_TITLEID "VTTB00001")
set(VITA_VERSION "00.35")

add_executable(${PROJECT_NAME}
    src/main.c
    src/log.c
    src/debugnet_stub.c
    src/i18n.c
    src/app.c
    src/audio.c
    src/auth/auth.c
    src/innertube/innertube.c
    src/ui/home.c
    src/ui/text.c
    src/ui/shape.c
    src/ui/svg.c
    src/ui/names.c
    src/network/http.c
    src/network/tls.c
    src/network/cJSON.c
    src/youtube/youtube.c
    src/youtube/account.c
    src/youtube/history.c
    src/player/video_player.c
    src/player/format.c
    src/player/stream_ring.c
    src/player/threads.c
)

target_compile_options(${PROJECT_NAME} PRIVATE
    -O2
    -fzero-init-padding-bits=all
)

target_include_directories(${PROJECT_NAME} PRIVATE
    src
    src/auth
    src/innertube
    src/ui
    src/network
    src/youtube
    src/player
    ${CMAKE_CURRENT_SOURCE_DIR}/build/vita-media/include
    $ENV{VITASDK}/arm-vita-eabi/include/freetype2
)

target_link_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/build/vita-media/lib
)

target_link_libraries(${PROJECT_NAME}
    vita2d
    mpv
    avfilter
    avformat
    avcodec
    swresample
    swscale
    avutil
    ass
    harfbuzz
    fribidi
    freetype
    archive
    curl
    jansson
    ssl
    crypto
    bz2
    zstd
    png16
    z
    SceVideodec_stub
    SceAudiodec_stub
    SceCodecEngine_stub
    SceGxm_stub
    SceAppMgr_stub
    SceAppUtil_stub
    ScePgf_stub
    ScePvf_stub
    SceCommonDialog_stub
    SceDisplay_stub
    SceCtrl_stub
    SceTouch_stub
    SceAudio_stub
    ScePower_stub
    SceSysmodule_stub
    SceIofilemgr_stub
    SceNet_stub
    SceNetCtl_stub
    SceHttp_stub
    SceSsl_stub
    SceRtc_stub
    SceLibKernel_stub
    SceProcessmgr_stub
    jpeg
    pthread
    m
)

# The pictures the console itself shows are drawn from assets/logo/*.svg. It only
# takes PNGs with a palette (8 bits per pixel), which is what pngquant writes.
find_program(RSVG_CONVERT rsvg-convert)
find_program(PNGQUANT pngquant)
if(NOT RSVG_CONVERT OR NOT PNGQUANT)
    message(FATAL_ERROR "rsvg-convert and pngquant are needed to draw the logo. "
        "Debian/Ubuntu: apt install librsvg2-bin pngquant. Fedora: dnf install librsvg2-tools pngquant")
endif()
set(LOGO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/assets/logo)
set(LOGO_OUT ${CMAKE_CURRENT_BINARY_DIR}/logo)
file(MAKE_DIRECTORY ${LOGO_OUT})
foreach(picture icon0 startup bg)
    add_custom_command(OUTPUT ${LOGO_OUT}/${picture}.png
        COMMAND ${RSVG_CONVERT} -o ${LOGO_OUT}/${picture}.rgba.png ${LOGO_DIR}/${picture}.svg
        COMMAND ${PNGQUANT} --force --speed 1 --output ${LOGO_OUT}/${picture}.png 256 ${LOGO_OUT}/${picture}.rgba.png
        DEPENDS ${LOGO_DIR}/${picture}.svg ${LOGO_DIR}/play.svg ${LOGO_DIR}/text.svg
        COMMENT "Drawing ${picture}.png"
        VERBATIM
    )
endforeach()

set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12")
vita_create_self(${PROJECT_NAME}.self ${PROJECT_NAME} UNSAFE NOASLR)
vita_create_vpk(${PROJECT_NAME}.vpk
    ${VITA_TITLEID}
    ${PROJECT_NAME}.self
    VERSION ${VITA_VERSION}
    NAME ${VITA_APP_NAME}
    FILE ${LOGO_OUT}/icon0.png sce_sys/icon0.png
    FILE assets/logo/play.svg assets/logo/play.svg
    FILE assets/logo/text.svg assets/logo/text.svg
    FILE assets/fonts/NotoSans-Medium.ttf assets/fonts/NotoSans-Medium.ttf
    FILE assets/fonts/NotoSans-LICENSE.txt assets/fonts/NotoSans-LICENSE.txt
    FILE assets/fonts/NotoEmoji-VitaTube.ttf assets/fonts/NotoEmoji-VitaTube.ttf
    FILE assets/fonts/NotoEmoji-LICENSE.txt assets/fonts/NotoEmoji-LICENSE.txt
    FILE assets/fonts/NotoSansThai-Medium.ttf assets/fonts/NotoSansThai-Medium.ttf
    FILE assets/fonts/NotoSansArabic-Medium.ttf assets/fonts/NotoSansArabic-Medium.ttf
    FILE assets/fonts/NotoSansHebrew-Medium.ttf assets/fonts/NotoSansHebrew-Medium.ttf
    FILE assets/fonts/NotoSansDevanagari-Medium.ttf assets/fonts/NotoSansDevanagari-Medium.ttf
    FILE assets/fonts/NotoSansScripts-LICENSE.txt assets/fonts/NotoSansScripts-LICENSE.txt
    FILE assets/certs/google-roots.pem assets/certs/google-roots.pem
    FILE ${LOGO_OUT}/bg.png sce_sys/livearea/contents/bg.png
    FILE ${LOGO_OUT}/startup.png sce_sys/livearea/contents/startup.png
    FILE assets/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
)
