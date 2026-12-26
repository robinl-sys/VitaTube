#include <string.h>
#include <vita2d.h>
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/kernel/processmgr.h>
#include "app.h"
#include "log.h"
#include "i18n.h"
#include "home.h"
#include "http.h"
#include "tls.h"
#include "youtube.h"
#include "history.h"
#include "audio.h"
#include "video_player.h"

static int running = 1;

/* The UI code treats CROSS as confirm and CIRCLE as back. Where the console
 * is set up the other way round, swap the two before the UI sees them. */
static unsigned int apply_enter_button(unsigned int buttons)
{
    unsigned int ox = buttons & (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE);
    if (!i18n_enter_is_circle() ||
        ox == 0 || ox == (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE)) {
        return buttons;
    }
    return buttons ^ (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE);
}

/* vita2d starts every frame at the beginning of its memory for shapes, though
 * the GPU may still be reading the previous two frames from there. Reading
 * half overwritten shapes can crash it, so three frames take turns. */
#define FRAME_POOL_BYTES (1024 * 1024)
#define FRAME_POOLS 3

static void use_own_frame_pool(void)
{
    static unsigned int frame;
    frame = (frame + 1) % FRAME_POOLS;
    if (frame) vita2d_pool_malloc(frame * FRAME_POOL_BYTES);
}

void app_init(void)
{
    vita2d_init_advanced(FRAME_POOLS * FRAME_POOL_BYTES);
    vita2d_set_clear_color(RGBA8(20, 20, 28, 255));
    home_show_splash();
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_BACK, SCE_TOUCH_SAMPLING_STATE_START);
    int http_result = http_init();
    int log_result = vt_log_init();
    vt_tls_init();

    if (log_result >= 0) {
        vt_log(VT_LOG_INFO, "[VitaTube] Inicio de la aplicacion");
        vt_log(VT_LOG_INFO, "[HTTP] Inicializacion: %d", http_result);
    }

    if (http_result < 0) {
        vt_log(VT_LOG_ERROR, "[HTTP] Fallo al inicializar: %d", http_result);
    }

    i18n_init();
    audio_init();
    video_player_init();
    history_init();
    youtube_init();
    home_init();
}

void app_run(void)
{
    SceCtrlData pad;
    SceTouchData touch;
    SceTouchData touch_back;
    unsigned int previous_buttons = 0;

    while (running) {
        memset(&pad, 0, sizeof(pad));
        memset(&touch, 0, sizeof(touch));
        memset(&touch_back, 0, sizeof(touch_back));
        sceCtrlPeekBufferPositive(0, &pad, 1);
        if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1) <= 0) {
            touch.reportNum = 0;
        }
        if (sceTouchPeek(SCE_TOUCH_PORT_BACK, &touch_back, 1) <= 0) {
            touch_back.reportNum = 0;
        }
        unsigned int pressed = pad.buttons & ~previous_buttons;
        previous_buttons = pad.buttons;

        home_update(apply_enter_button(pressed), &touch, &touch_back);

        vita2d_start_drawing();
        use_own_frame_pool();
        vita2d_clear_screen();

        home_draw();

        vita2d_end_drawing();
        vita2d_swap_buffers();
    }
}

void app_shutdown(void)
{
    vt_log(VT_LOG_INFO, "[VitaTube] Cerrando aplicacion");
    video_player_shutdown();
    home_shutdown();
    youtube_shutdown();
    history_shutdown();
    audio_shutdown();
    vt_log_finish();
    http_shutdown();
    vita2d_fini();
}
