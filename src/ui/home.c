#include <vita2d.h>
#include <psp2/rtc.h>
#include <psp2/power.h>
#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/touch.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>
#include "log.h"
#include "i18n.h"
#include "home.h"
#include "button_icons_data.h"
#include "youtube.h"
#include "account.h"
#include "names.h"
#include "innertube.h"
#include "history.h"
#include "audio.h"
#include "video_player.h"
#include "text.h"
#include "svg.h"

#define CARD_COLUMNS 2
#define CARD_ROWS 2
/* Grid geometry: two 16:9 cards per row. The focused row is scrolled fully
 * into view, the other one peeks in. */
#define GRID_X 76.0f
#define GRID_TOP 84.0f
#define GRID_BOTTOM 514.0f
#define CARD_W 424.0f
#define CARD_H 238.0f
#define CARD_PITCH_X 442.0f
#define CARD_PITCH_Y 316.0f
/* all channels: three in a row, two rows on the screen */
#define CHANNEL_COLUMNS 3
#define CHANNEL_PITCH_X 276.0f
#define CHANNEL_PITCH_Y 213.0f
#define SHELF_CARD_W 206.0f
#define SHELF_CARD_H 270.0f
#define SHELF_PITCH_X 220.0f
/* The video grid is one tall page: rows of CARD_PITCH_Y, with the Shorts shelf
 * (if any) after the first row. GRID_ORIGIN is its screen y when unscrolled. */
#define GRID_ORIGIN 88.0f
#define GRID_VIEW_H 426.0f
#define SHELF_BLOCK_H 376.0f
#define ROW_VISIBLE_H 310.0f
#define SHELF_VISIBLE_H 370.0f
/* The pages 0 to 5 (active_view), and two lists that are shown on top of the
 * subscriptions and the library. */
#define SIDEBAR_CHANNELS 6
#define SIDEBAR_PLAYLISTS 7
#define SIDEBAR_ITEMS 8
/* The account picture above them. It opens the account window, not a page. */
#define SIDEBAR_ACCOUNT SIDEBAR_ITEMS
/* The search bar beside the picture, reached from there or from the first row. */
#define SIDEBAR_SEARCH (SIDEBAR_ITEMS + 1)
#define ONLINE_VIDEO_CAPACITY 96
#define FEED_FETCH_CAPACITY 24
#define THUMBNAIL_BUFFER_SIZE 131072


typedef enum BtnIconId {
    BTN_ICON_CROSS = 0,
    BTN_ICON_CIRCLE,
    BTN_ICON_TRIANGLE,
    BTN_ICON_SQUARE,
    BTN_ICON_DPAD,
    BTN_ICON_SELECT,
    BTN_ICON_START,
    BTN_ICON_L,
    BTN_ICON_R,
    BTN_ICON_COUNT
} BtnIconId;

static vita2d_texture *s_btn_icons[BTN_ICON_COUNT] = {0};
static vita2d_texture *s_ui_icons[UI_ICON_COUNT] = {0};

static const struct {
    const unsigned char *png_data;
    const char *name;
    float crop_x;
    float crop_y;
    float crop_w;
    float crop_h;
    float size_mult;
} s_btn_icon_meta[BTN_ICON_COUNT] = {
    { btn_icon_equis_png,         "equis",         8.0f,  8.0f, 48.0f, 48.0f, 1.00f },
    { btn_icon_circulo_png,       "circulo",       8.0f,  8.0f, 48.0f, 48.0f, 1.00f },
    { btn_icon_triangulo_png,     "triangulo",     0.0f,  8.0f, 48.0f, 48.0f, 1.00f },
    { btn_icon_cuadrado_png,      "cuadrado",      8.0f,  6.0f, 48.0f, 48.0f, 1.00f },
    { btn_icon_direccionales_png, "direccionales", 8.0f,  6.0f, 48.0f, 48.0f, 1.05f },
    { btn_icon_select_png,        "select",        8.0f,  6.0f, 48.0f, 48.0f, 1.25f },
    { btn_icon_start_png,         "start",         8.0f,  8.0f, 48.0f, 48.0f, 1.25f },
    { btn_icon_l_png,             "l",             4.0f, 14.0f, 60.0f, 20.0f, 0.72f },
    { btn_icon_r_png,             "r",             0.0f, 14.0f, 60.0f, 20.0f, 0.72f },
};

static int draw_ui_icon(UiIconId id, float cx, float cy, float max_size, unsigned int color)
{
    if (id < 0 || id >= UI_ICON_COUNT || !s_ui_icons[id]) return 0;
    float cw = s_ui_icon_meta[id].crop_w;
    float ch = s_ui_icon_meta[id].crop_h;
    float max_dim = (cw > ch) ? cw : ch;
    if (max_dim <= 0.0f) return 0;
    float s = max_size / max_dim;
    float dw = cw * s;
    float dh = ch * s;
    vita2d_draw_texture_tint_part_scale(
        s_ui_icons[id],
        cx - dw * 0.5f, cy - dh * 0.5f,
        s_ui_icon_meta[id].crop_x, s_ui_icon_meta[id].crop_y,
        cw, ch, s, s, color
    );
    return 1;
}

/* The logo, drawn from its SVGs at the sizes it is shown at. */
#define LOGO_PLAY "app0:assets/logo/play.svg"
#define LOGO_TEXT "app0:assets/logo/text.svg"
#define LOGO_W 42
#define SPLASH_PLAY_W 160
#define SPLASH_TEXT_W 356
#define SPLASH_GAP 36
static vita2d_texture *s_logo, *s_splash_play, *s_splash_text;

/* On whole pixels, so that the edges stay sharp. */
static void draw_logo(const vita2d_texture *logo, float cx, float cy)
{
    if (!logo) return;
    vita2d_draw_texture(logo, floorf(cx - (float)vita2d_texture_get_width(logo) * 0.5f + 0.5f),
                        floorf(cy - (float)vita2d_texture_get_height(logo) * 0.5f + 0.5f));
}

static void draw_splash_logo(void)
{
    const float logo_cy = 236.0f;
    const float logo_x = (960 - SPLASH_PLAY_W - SPLASH_GAP - SPLASH_TEXT_W) * 0.5f;
    draw_logo(s_splash_play, logo_x + SPLASH_PLAY_W * 0.5f, logo_cy);
    draw_logo(s_splash_text, logo_x + SPLASH_PLAY_W + SPLASH_GAP + SPLASH_TEXT_W * 0.5f, logo_cy);
}

/* The first picture, shown while the rest of the app starts. */
void home_show_splash(void)
{
    if (!s_splash_play) s_splash_play = svg_load(LOGO_PLAY, SPLASH_PLAY_W);
    if (!s_splash_text) s_splash_text = svg_load(LOGO_TEXT, SPLASH_TEXT_W);
    vita2d_start_drawing();
    vita2d_clear_screen();
    vita2d_draw_rectangle(0, 0, 960, 544, RGBA8(15, 15, 15, 255));
    draw_splash_logo();
    vita2d_end_drawing();
    vita2d_swap_buffers();
}

static void free_logo(vita2d_texture **logo)
{
    if (*logo) vita2d_free_texture(*logo);
    *logo = NULL;
}

static void load_button_icons(void)
{
    if (!s_logo) s_logo = svg_load(LOGO_PLAY, LOGO_W);
    int btn_loaded = 0;
    for (int i = 0; i < BTN_ICON_COUNT; i++) {
        if (!s_btn_icons[i]) {
            vita2d_texture *tex = vita2d_load_PNG_buffer(s_btn_icon_meta[i].png_data);
            if (tex) {
                vita2d_texture_set_filters(tex, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
                s_btn_icons[i] = tex;
                btn_loaded++;
            } else {
                vt_log(VT_LOG_WARN, "[UI] No se pudo decodificar boton embebido: %s", s_btn_icon_meta[i].name);
            }
        }
    }
    int ui_loaded = 0;
    for (int i = 0; i < UI_ICON_COUNT; i++) {
        if (!s_ui_icons[i]) {
            vita2d_texture *tex = vita2d_load_PNG_buffer(s_ui_icon_meta[i].png_data);
            if (tex) {
                vita2d_texture_set_filters(tex, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
                s_ui_icons[i] = tex;
                ui_loaded++;
            } else {
                vt_log(VT_LOG_WARN, "[UI] No se pudo decodificar icono UI embebido: %s", s_ui_icon_meta[i].name);
            }
        }
    }
    vt_log(VT_LOG_INFO, "[UI] Iconos cargados: botones=%d/%d ui=%d/%d",
           btn_loaded, BTN_ICON_COUNT, ui_loaded, UI_ICON_COUNT);
}

static void free_button_icons(void)
{
    free_logo(&s_logo);
    free_logo(&s_splash_play);
    free_logo(&s_splash_text);
    for (int i = 0; i < BTN_ICON_COUNT; i++) {
        if (s_btn_icons[i]) {
            vita2d_free_texture(s_btn_icons[i]);
            s_btn_icons[i] = NULL;
        }
    }
    for (int i = 0; i < UI_ICON_COUNT; i++) {
        if (s_ui_icons[i]) {
            vita2d_free_texture(s_ui_icons[i]);
            s_ui_icons[i] = NULL;
        }
    }
}
static unsigned int selected_row;
static unsigned int selected_column;
static unsigned int content_offset;
static float scroll_px;    /* current position in the grid page */
static float scroll_vel;   /* pixels per frame, for the fling after a drag */
static unsigned int selected_sidebar;
static unsigned int active_view;
/* Settings: groups on the left, the entries of the selected one on the right. */
enum { SETTINGS_PLAYBACK, SETTINGS_REGION, SETTINGS_ACCOUNT, SETTINGS_CONTROLS, SETTINGS_GROUPS };
typedef enum {
    SETTING_QUALITY, SETTING_AUTOPLAY,
    SETTING_LANGUAGE, SETTING_REGION, SETTING_CLOCK,
    SETTING_LEFT_HANDED, SETTING_LEFT_KEYBOARD, SETTING_REAR_TOUCH
} Setting;
static const struct {
    I18nStrId title;
    unsigned int count;
    Setting settings[6];
} settings_groups[SETTINGS_GROUPS] = {
    { STR_SET_CAT_PLAYBACK, 2, { SETTING_QUALITY, SETTING_AUTOPLAY } },
    { STR_SET_CAT_REGION, 3, { SETTING_LANGUAGE, SETTING_REGION, SETTING_CLOCK } },
    { STR_SET_CAT_ACCOUNT, 0, { 0 } },      /* opens the account window */
    { STR_SET_CAT_CONTROLS, 3, { SETTING_LEFT_HANDED, SETTING_LEFT_KEYBOARD, SETTING_REAR_TOUCH } },
};
static unsigned int settings_group = 0;
static unsigned int selected_setting = 0;
static int settings_in_group = 0;       /* the right side has the focus */
#define SETTINGS_TOP 100.0f
#define SETTINGS_ROW_H 48.0f
#define SETTINGS_PITCH 56.0f
#define SETTINGS_LEFT_X 76.0f
#define SETTINGS_LEFT_W 250.0f
#define SETTINGS_RIGHT_X 350.0f
#define SETTINGS_RIGHT_W 584.0f
static unsigned int player_active;
static volatile int player_state;
static int player_thread = -1;
static char player_response[HTTP_RESPONSE_MAX];
static char player_url[4096];
static char player_audio_url[4096];
static char player_video_id[32];
static char player_video_title[128];
static char player_video_author[64];
static char player_video_published[48];
static unsigned int player_video_duration;
static unsigned int player_quality;
static unsigned int player_volume = 80;
static unsigned int player_fullscreen = 1;
static unsigned int player_overlay_timer = 0;
static unsigned int player_side_tab = 0;

/* Secciones y controles del reproductor estilo YouTube TV */
enum PlayerFocusSection {
    PLAYER_FOCUS_SEEKBAR = 0,
    PLAYER_FOCUS_CONTROLS = 1,
    PLAYER_FOCUS_CAROUSEL = 2
};

enum PlayerCtrlButton {
    PLAYER_BTN_AVATAR = 0,
    PLAYER_BTN_DESC = 1,
    PLAYER_BTN_SUBS = 2,
    PLAYER_BTN_PREV = 3,
    PLAYER_BTN_PLAY = 4,   /* Boton central enfocado por defecto */
    PLAYER_BTN_NEXT = 5,
    PLAYER_BTN_LIKE = 6,
    PLAYER_BTN_DISLIKE = 7,
    PLAYER_BTN_COMMENTS = 8,
    PLAYER_BTN_SAVE = 9,
    PLAYER_BTN_SETTINGS = 10,
    PLAYER_BTN_COUNT = 11
};

typedef struct { float x, y, w, h; } PlayerRect;

static int player_focus_section = PLAYER_FOCUS_CONTROLS;
static int player_focus_btn = PLAYER_BTN_PLAY;
static int player_carousel_idx = 0;
static float player_carousel_scroll = 0.0f; /* suggestion column, pixels */
static float player_list_target = 0.0f;
static int player_show_desc = 0;
static int player_show_comments = 0;
static int player_show_channel_card = 0;
static int player_channel_card_btn = 0;
static YoutubeChannelBrief player_channel_brief;
static int player_show_settings = 0;

/* Estado de la vista completa de Canal de YouTube (estilo YouTube TV) */
typedef enum {
    CH_SEC_HEADER = 0,
    CH_SEC_LIVE,
    CH_SEC_VIDEOS_TOP,
    CH_SEC_POSTS,
    CH_SEC_SHORTS,
    CH_SEC_MORE_VIDEOS
} ChannelSectionType;

typedef struct ChannelSection {
    ChannelSectionType type;
    unsigned int start_idx;
    unsigned int count;
} ChannelSection;

#define CHANNEL_MAX_SECTIONS 20
#define CHANNEL_IMG_BUF_SIZE (196 * 1024)

static int channel_view_active = 0;
static volatile int channel_worker_state = 0; /* 0=idle, 1=page, 2=page_ready, 3=img_dl, 4=img_ready, -1=err */
static volatile int channel_worker_cancel = 0;
static SceUID channel_thread = -1;
static char channel_req_id[48] = {0};
static char channel_req_name[96] = {0};
static YoutubeChannelPage channel_page;
static vita2d_texture *channel_banner_tex = NULL;
static vita2d_texture *channel_avatar_tex = NULL;
static vita2d_texture *channel_live_thumbs[CHANNEL_MAX_LIVE];
static vita2d_texture *channel_video_thumbs[CHANNEL_MAX_VIDEOS];
static vita2d_texture *channel_post_thumbs[CHANNEL_MAX_POSTS];
static vita2d_texture *channel_short_thumbs[CHANNEL_MAX_SHORTS];
static unsigned char channel_img_buf[CHANNEL_IMG_BUF_SIZE];
static int channel_img_bytes = 0;
static int channel_img_kind = 0; /* 1=banner, 2=avatar, 3=live, 4=video, 5=post, 6=short */
static unsigned int channel_img_idx = 0;
static ChannelSection channel_sections[CHANNEL_MAX_SECTIONS];
static unsigned int channel_section_count = 0;
static unsigned int channel_focus_sec = 0;
static unsigned int channel_focus_col = 0;
static float channel_scroll;                      /* how far the page is scrolled down */
static float channel_row_x[CHANNEL_MAX_SECTIONS]; /* how far each row is scrolled right */
static float channel_row_vel;                     /* sideways fling, pixels per frame */
static int channel_follow;                        /* gliding to the selection */
static int channel_post_modal_idx = -1;
static int channel_desc_modal = 0;
static int channel_is_subscribed = 0;
static int channel_shorts_active = 0;
static unsigned int saved_feed_shorts_index = 0;
static int player_settings_selected = 0;
static int player_show_quality_list = 0;
static int player_quality_cursor = 0;
static HttpQualityOption player_quality_opts[HTTP_MAX_QUALITIES];
static int player_quality_opt_count = 0;
static int player_show_audio_list = 0;
static int player_audio_cursor = 0;
static int player_audio_scroll = 0;
static HttpAudioTrackOption player_audio_opts[HTTP_MAX_AUDIO_TRACKS];
static int player_audio_opt_count = 0;
static int player_show_sub_list = 0;
static int player_sub_cursor = 0;
static int player_sub_scroll = 0;
static YoutubeCaptionTrack player_sub_tracks[YOUTUBE_MAX_CAPTION_TRACKS];
static int player_sub_track_count = 0;
static int player_sub_active_idx = -1;
static char player_sub_active_label[64] = "";
static YoutubeSubtitleCue *player_sub_cues = NULL;
static unsigned int player_sub_cue_count = 0;
static SceUID sub_thread = -1;
static volatile int sub_worker_state = 0; /* 0=idle, 1=loading, 2=done, -1=error */
static char sub_req_url[1536] = {0};
static char sub_req_video_id[32] = {0};
static YoutubeSubtitleCue *sub_worker_cues = NULL;
static volatile unsigned int sub_worker_cue_count = 0;
static char shorts_meta_pending_id[32] = {0};
static uint64_t player_resume_ms = 0;
/* Finger on the seek bar: where it would jump to, 0..1, or -1. */
static float player_scrub = -1.0f;
static int player_is_subscribed = 0;
static int player_like_state = 0;
static int player_is_saved;             /* in "Watch later" */
/* a short message over the video */
static char player_notice[128];
static unsigned int player_notice_until;
static unsigned long player_video_views = 0;
static int player_video_is_live = 0;
static char player_error_msg[160] = {0};
static YoutubeVideo player_related_videos[12];
static unsigned int player_related_count = 0;
static unsigned int search_results_active;
static unsigned int sidebar_active;
static const char *status_message;
static int previous_touch_x = -1;
static int previous_touch_y = -1;
static unsigned int touch_wait_release = 0;

/* from top to bottom; settings sit apart at the end */
static const unsigned char sidebar_order[SIDEBAR_ITEMS] = {
    0, 1, 2, 3, SIDEBAR_CHANNELS, 4, SIDEBAR_PLAYLISTS, 5
};

static float sidebar_slot_y(unsigned int slot)
{
    return slot == SIDEBAR_ITEMS - 1 ? 485.0f : 82.0f + (float)slot * 57.0f;
}

/* The item one place further down (`step` 1) or up (-1). Going round the end
 * leads over the account picture. */
static unsigned int sidebar_neighbour(unsigned int item, int step)
{
    if (item == SIDEBAR_ACCOUNT) return sidebar_order[step > 0 ? 0 : SIDEBAR_ITEMS - 1];
    unsigned int slot = 0;
    while (slot < SIDEBAR_ITEMS - 1 && sidebar_order[slot] != item) ++slot;
    if (slot == (step > 0 ? SIDEBAR_ITEMS - 1 : 0)) return SIDEBAR_ACCOUNT;
    return sidebar_order[slot + (unsigned int)step];
}

static int sidebar_hit_index(int y)
{
    if (y < 54 || y > 540) return -1;
    for (unsigned int slot = 0; slot + 1 < SIDEBAR_ITEMS; ++slot) {
        if ((float)y < (sidebar_slot_y(slot) + sidebar_slot_y(slot + 1)) * 0.5f) {
            return sidebar_order[slot];
        }
    }
    return sidebar_order[SIDEBAR_ITEMS - 1];
}
static int keyboard_active;
static unsigned int keyboard_row;
static unsigned int keyboard_column;
static unsigned int keyboard_shift;
static unsigned int keyboard_touch_latched;
static unsigned int keyboard_target;
static char keyboard_text[128];
static char search_label[128];
static char account_username[64];
static char account_password[64];
static unsigned int account_view;
static unsigned int account_field;
static char account_confirm_password[64];
static const char *account_status;
static char search_response[HTTP_RESPONSE_MAX];
static unsigned char search_thumbnail_buffer[THUMBNAIL_BUFFER_SIZE];
static YoutubeVideo online_videos[ONLINE_VIDEO_CAPACITY];
static vita2d_texture *online_thumbnails[ONLINE_VIDEO_CAPACITY];
static unsigned int online_video_count;
static unsigned char startup_thumbnail_buffer[THUMBNAIL_BUFFER_SIZE];
static volatile unsigned int startup_thumbnail_index;
static volatile int startup_worker_state;
static volatile int startup_thumbnail_bytes;
static int startup_thread = -1;
static unsigned int startup_frame;
/* Search results, and the account's lists, which are shown the same way. */
enum { LIST_OF_SEARCH, LIST_OF_CHANNELS, LIST_OF_PLAYLISTS, LIST_OF_PLAYLIST };
#define SEARCH_LIST_CAPACITY 1200
static int search_kind;                    /* what search_videos holds */
static char search_list_id[96];            /* the open playlist */
static char search_list_more[YOUTUBE_MORE_SIZE];
static int search_list_failed;
static unsigned char search_thumb_missing[SEARCH_LIST_CAPACITY];
static YoutubeVideo search_videos[SEARCH_LIST_CAPACITY];
static vita2d_texture *search_thumbnails[SEARCH_LIST_CAPACITY];
/* the list of playlists, to go back to from one of them */
static YoutubeVideo saved_playlists[SEARCH_LIST_CAPACITY];
static char saved_playlists_more[YOUTUBE_MORE_SIZE];
static unsigned int saved_playlist_count, saved_playlist_focus;
static unsigned int search_video_count;
static unsigned int search_thumbnail_index;
static volatile int search_worker_state;
static volatile int search_thumbnail_bytes;
static int search_thread = -1;
static char search_worker_query[128];
static unsigned int loading_frame;
static int previous_back_touch_y = -1;
static unsigned int anim_tick = 0;
#define SUBS_CAPACITY 1000
static YoutubeVideo subs_videos[SUBS_CAPACITY];
static vita2d_texture *subs_thumbnails[SUBS_CAPACITY];
static unsigned char subs_thumb_missing[SUBS_CAPACITY];
static char subs_more[YOUTUBE_MORE_SIZE];
/* subscribed or unsubscribed since: load it anew when it is opened next */
static int subs_feed_stale;
static unsigned int subs_video_count = 0;
static volatile unsigned int subs_thumbnail_index = 0;
static volatile int subs_thumbnail_bytes = 0;
static unsigned char subs_thumbnail_buffer[THUMBNAIL_BUFFER_SIZE];
static volatile int subs_worker_state = 0;
static int subs_thread = -1;

/* Miniaturas de la Biblioteca (Historial) */
static vita2d_texture *history_thumbnails[ONLINE_VIDEO_CAPACITY];
static char history_thumb_ids[ONLINE_VIDEO_CAPACITY][32];
static volatile unsigned int history_thumbnail_index = 0;
static volatile int history_thumbnail_bytes = 0;
static unsigned char history_thumbnail_buffer[THUMBNAIL_BUFFER_SIZE];
static volatile int history_worker_state = 0;
static int history_thread = -1;

#define HOME_SHORTS_SHELF_COLS 4
#define HOME_SHORTS_CAPACITY 12
static YoutubeVideo home_shorts_videos[HOME_SHORTS_CAPACITY];
static vita2d_texture *home_shorts_thumbnails[ONLINE_VIDEO_CAPACITY];
static unsigned int home_shorts_count = 0;
static volatile unsigned int home_shorts_thumb_idx = 0;
static int home_shorts_thumbs_done = 0;

/* Estado de la vista vertical de YouTube Shorts (active_view == 1) */
enum ShortsFocusButton {
    SHORTS_BTN_PLAY = 0,
    SHORTS_BTN_SUBSCRIBE = 1,
    SHORTS_BTN_LIKE = 2,
    SHORTS_BTN_DISLIKE = 3,
    SHORTS_BTN_COMMENTS = 4,
    SHORTS_BTN_SHARE = 5,
    SHORTS_BTN_COUNT = 6
};

static int loaded_feed_view = -1;
static unsigned int shorts_index = 0;
static int shorts_playing_index = -1;
static int shorts_focus_btn = SHORTS_BTN_LIKE;
static int shorts_show_comments = 0;
static unsigned int shorts_comment_scroll = 0;
static int shorts_muted = 0;
static int shorts_phone_mode = 0;      /* 0=normal horizontal, 1=modo telefono rotado 90 grados */
static int shorts_phone_clockwise = 0; /* 0=giro antihorario (-90), 1=giro horario (+90) */
static vita2d_texture *s_phone_ui_tex = NULL;
static int s_phone_ui_dirty = 1;
static int shorts_touch_start_x = -1;
static int shorts_touch_start_y = -1;
static int shorts_swipe_handled = 0;

static YoutubeComment shorts_comments[12];
static unsigned int shorts_comment_count = 0;
static YoutubeCounts shorts_meta_counts, video_counts;
static volatile int shorts_meta_state = 0; /* 0=idle, 1=cargando, 2=listo */
static int shorts_meta_thread = -1;
static char shorts_meta_video_id[32] = {0};
static int shorts_meta_is_short = 0;
static char shorts_meta_channel[64] = {0};
static char shorts_meta_avatar_url[512] = {0};
static unsigned char shorts_meta_avatar_buf[65536];
static volatile int shorts_meta_avatar_bytes = 0;
static vita2d_texture *player_author_avatar_tex = NULL;

/* Precarga silenciosa en segundo plano del feed infinito de Shorts */
static YoutubeVideo shorts_prefetch_buf[24];
static unsigned int shorts_prefetch_count = 0;
static volatile int shorts_prefetch_state = 0; /* 0=idle, 1=cargando, 2=listo */
static int shorts_prefetch_thread = -1;
static int shorts_auto_advance_pending = 0;

/* Scroll infinito en segundo plano para la vista de Inicio (active_view == 0) */
static YoutubeVideo home_more_buf[24];
static unsigned int home_more_count = 0;
static volatile int home_more_state = 0; /* 0=idle, 1=cargando, 2=listo */
static int home_more_thread = -1;
static int home_more_auto_scroll_pending = 0;

/* Seguimiento de tiempo real visto para el historial de YouTube (Shorts, Videos y Directos) */
static InnerTubeWatchSession s_watch_session;
static InnerTubeWatchSession s_watch_staged_session;
static YoutubeVideo s_watch_current_video;
static int s_watch_has_video = 0;
static int s_watch_marked_local = 0;
static unsigned int s_watch_max_sec = 0;
static unsigned int s_watch_last_ping_sec = 0;
static unsigned int s_watch_playing_frames = 0;
static unsigned int s_watch_seg_start_sec = 0;
static unsigned int s_watch_last_pos_sec = 0;
static int s_watch_short_completed = 0;

static InnerTubeWatchSession s_ping_job_ws;
static unsigned int s_ping_job_start_sec = 0;
static unsigned int s_ping_job_end_sec = 0;
static int s_ping_job_final = 0;
static volatile int s_ping_busy = 0;
static int s_ping_thread = -1;

/* Estado del flujo OAuth 2.0 Device Flow en segundo plano */
static AuthDeviceCode oauth_device_code;
static volatile int oauth_worker_state = 0; /* 0=idle, 1=solicitando codigo, 2=polling token, 3=exito, -1=error */
static volatile int oauth_cancel_flag = 0;
static int oauth_thread = -1;

enum {
    SEARCH_SECTION_KEYBOARD = 0,
    SEARCH_SECTION_HISTORY = 1,
    SEARCH_SECTION_CAROUSEL = 2,
    SEARCH_SECTION_WATCH_AGAIN = 3
};

#define SEARCH_HISTORY_MAX 5
static char recent_searches[SEARCH_HISTORY_MAX][64];
static unsigned int recent_search_count = 0;
static unsigned int search_section = SEARCH_SECTION_KEYBOARD;
static unsigned int search_history_selected = 0;
static unsigned int search_carousel_selected = 0;
static unsigned int search_watch_selected = 0;
static unsigned int search_symbols_mode = 0;
static unsigned int search_shift = 0;           /* for the next letter only */
static unsigned int search_latin_keys = 0;      /* Latin letters although the language has its own */

static volatile int suggestions_worker_state = 0;
static int suggestions_thread = -1;
static char suggestions_query[128] = {0};
static char suggestions_last_fetched[128] = {0};
static char live_suggestions[5][64];
static unsigned int live_suggestions_count = 0;

static int suggestions_worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;
    while (suggestions_worker_state != -2) {
        if (suggestions_worker_state == 1) {
            char query_copy[128];
            strncpy(query_copy, suggestions_query, sizeof(query_copy) - 1);
            query_copy[sizeof(query_copy) - 1] = 0;

            if (query_copy[0] != 0) {
                char temp[5][64];
                int count = youtube_suggestions(query_copy, temp, 5);
                if (count > 0 && suggestions_worker_state == 1) {
                    for (int i = 0; i < count; i++) {
                        strncpy(live_suggestions[i], temp[i], sizeof(live_suggestions[i]) - 1);
                        live_suggestions[i][sizeof(live_suggestions[i]) - 1] = 0;
                    }
                    live_suggestions_count = (unsigned int)count;
                } else if (count <= 0 && suggestions_worker_state == 1) {
                    live_suggestions_count = 0;
                }
            } else {
                live_suggestions_count = 0;
            }
            strcpy(suggestions_last_fetched, query_copy);
            suggestions_worker_state = 0;
        }
        sceKernelDelayThread(40000);
    }
    return 0;
}

/* thumbnail decoding pauses this long after a button press or scroll step */
#define THUMB_PAUSE_FRAMES 8
static unsigned int thumb_nav_cooldown = 0;
static unsigned int thumb_decoded_this_frame = 0;

static void start_startup_request(void);
static void start_subs_request(void);
static void start_history_thumbnails(void);
static void start_short_playback(unsigned int idx);
static void switch_to_sidebar_view(unsigned int new_view);

static int can_decode_thumbnail_this_frame(void)
{
    if (player_active || channel_shorts_active) return 0;
    if (!channel_view_active && !(keyboard_active && keyboard_target == 0) &&
        active_view == 1 && !search_results_active) return 0;
    if (thumb_nav_cooldown > 0) return 0;
    if (thumb_decoded_this_frame > 0) return 0;
    if ((anim_tick % 3) != 0) return 0;
    return 1;
}

static void log_event(const char *format, ...)
{
    char buf[384];
    va_list args;

    va_start(args, format);
    vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    vt_log(VT_LOG_INFO, "[Event] %s", buf);
}

static const char *keyboard_rows[] = {
    "1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"
};

static const char *row_titles[] = {
    "Recomendados",
    "Tendencias",
    "Gaming y tecnologia"
};

static const char *sidebar_items[] = {
    "Inicio",
    "Shorts",
    "Tendencias",
    "Suscripciones",
    "Biblioteca",
    "Configuracion"
};


static void clear_thumbnails(vita2d_texture **textures)
{
    const unsigned int capacity = textures == search_thumbnails ? SEARCH_LIST_CAPACITY
        : textures == subs_thumbnails ? SUBS_CAPACITY : ONLINE_VIDEO_CAPACITY;
    unsigned int i;
    int any_freed = 0;

    for (i = 0; i < capacity; ++i) {
        if (textures[i]) {
            any_freed = 1;
            break;
        }
    }
    if (any_freed) {
        vita2d_wait_rendering_done();
        for (i = 0; i < capacity; ++i) {
            if (textures[i]) {
                vita2d_free_texture(textures[i]);
                textures[i] = NULL;
            }
        }
        vita2d_wait_rendering_done();
    }
}

static vita2d_texture *safe_load_jpeg_thumbnail(const unsigned char *buf, int bytes)
{
    if (!buf || bytes < 64) return NULL;
    vita2d_texture *tex = NULL;
    if (buf[0] == 0xFF && buf[1] == 0xD8) {
        vita2d_wait_rendering_done();
        tex = vita2d_load_JPEG_buffer(buf, (unsigned long)bytes);
        vita2d_wait_rendering_done();
        thumb_decoded_this_frame = 1;
    } else if (buf[0] == 0x89 && buf[1] == 0x50 && buf[2] == 0x4E && buf[3] == 0x47) {
        vita2d_wait_rendering_done();
        tex = vita2d_load_PNG_buffer(buf);
        vita2d_wait_rendering_done();
        thumb_decoded_this_frame = 1;
    }
    return tex;
}

static int oauth_worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;

    oauth_worker_state = 1;
    if (youtube_oauth_start(&oauth_device_code) != 0) {
        oauth_worker_state = -1;
        return 0;
    }

    oauth_worker_state = 2;
    int poll_res = youtube_oauth_poll(&oauth_device_code, &oauth_cancel_flag);
    if (poll_res == 0) {
        oauth_worker_state = 3;
    } else if (oauth_cancel_flag) {
        oauth_worker_state = 0;
    } else {
        oauth_worker_state = -1;
    }
    return 0;
}

static void stop_oauth_worker(void)
{
    if (oauth_thread >= 0) {
        oauth_cancel_flag = 1;
        sceKernelWaitThreadEnd(oauth_thread, NULL, NULL);
        sceKernelDeleteThread(oauth_thread);
        oauth_thread = -1;
    }
    oauth_cancel_flag = 0;
}

static void start_oauth_flow(void)
{
    stop_oauth_worker();
    memset(&oauth_device_code, 0, sizeof(oauth_device_code));
    oauth_worker_state = 1;
    account_status = "Solicitando codigo de vinculacion a Google...";

    oauth_thread = sceKernelCreateThread("VitaTubeOAuth", oauth_worker,
                                         0x10000100, 128 * 1024, 0, 0, NULL);
    if (oauth_thread < 0 || sceKernelStartThread(oauth_thread, 0, NULL) < 0) {
        oauth_worker_state = -1;
        account_status = "Error al iniciar el hilo de autenticacion";
        if (oauth_thread >= 0) {
            sceKernelDeleteThread(oauth_thread);
            oauth_thread = -1;
        }
    }
}

static volatile int startup_worker_cancel = 0;
static volatile int search_worker_cancel = 0;
static volatile int subs_worker_cancel = 0;
static volatile int history_worker_cancel = 0;

static int compare_titles(const void *a, const void *b)
{
    return names_compare(((const YoutubeVideo *)a)->title, ((const YoutubeVideo *)b)->title);
}

/* Fetches the next part of an account list; returns how many were added. */
static int fetch_list_part(unsigned int count)
{
    if (search_kind == LIST_OF_CHANNELS) {
        int channels = youtube_subscribed_channels(search_videos, SEARCH_LIST_CAPACITY);
        if (channels > 1) {
            qsort(search_videos, (size_t)channels, sizeof(search_videos[0]), compare_titles);
        }
        return channels;
    }
    if (search_kind == LIST_OF_PLAYLISTS) {
        return youtube_playlists(search_videos, count, SEARCH_LIST_CAPACITY, search_list_more);
    }
    return youtube_playlist_videos(search_list_id, search_videos, count,
                                   SEARCH_LIST_CAPACITY, search_list_more);
}

/* States as in search_worker(), and 9: fetch the next part of the list. */
static int list_worker(void)
{
    if (search_video_count == 0) {
        int added = fetch_list_part(0);
        if (search_worker_cancel || search_worker_state == -2) return 0;
        search_video_count = added > 0 ? (unsigned int)added : 0;
        search_worker_state = added < 0 ? -1 : 2;
    } else {
        search_worker_state = 2;   /* back to the saved list */
    }
    while (!search_worker_cancel && search_worker_state != -2) {
        if (search_worker_state == 3) {
            int bytes = youtube_download_thumbnail(
                &search_videos[search_thumbnail_index],
                search_thumbnail_buffer, sizeof(search_thumbnail_buffer));
            if (search_worker_cancel || search_worker_state == -2) break;
            search_thumbnail_bytes = bytes;
            search_worker_state = bytes > 0 ? 4 : 5;
        } else if (search_worker_state == 9) {
            int added = fetch_list_part(search_video_count);
            /* also when cancelled: the place to continue from has moved on */
            if (added > 0) search_video_count += (unsigned int)added;
            if (search_worker_cancel || search_worker_state == -2) break;
            search_worker_state = 0;
        } else {
            sceKernelDelayThread(15000);
        }
    }
    return 0;
}

static int search_worker(SceSize args, void *arg)
{
    int result;

    (void)args;
    (void)arg;
    if (search_kind != LIST_OF_SEARCH) return list_worker();
    result = youtube_search_videos(search_worker_query, search_videos,
                                   FEED_FETCH_CAPACITY);
    if (search_worker_cancel || search_worker_state == -2) return 0;

    int sh_res = youtube_search_shorts(search_worker_query, home_shorts_videos,
                                       HOME_SHORTS_SHELF_COLS);
    if (search_worker_cancel || search_worker_state == -2) return 0;

    home_shorts_count = (sh_res > 0) ? (unsigned int)sh_res : 0;
    home_shorts_thumb_idx = 0;
    home_shorts_thumbs_done = (home_shorts_count == 0) ? 1 : 0;

    if (result > 0) {
        search_video_count = (unsigned int)result;
        search_worker_state = 2;
    } else {
        search_video_count = 0;
        search_worker_state = -1;
    }
    while (!search_worker_cancel && search_worker_state != -2) {
        if (search_worker_state == 3 && search_thumbnail_index < search_video_count) {
            int bytes = youtube_download_thumbnail(
                &search_videos[search_thumbnail_index],
                search_thumbnail_buffer, sizeof(search_thumbnail_buffer));
            if (search_worker_cancel || search_worker_state == -2) break;
            search_thumbnail_bytes = bytes;
            search_worker_state = bytes > 0 ? 4 : 5;
        } else if (search_worker_state == 6 &&
                   home_shorts_thumb_idx < HOME_SHORTS_SHELF_COLS &&
                   home_shorts_thumb_idx < home_shorts_count) {
            int bytes = youtube_download_thumbnail(
                &home_shorts_videos[home_shorts_thumb_idx],
                search_thumbnail_buffer, sizeof(search_thumbnail_buffer));
            if (search_worker_cancel || search_worker_state == -2) break;
            search_thumbnail_bytes = bytes;
            search_worker_state = bytes > 0 ? 7 : 8;
        } else {
            sceKernelDelayThread(15000);
        }
    }
    return 0;
}

/* Right edges of the text pills as last drawn, also used for touch */
static float s_desc_pill_end = 170.0f;
static float s_sub_pill_end = 282.0f;
static float s_short_sub_pill_end = 308.0f;

static int has_home_shorts_shelf(void)
{
    if (content_offset != 0 || home_shorts_count == 0) return 0;
    if (search_results_active) return search_kind == LIST_OF_SEARCH;
    return (active_view == 0 || active_view == 2);
}

static int startup_worker(SceSize args, void *arg)
{
    int result;
    unsigned int target_view = active_view;

    (void)args;
    (void)arg;
    if (target_view == 1) {
        result = youtube_shorts(online_videos, FEED_FETCH_CAPACITY);
    } else if (target_view == 0) {
        result = youtube_home(online_videos, FEED_FETCH_CAPACITY);
        if (startup_worker_cancel || startup_worker_state == -2) return 0;
        if (result > 0) {
            loaded_feed_view = (int)target_view;
            online_video_count = (unsigned int)result;
        }
        int sh_res = youtube_shorts(home_shorts_videos, HOME_SHORTS_SHELF_COLS);
        if (startup_worker_cancel || startup_worker_state == -2) return 0;
        home_shorts_count = (sh_res > 0) ? (unsigned int)sh_res : 0;
        home_shorts_thumb_idx = 0;
        home_shorts_thumbs_done = (home_shorts_count == 0) ? 1 : 0;
    } else {
        result = youtube_trending(online_videos, FEED_FETCH_CAPACITY);
        if (startup_worker_cancel || startup_worker_state == -2) return 0;
        if (result > 0) {
            loaded_feed_view = (int)target_view;
            online_video_count = (unsigned int)result;
        }
        int sh_res = youtube_shorts(home_shorts_videos, HOME_SHORTS_SHELF_COLS);
        if (startup_worker_cancel || startup_worker_state == -2) return 0;
        home_shorts_count = (sh_res > 0) ? (unsigned int)sh_res : 0;
        home_shorts_thumb_idx = 0;
        home_shorts_thumbs_done = (home_shorts_count == 0) ? 1 : 0;
    }
    if (startup_worker_cancel || startup_worker_state == -2) {
        return 0;
    }
    if (result <= 0) {
        startup_worker_state = -1;
        return 0;
    }
    loaded_feed_view = (int)target_view;
    online_video_count = (unsigned int)result;
    log_event("home_trending view=%u videos=%u shorts=%u region=%s",
              target_view, online_video_count, home_shorts_count, youtube_region());
    startup_thumbnail_index = 0;
    if (target_view == 1) {
        /* En Shorts no descargamos las 24 miniaturas en segundo plano para dejar la red y GPU libres al reproductor */
        startup_worker_state = 0;
        return 0;
    }
    startup_worker_state = 3;
    while (!startup_worker_cancel && startup_worker_state != -2) {
        if (startup_worker_state == 3 &&
            startup_thumbnail_index < online_video_count) {
            vt_log(VT_LOG_DEBUG, "[Inicio] Descargando miniatura %u",
                   startup_thumbnail_index);
            startup_thumbnail_bytes = youtube_download_thumbnail(
                &online_videos[startup_thumbnail_index],
                startup_thumbnail_buffer, sizeof(startup_thumbnail_buffer));
            if (startup_worker_cancel || startup_worker_state == -2) break;
            vt_log(VT_LOG_DEBUG, "[Inicio] Descarga terminada %u bytes=%d",
                   startup_thumbnail_index, startup_thumbnail_bytes);
            startup_worker_state = startup_thumbnail_bytes > 0 ? 4 : 5;
        } else if (startup_worker_state == 6 &&
                   home_shorts_thumb_idx < HOME_SHORTS_SHELF_COLS &&
                   home_shorts_thumb_idx < home_shorts_count) {
            startup_thumbnail_bytes = youtube_download_thumbnail(
                &home_shorts_videos[home_shorts_thumb_idx],
                startup_thumbnail_buffer, sizeof(startup_thumbnail_buffer));
            if (startup_worker_cancel || startup_worker_state == -2) break;
            startup_worker_state = startup_thumbnail_bytes > 0 ? 7 : 8;
        } else {
            sceKernelDelayThread(15000);
        }
    }
    return 0;
}

static void stop_startup_worker(void)
{
    if (startup_thread >= 0) {
        startup_worker_cancel = 1;
        startup_worker_state = -2;
        sceKernelWaitThreadEnd(startup_thread, NULL, NULL);
        sceKernelDeleteThread(startup_thread);
        startup_thread = -1;
    }
    startup_worker_cancel = 0;
    startup_worker_state = 0;
}

static void start_startup_request(void)
{
    stop_startup_worker();
    startup_worker_cancel = 0;
    startup_worker_state = 1;
    startup_frame = 0;
    startup_thread = sceKernelCreateThread("VitaTubeStartup",
                                           startup_worker, 0x10000100,
                                           256 * 1024, 0, 0, NULL);
    if (startup_thread < 0 ||
        sceKernelStartThread(startup_thread, 0, NULL) < 0) {
        startup_worker_state = -1;
        if (startup_thread >= 0) {
            sceKernelDeleteThread(startup_thread);
            startup_thread = -1;
        }
    }
}

static void cancel_search_worker(void)
{
    if (search_thread >= 0) {
        search_worker_cancel = 1;
        search_worker_state = -2;
    } else {
        search_worker_cancel = 0;
        search_worker_state = 0;
    }
}

static void reap_search_worker_if_done(void)
{
    if (search_thread >= 0 && search_worker_cancel) {
        SceUInt timeout = 0;
        if (sceKernelWaitThreadEnd(search_thread, NULL, &timeout) >= 0) {
            sceKernelDeleteThread(search_thread);
            search_thread = -1;
            search_worker_cancel = 0;
            search_worker_state = 0;
        }
    }
}

static void start_search_request(void)
{
    if (search_thread >= 0) {
        search_worker_cancel = 1;
        search_worker_state = -2;
        sceKernelWaitThreadEnd(search_thread, NULL, NULL);
        sceKernelDeleteThread(search_thread);
        search_thread = -1;
    }
    search_worker_cancel = 0;
    search_worker_state = 1;
    search_thumbnail_index = 0;
    loading_frame = 0;
    strncpy(search_worker_query, search_label, sizeof(search_worker_query) - 1);
    search_worker_query[sizeof(search_worker_query) - 1] = 0;
    search_thread = sceKernelCreateThread("VitaTubeSearch", search_worker,
                                          0x10000100, 256 * 1024, 0, 0, NULL);
    if (search_thread < 0 ||
        sceKernelStartThread(search_thread, 0, NULL) < 0) {
        search_worker_state = -1;
        if (search_thread >= 0) {
            sceKernelDeleteThread(search_thread);
            search_thread = -1;
        }
    }
}

static int subs_worker(SceSize args, void *arg)
{
    int result;
    (void)args;
    (void)arg;

    subs_more[0] = '\0';
    result = youtube_subscriptions(subs_videos, 0, SUBS_CAPACITY, subs_more);
    if (subs_worker_cancel || subs_worker_state == -2) return 0;
    if (result <= 0) {
        subs_worker_state = -1;
        subs_video_count = 0;
        return 0;
    }
    subs_video_count = (unsigned int)result;
    subs_thumbnail_index = 0;
    subs_worker_state = 2;
    log_event("subs_loaded count=%u", subs_video_count);

    while (!subs_worker_cancel && subs_worker_state != -2) {
        if (subs_worker_state == 3 && subs_thumbnail_index < subs_video_count) {
            int bytes = youtube_download_thumbnail(
                &subs_videos[subs_thumbnail_index],
                subs_thumbnail_buffer, sizeof(subs_thumbnail_buffer));
            if (subs_worker_cancel || subs_worker_state == -2) break;
            subs_thumbnail_bytes = bytes;
            /* the list can have been dropped in the meantime */
            if (subs_worker_state == 3) subs_worker_state = bytes > 0 ? 4 : 5;
        } else if (subs_worker_state == 9) {
            unsigned int count = subs_video_count;
            int added = youtube_subscriptions(subs_videos, count, SUBS_CAPACITY, subs_more);
            if (subs_worker_cancel) break;
            if (subs_worker_state == 9) {
                if (added > 0) subs_video_count = count + (unsigned int)added;
                else subs_more[0] = '\0';
                log_event("subs_more added=%d more=%d", added, subs_more[0] != '\0');
                subs_worker_state = 0;
            }
        } else {
            sceKernelDelayThread(15000);
        }
    }
    return 0;
}

static void start_subs_request(void)
{
    if (!youtube_has_subscriptions()) {
        subs_worker_state = -1;
        subs_video_count = 0;
        return;
    }
    if (subs_thread >= 0) {
        subs_worker_cancel = 1;
        subs_worker_state = -2;
        sceKernelWaitThreadEnd(subs_thread, NULL, NULL);
        sceKernelDeleteThread(subs_thread);
        subs_thread = -1;
    }
    subs_worker_cancel = 0;
    subs_feed_stale = 0;
    subs_worker_state = 1;
    subs_thread = sceKernelCreateThread("VitaTubeSubs", subs_worker,
                                        0x10000100, 256 * 1024, 0, 0, NULL);
    if (subs_thread < 0 ||
        sceKernelStartThread(subs_thread, 0, NULL) < 0) {
        subs_worker_state = -1;
        if (subs_thread >= 0) {
            sceKernelDeleteThread(subs_thread);
            subs_thread = -1;
        }
    }
}

/* The list of all channels has smaller cards than the video lists. */
static int channel_list_shown(void)
{
    return search_results_active && search_kind == LIST_OF_CHANNELS;
}

static unsigned int grid_columns(void)
{
    return channel_list_shown() ? CHANNEL_COLUMNS : CARD_COLUMNS;
}

static float grid_pitch_x(void)
{
    return channel_list_shown() ? CHANNEL_PITCH_X : CARD_PITCH_X;
}

static float grid_pitch_y(void)
{
    return channel_list_shown() ? CHANNEL_PITCH_Y : CARD_PITCH_Y;
}

/* What a long list on the screen needs next: 3 for the picture of *picture,
 * 9 for the next part of the list, 0 for nothing. Lets go of pictures far off. */
static int next_list_step(const YoutubeVideo *videos, vita2d_texture **textures,
                          const unsigned char *missing, unsigned int video_count,
                          int has_more, volatile unsigned int *picture)
{
    int columns = (int)grid_columns();
    int row = (int)(scroll_px / grid_pitch_y());
    int count = (int)video_count;
    int waited = 0;
    for (int i = 0; i < count; ++i) {
        int item_row = i / columns;
        if (textures[i] && (item_row < row - 5 || item_row > row + 7)) {
            if (!waited) vita2d_wait_rendering_done();
            waited = 1;
            vita2d_free_texture(textures[i]);
            textures[i] = NULL;
        }
    }
    /* ahead of the pictures, so that scrolling does not run into the end */
    if (has_more && (row + 10) * columns >= count) return 9;
    /* the visible rows and the next ones first, then the ones above */
    for (int pass = 0; pass < 2; ++pass) {
        int from = (pass ? row - 3 : row) * columns;
        int to = (pass ? row : row + 5) * columns;
        for (int i = from < 0 ? 0 : from; i < to && i < count; ++i) {
            if (textures[i] || missing[i] || !videos[i].id[0]) continue;
            *picture = (unsigned int)i;
            return 3;
        }
    }
    return 0;
}

/* Another account or region: the feed is loaded anew. */
static void drop_subs_feed(void)
{
    subs_video_count = 0;
    subs_worker_state = 0;
}

static void update_subs_loading(void)
{
    if (subs_worker_state == 2) {
        clear_thumbnails(subs_thumbnails);
        memset(subs_thumb_missing, 0, sizeof(subs_thumb_missing));
        subs_worker_state = 0;
        status_message = i18n_str(STR_STATUS_SUBS_READY);
    } else if (subs_worker_state == 4) {
        if (!can_decode_thumbnail_this_frame()) return;
        unsigned int i = subs_thumbnail_index;
        if (subs_thumbnails[i]) {
            vita2d_wait_rendering_done();
            vita2d_free_texture(subs_thumbnails[i]);
        }
        subs_thumbnails[i] = safe_load_jpeg_thumbnail(subs_thumbnail_buffer, subs_thumbnail_bytes);
        if (!subs_thumbnails[i]) subs_thumb_missing[i] = 1;
        subs_worker_state = 0;
    } else if (subs_worker_state == 5) {
        subs_thumb_missing[subs_thumbnail_index] = 1;
        subs_worker_state = 0;
    }
    if (subs_worker_state != 0 || active_view != 3 || search_results_active ||
        channel_view_active || player_active || account_view) return;
    if (subs_video_count == 0) {
        if (youtube_has_subscriptions()) start_subs_request();
        return;
    }

    int step = next_list_step(subs_videos, subs_thumbnails, subs_thumb_missing, subs_video_count,
                              subs_more[0] && subs_video_count < SUBS_CAPACITY,
                              &subs_thumbnail_index);
    if (step) subs_worker_state = step;
}

static volatile unsigned int history_thumb_limit = ONLINE_VIDEO_CAPACITY;

static int history_worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;

    while (!history_worker_cancel && history_worker_state != -2) {
        if (history_worker_state == 3) {
            unsigned int hcnt = history_count();
            unsigned int limit = history_thumb_limit;
            if (limit > hcnt) limit = hcnt;
            if (limit > ONLINE_VIDEO_CAPACITY) limit = ONLINE_VIDEO_CAPACITY;
            if (history_thumbnail_index < limit) {
                const YoutubeVideo *hv = history_get(history_thumbnail_index);
                if (hv && hv->id[0]) {
                    int bytes = youtube_download_thumbnail(
                        hv, history_thumbnail_buffer, sizeof(history_thumbnail_buffer));
                    if (history_worker_cancel || history_worker_state == -2) break;
                    history_thumbnail_bytes = bytes;
                    history_worker_state = bytes > 0 ? 4 : 5;
                } else {
                    history_worker_state = 5;
                }
            } else {
                history_worker_state = 0;
            }
        } else {
            sceKernelDelayThread(15000);
        }
    }
    return 0;
}

static unsigned int advance_uncached_history_index(unsigned int start_idx, unsigned int limit)
{
    while (start_idx < limit) {
        const YoutubeVideo *hv = history_get(start_idx);
        if (hv && history_thumbnails[start_idx] &&
            strcmp(history_thumb_ids[start_idx], hv->id) == 0) {
            start_idx++;
        } else {
            break;
        }
    }
    return start_idx;
}

static void start_history_thumbnails(void)
{
    unsigned int hcnt = history_count();
    unsigned int limit = history_thumb_limit;
    if (hcnt == 0) return;
    if (limit > hcnt) limit = hcnt;
    if (limit > ONLINE_VIDEO_CAPACITY) limit = ONLINE_VIDEO_CAPACITY;

    if (history_thread < 0) {
        history_worker_state = 0;
        history_thread = sceKernelCreateThread("VitaTubeHistThumb", history_worker,
                                               0x10000100, 128 * 1024, 0, 0, NULL);
        if (history_thread >= 0) {
            sceKernelStartThread(history_thread, 0, NULL);
        }
    }
    if (history_worker_state == 0) {
        unsigned int next_idx = advance_uncached_history_index(0, limit);
        if (next_idx < limit) {
            history_thumbnail_index = next_idx;
            history_worker_state = 3;
        }
    }
}

static void update_history_loading(void)
{
    int need_hist_thumbs = (keyboard_active && keyboard_target == 0) ||
                           (active_view == 4 && !search_results_active &&
                            !channel_view_active && !player_active);
    if (!need_hist_thumbs) {
        if (history_worker_state == 3 || history_worker_state == 4 || history_worker_state == 5) {
            history_worker_state = 0;
        }
        return;
    }

    unsigned int hcnt = history_count();
    unsigned int limit = history_thumb_limit;
    if (limit > hcnt) limit = hcnt;
    if (limit > ONLINE_VIDEO_CAPACITY) limit = ONLINE_VIDEO_CAPACITY;

    if (history_worker_state == 4) {
        if (!can_decode_thumbnail_this_frame()) {
            return;
        }
        if (history_thumbnail_index < ONLINE_VIDEO_CAPACITY) {
            if (history_thumbnails[history_thumbnail_index]) {
                vita2d_wait_rendering_done();
                vita2d_free_texture(history_thumbnails[history_thumbnail_index]);
                history_thumbnails[history_thumbnail_index] = NULL;
            }
            const YoutubeVideo *hv = history_get(history_thumbnail_index);
            if (hv) {
                snprintf(history_thumb_ids[history_thumbnail_index],
                         sizeof(history_thumb_ids[0]), "%s", hv->id);
            }
            history_thumbnails[history_thumbnail_index] =
                safe_load_jpeg_thumbnail(history_thumbnail_buffer, history_thumbnail_bytes);
        }
        unsigned int next_idx = advance_uncached_history_index(history_thumbnail_index + 1, limit);
        history_thumbnail_index = next_idx;
        history_worker_state = (next_idx < limit) ? 3 : 0;
    } else if (history_worker_state == 5) {
        unsigned int next_idx = advance_uncached_history_index(history_thumbnail_index + 1, limit);
        history_thumbnail_index = next_idx;
        history_worker_state = (next_idx < limit) ? 3 : 0;
    }
}

static int watch_ping_worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;
    innertube_watch_ping(youtube_auth_session(), &s_ping_job_ws,
                         s_ping_job_start_sec, s_ping_job_end_sec, s_ping_job_final);
    s_ping_busy = 0;
    return 0;
}

static void trigger_watch_ping(unsigned int start_sec, unsigned int end_sec, int is_final)
{
    if (!s_watch_session.valid) return;
    if (s_ping_busy) {
        if (!is_final) return;
        /* En el ping final al salir/cambiar, esperar brevemente al hilo anterior para no perder el tiempo visto */
        if (s_ping_thread >= 0) {
            SceUInt timeout = 2500000;
            sceKernelWaitThreadEnd(s_ping_thread, NULL, &timeout);
        }
        if (s_ping_busy) return;
    }
    if (s_ping_thread >= 0) {
        sceKernelWaitThreadEnd(s_ping_thread, NULL, NULL);
        sceKernelDeleteThread(s_ping_thread);
        s_ping_thread = -1;
    }

    s_ping_job_ws = s_watch_session;
    s_ping_job_start_sec = start_sec;
    s_ping_job_end_sec = end_sec;
    s_ping_job_final = is_final;
    s_ping_busy = 1;

    /* Actualizar el estado en el hilo principal para que el proximo st= sea coherente */
    s_watch_session.playback_sent = 1;
    s_watch_session.last_reported_sec = end_sec;

    s_ping_thread = sceKernelCreateThread("VitaTubeWatchPing", watch_ping_worker,
                                          0x10000100, 128 * 1024, 0, 0, NULL);
    if (s_ping_thread >= 0) {
        if (sceKernelStartThread(s_ping_thread, 0, NULL) < 0) {
            sceKernelDeleteThread(s_ping_thread);
            s_ping_thread = -1;
            s_ping_busy = 0;
        }
    } else {
        s_ping_busy = 0;
    }
}

static void complete_short_watch_once(unsigned int final_sec)
{
    if (!s_watch_has_video || !s_watch_session.is_short || s_watch_short_completed) return;

    unsigned int et = (s_watch_session.length_sec > 0) ? s_watch_session.length_sec : final_sec;
    if (et == 0) et = s_watch_max_sec;

    if (!s_watch_marked_local && s_watch_current_video.id[0]) {
        history_add(&s_watch_current_video);
        youtube_mark_video_watched(s_watch_current_video.id);
        s_watch_marked_local = 1;
    }
    if (s_watch_session.valid && et > 0) {
        unsigned int st = s_watch_seg_start_sec;
        if (st > et) st = et;
        trigger_watch_ping(st, et, 1);
    }
    s_watch_short_completed = 1;
}

static void flush_watch_progress(void)
{
    if (!s_watch_has_video) return;

    /* Si este Short ya se vio completo una vez y entro en bucle, no reenviar nada mas */
    if (!s_watch_short_completed) {
        unsigned int real_watched = s_watch_playing_frames / 60;
        int is_live_now = (player_video_is_live || s_watch_session.is_live) ? 1 : 0;
        unsigned int cur_sec = is_live_now
            ? real_watched
            : (unsigned int)(video_player_get_current_time() / 1000);
        if (!is_live_now && cur_sec == 0 && s_watch_last_pos_sec > 0) {
            cur_sec = s_watch_last_pos_sec;
        }
        if (!is_live_now && s_watch_session.length_sec > 0 && cur_sec > s_watch_session.length_sec) {
            cur_sec = s_watch_session.length_sec;
        }

        unsigned int min_thresh = s_watch_session.is_short ? 3 : 5;
        if (!is_live_now && s_watch_session.length_sec > 0 && s_watch_session.length_sec < min_thresh) {
            min_thresh = 2;
        }

        if (real_watched >= min_thresh) {
            if (!s_watch_marked_local && s_watch_current_video.id[0]) {
                history_add(&s_watch_current_video);
                youtube_mark_video_watched(s_watch_current_video.id);
                s_watch_marked_local = 1;
            }
            if (s_watch_session.valid) {
                unsigned int st = s_watch_seg_start_sec;
                unsigned int et = cur_sec;
                if (et == 0 && real_watched > 0) et = real_watched;
                if (st > et) st = et;
                trigger_watch_ping(st, et, 1);
            }
        }
    }

    s_watch_has_video = 0;
    s_watch_marked_local = 0;
    s_watch_max_sec = 0;
    s_watch_last_ping_sec = 0;
    s_watch_playing_frames = 0;
    s_watch_seg_start_sec = 0;
    s_watch_last_pos_sec = 0;
    s_watch_short_completed = 0;
    memset(&s_watch_session, 0, sizeof(s_watch_session));
}

static int shorts_prefetch_worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;
    int cnt = youtube_more_shorts(shorts_prefetch_buf, 20);
    shorts_prefetch_count = (cnt > 0) ? (unsigned int)cnt : 0;
    shorts_prefetch_state = 2;
    return 0;
}

static int home_more_worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;
    int cnt = youtube_more_home(home_more_buf, 20);
    home_more_count = (cnt > 0) ? (unsigned int)cnt : 0;
    home_more_state = 2;
    return 0;
}

static void start_home_more_request(void)
{
    if (home_more_state == 1) return;
    if (home_more_thread >= 0) {
        sceKernelWaitThreadEnd(home_more_thread, NULL, NULL);
        sceKernelDeleteThread(home_more_thread);
        home_more_thread = -1;
    }
    home_more_count = 0;
    home_more_state = 1;
    home_more_thread = sceKernelCreateThread("VitaTubeHomeMore", home_more_worker,
                                             0x10000100, 256 * 1024, 0, 0, NULL);
    if (home_more_thread >= 0) {
        if (sceKernelStartThread(home_more_thread, 0, NULL) < 0) {
            sceKernelDeleteThread(home_more_thread);
            home_more_thread = -1;
            home_more_state = 0;
        }
    } else {
        home_more_state = 0;
    }
}

static void start_shorts_prefetch(void)
{
    if (shorts_prefetch_state == 1) return;
    if (shorts_prefetch_thread >= 0) {
        sceKernelWaitThreadEnd(shorts_prefetch_thread, NULL, NULL);
        sceKernelDeleteThread(shorts_prefetch_thread);
        shorts_prefetch_thread = -1;
    }
    if (home_more_thread >= 0) {
        sceKernelWaitThreadEnd(home_more_thread, NULL, NULL);
        sceKernelDeleteThread(home_more_thread);
        home_more_thread = -1;
    }
    shorts_prefetch_count = 0;
    shorts_prefetch_state = 1;
    shorts_prefetch_thread = sceKernelCreateThread("VitaTubeShortsPrefetch", shorts_prefetch_worker,
                                                   0x10000100, 256 * 1024, 0, 0, NULL);
    if (shorts_prefetch_thread >= 0) {
        if (sceKernelStartThread(shorts_prefetch_thread, 0, NULL) < 0) {
            sceKernelDeleteThread(shorts_prefetch_thread);
            shorts_prefetch_thread = -1;
            shorts_prefetch_state = 0;
        }
    } else {
        shorts_prefetch_state = 0;
    }
}

static int player_subscription_state(void)
{
    return youtube_is_channel_subscribed(player_channel_brief.channel_id,
                                         player_channel_brief.name[0] ? player_channel_brief.name
                                                                      : player_video_author);
}

static int channel_page_subscription_state(void)
{
    return youtube_is_channel_subscribed(channel_page.channel_id[0] ? channel_page.channel_id : channel_req_id,
                                         channel_page.name[0] ? channel_page.name : channel_req_name);
}

/* Takes over the result of a press on a subscribe button. */
static void show_subscription_change(int *flag, int result)
{
    if (result < 0) {
        /* the video's details, and with them the channel, are not there yet */
        status_message = i18n_str(STR_LOADING_WORD);
        return;
    }
    *flag = result;
    subs_feed_stale = 1;
    s_phone_ui_dirty = 1;
    status_message = i18n_str(result ? STR_CH_SUBSCRIBED : STR_CH_UNSUBSCRIBED);
}

static void toggle_player_subscription(void)
{
    show_subscription_change(&player_is_subscribed, youtube_toggle_channel_subscription(
        player_channel_brief.channel_id,
        player_channel_brief.name[0] ? player_channel_brief.name : player_video_author));
}

static void toggle_channel_page_subscription(void)
{
    show_subscription_change(&channel_is_subscribed, youtube_toggle_channel_subscription(
        channel_page.channel_id[0] ? channel_page.channel_id : channel_req_id,
        channel_page.name[0] ? channel_page.name : channel_req_name));
}

/* Follows changes that arrive from the account in the background. */
static void show_player_notice(const char *text)
{
    snprintf(player_notice, sizeof(player_notice), "%s", text);
    player_notice_until = anim_tick + 150;
    status_message = text;
}

/* Puts the video being watched into "Watch later", or takes it out. */
static void toggle_player_saved(void)
{
    if (!youtube_is_logged_in()) {
        show_player_notice(i18n_str(STR_SAVE_NEEDS_LOGIN));
        return;
    }
    player_is_saved = !player_is_saved;
    account_save(player_video_id, player_is_saved);
    show_player_notice(i18n_str(player_is_saved ? STR_SAVED_LATER : STR_UNSAVED_LATER));
    s_phone_ui_dirty = 1;
}

static vita2d_texture *account_picture;

static void update_account_picture(void)
{
    static unsigned char buffer[ACCOUNT_PICTURE_SIZE];
    int bytes = account_take_picture(buffer);
    if (bytes < 0) return;
    if (account_picture) {
        vita2d_wait_rendering_done();
        vita2d_free_texture(account_picture);
        account_picture = NULL;
    }
    if (bytes > 0) account_picture = safe_load_jpeg_thumbnail(buffer, bytes);
}

static void update_account_states(void)
{
    update_account_picture();
    static unsigned int seen_version;
    if (youtube_is_logged_in() && loaded_feed_view >= 0 && startup_worker_state == 0 && !player_active) {
        account_refresh_once();
    }
    if (account_version() == seen_version) return;
    seen_version = account_version();
    player_is_subscribed = player_subscription_state();
    channel_is_subscribed = channel_page_subscription_state();
    player_like_state = youtube_get_video_rating(player_video_id);
    player_is_saved = account_has_saved(player_video_id);
    s_phone_ui_dirty = 1;
    int failed = account_take_failure();
    if (failed) {
        show_player_notice(i18n_str(failed == ACCOUNT_FAILED_RATING ? STR_RATING_FAILED
                                    : failed == ACCOUNT_FAILED_SAVE ? STR_SAVE_FAILED
                                                                    : STR_SUBSCRIPTION_FAILED));
    }
}

/* The number of likes, empty if unknown. */
static const char *likes_text(void)
{
    if (strcmp(shorts_meta_video_id, player_video_id) != 0) return "";
    return player_like_state == 1 && video_counts.likes_with_own[0]
        ? video_counts.likes_with_own : video_counts.likes;
}

static const char *comments_text(void)
{
    return strcmp(shorts_meta_video_id, player_video_id) == 0 ? video_counts.comments : "";
}

static YoutubeVideo meta_related[12];
static unsigned int meta_related_count;
static char meta_related_id[32];

static int shorts_meta_worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;
    char ch_buf[64] = {0};
    char av_url[512] = {0};
    YoutubeComment temp_comments[12];
    memset(temp_comments, 0, sizeof(temp_comments));
    shorts_meta_avatar_bytes = 0;

    /* Preparar sesion de seguimiento (NO reporta como visto hasta ver unos segundos reales) */
    innertube_watch_init(youtube_auth_session(), shorts_meta_video_id, shorts_meta_is_short,
                         i18n_get_hl(), youtube_region(), &s_watch_staged_session);

    int cnt = youtube_get_comments(shorts_meta_video_id,
                                   ch_buf, sizeof(ch_buf),
                                   av_url, sizeof(av_url),
                                   temp_comments, 12);
    YoutubeChannelBrief brief;
    memset(&brief, 0, sizeof(brief));
    youtube_get_last_video_channel(&brief);
    /* not if another video has been opened since: its subscribe button would
     * act on this one's channel */
    if (!shorts_meta_pending_id[0]) player_channel_brief = brief;
    youtube_get_last_counts(&shorts_meta_counts);
    meta_related_count = youtube_get_related(meta_related, 12);
    snprintf(meta_related_id, sizeof(meta_related_id), "%s", shorts_meta_video_id);
    if (ch_buf[0] != '\0') {
        snprintf(shorts_meta_channel, sizeof(shorts_meta_channel), "%s", ch_buf);
    }
    const char *best_av = (brief.avatar_url[0] != '\0') ? brief.avatar_url : av_url;
    if (best_av[0] != '\0') {
        snprintf(shorts_meta_avatar_url, sizeof(shorts_meta_avatar_url), "%s", best_av);
        int abytes = http_get_binary(best_av, shorts_meta_avatar_buf, sizeof(shorts_meta_avatar_buf));
        if (abytes > 64) {
            shorts_meta_avatar_bytes = abytes;
        }
    }
    if (cnt > 0) {
        for (int i = 0; i < cnt && i < 12; i++) {
            shorts_comments[i] = temp_comments[i];
        }
        shorts_comment_count = (unsigned int)cnt;
    }
    shorts_meta_state = 2;
    return 0;
}

static void start_shorts_meta_request(const char *video_id)
{
    if (!video_id || !video_id[0]) return;
    /* No bloquear la UI esperando el hilo del Short anterior: diferirlo a update_player() */
    if (shorts_meta_thread >= 0 && shorts_meta_state == 1) {
        snprintf(shorts_meta_pending_id, sizeof(shorts_meta_pending_id), "%s", video_id);
        return;
    }
    shorts_meta_pending_id[0] = '\0';
    if (shorts_meta_thread >= 0) {
        sceKernelWaitThreadEnd(shorts_meta_thread, NULL, NULL);
        sceKernelDeleteThread(shorts_meta_thread);
        shorts_meta_thread = -1;
    }
    if (strcmp(shorts_meta_video_id, video_id) != 0) memset(&video_counts, 0, sizeof(video_counts));
    snprintf(shorts_meta_video_id, sizeof(shorts_meta_video_id), "%s", video_id);
    shorts_meta_is_short = ((active_view == 1 && !player_active) || channel_shorts_active) ? 1 : 0;
    shorts_meta_channel[0] = '\0';
    shorts_meta_avatar_url[0] = '\0';
    shorts_meta_avatar_bytes = 0;
    shorts_comment_count = 0;
    shorts_meta_state = 1;
    shorts_meta_thread = sceKernelCreateThread("VitaTubeShortsMeta", shorts_meta_worker,
                                               0x10000100, 256 * 1024, 0, 0, NULL);
    if (shorts_meta_thread >= 0) {
        sceKernelStartThread(shorts_meta_thread, 0, NULL);
    } else {
        shorts_meta_state = 0;
    }
}

static int player_worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;
    int res = youtube_get_stream_urls(player_video_id,
                                      player_url, sizeof(player_url),
                                      player_audio_url, sizeof(player_audio_url));
    if (res == 0 && player_url[0] != '\0') {
        player_quality = youtube_max_quality();
        player_state = 2;
    } else {
        player_state = -1;
    }
    return 0;
}

static void free_author_avatar_texture(void)
{
    if (player_author_avatar_tex) {
        vita2d_wait_rendering_done();
        vita2d_free_texture(player_author_avatar_tex);
        player_author_avatar_tex = NULL;
        vita2d_wait_rendering_done();
    }
}

static YoutubeVideo *active_shorts_list(void)
{
    return channel_shorts_active ? channel_page.shorts : online_videos;
}

static vita2d_texture **active_shorts_thumbs(void)
{
    return channel_shorts_active ? channel_short_thumbs : online_thumbnails;
}

static unsigned int active_shorts_count(void)
{
    return channel_shorts_active ? channel_page.shorts_count : online_video_count;
}

static void start_short_playback(unsigned int idx)
{
    unsigned int total_sh = active_shorts_count();
    YoutubeVideo *list_sh = active_shorts_list();
    if (idx >= total_sh || !list_sh) return;
    YoutubeVideo *v = &list_sh[idx];

    /* Reportar el tiempo exacto visto del Short anterior antes de cambiar */
    flush_watch_progress();

    shorts_index = idx;
    shorts_playing_index = (int)idx;
    shorts_auto_advance_pending = 0;
    shorts_show_comments = 0;
    shorts_comment_scroll = 0;
    shorts_comment_count = 0;
    shorts_meta_state = 0;

    s_watch_current_video = *v;
    s_watch_has_video = 1;
    s_watch_marked_local = 0;
    s_watch_max_sec = 0;
    s_watch_last_ping_sec = 0;
    s_watch_playing_frames = 0;
    s_watch_seg_start_sec = 0;
    s_watch_last_pos_sec = 0;
    s_watch_short_completed = 0;
    memset(&s_watch_session, 0, sizeof(s_watch_session));
    s_watch_session.is_short = 1;

    video_player_close();
    video_player_set_loop(1);
    free_author_avatar_texture();

    if (player_thread >= 0) {
        player_state = -2;
        sceKernelWaitThreadEnd(player_thread, NULL, NULL);
        sceKernelDeleteThread(player_thread);
        player_thread = -1;
    }

    snprintf(player_video_id, sizeof(player_video_id), "%s", v->id);
    snprintf(player_video_title, sizeof(player_video_title), "%s", v->title);
    snprintf(player_video_author, sizeof(player_video_author), "%s", v->channel);
    /* No fijar el placeholder 45s como duracion definitiva para que s_watch_session.length_sec la reemplace */
    player_video_duration = (v->duration > 0 && v->duration != 45) ? v->duration : 0;
    player_video_views = v->views > 0 ? v->views : 37200;
    player_video_is_live = 0;

    memset(&player_channel_brief, 0, sizeof(player_channel_brief));
    player_is_subscribed = player_subscription_state();
    player_like_state = youtube_get_video_rating(player_video_id);
    player_is_saved = account_has_saved(player_video_id);
    youtube_want_video_marks(player_video_id);
    player_show_channel_card = 0;
    player_channel_card_btn = 0;
    memset(&player_channel_brief, 0, sizeof(player_channel_brief));
    s_phone_ui_dirty = 1;

    /* En Shorts no activamos player_active de pantalla completa; se dibuja en el marco 9:16 de Shorts */
    player_active = 0;

    /* Siempre solicitar nombre real del canal, imagen del canal, tracking de Short y comentarios */
    start_shorts_meta_request(player_video_id);

    /* Precargar silenciosamente mas Shorts en segundo plano solo en el feed general (nunca dentro de un canal) */
    if (!channel_shorts_active && online_video_count <= idx + 6) {
        start_shorts_prefetch();
    }

    player_url[0] = '\0';
    player_audio_url[0] = '\0';
    player_error_msg[0] = '\0';
    player_quality = youtube_max_quality();
    player_state = 1;

    player_thread = sceKernelCreateThread("VitaTubeStreams", player_worker,
                                          0x10000100, 256 * 1024, 0, 0, NULL);
    if (player_thread < 0 || sceKernelStartThread(player_thread, 0, NULL) < 0) {
        player_state = -1;
    }
}

static void refresh_player_quality_list(void)
{
    player_quality_opt_count = http_get_available_qualities(player_quality_opts, HTTP_MAX_QUALITIES);
    if (player_quality_opt_count <= 0) {
        static const unsigned int def_h[] = { 720, 480, 360, 240, 144 };
        player_quality_opt_count = 5;
        for (int i = 0; i < 5; i++) {
            player_quality_opts[i].height = def_h[i];
            player_quality_opts[i].fps = 30;
            snprintf(player_quality_opts[i].label, sizeof(player_quality_opts[i].label), "%up", def_h[i]);
        }
    }

    unsigned int cur_h = youtube_max_quality();
    unsigned int cur_fps = youtube_preferred_fps();
    http_get_active_quality(&cur_h, &cur_fps);

    player_quality_cursor = 0;
    for (int i = 0; i < player_quality_opt_count; i++) {
        if (player_quality_opts[i].height == cur_h &&
            ((cur_fps >= 45 && player_quality_opts[i].fps >= 45) ||
             (cur_fps < 45 && player_quality_opts[i].fps < 45))) {
            player_quality_cursor = i;
            return;
        }
    }
    for (int i = 0; i < player_quality_opt_count; i++) {
        if (player_quality_opts[i].height == cur_h) {
            player_quality_cursor = i;
            return;
        }
    }
}

/* Position of the video being watched, kept so it can be resumed later. */
static char resume_id[32];
static unsigned int resume_sec;
static unsigned int resume_length;
static unsigned int resume_saved_tick;

static void open_player_for_video(const YoutubeVideo *video);

static void save_resume_position(void)
{
    if (!resume_id[0]) return;
    /* not worth resuming: barely started, or (almost) finished */
    if (resume_length > 0 && resume_sec + 20 >= resume_length) {
        history_position_set(resume_id, 0);
    } else if (resume_sec >= 10) {
        history_position_set(resume_id, resume_sec);
        log_event("resume_saved video=%s sec=%u", resume_id, resume_sec);
    }
    resume_saved_tick = anim_tick;
}

static void player_reload(uint64_t position_ms)
{
    player_resume_ms = position_ms;

    video_player_close();

    if (player_thread >= 0) {
        player_state = -2;
        sceKernelWaitThreadEnd(player_thread, NULL, NULL);
        sceKernelDeleteThread(player_thread);
        player_thread = -1;
    }

    player_url[0] = 0;
    player_audio_url[0] = 0;
    player_error_msg[0] = 0;
    player_state = 1;
    player_overlay_timer = 240;

    player_thread = sceKernelCreateThread("VitaTubeStreams", player_worker,
                                          0x10000100, 256 * 1024, 0, 0, NULL);
    if (player_thread < 0 ||
        sceKernelStartThread(player_thread, 0, NULL) < 0) {
        player_state = -1;
    }
}

static void player_switch_quality_ex(unsigned int new_q, unsigned int new_fps)
{
    if (player_video_id[0] == '\0') return;
    youtube_set_max_quality(new_q);
    youtube_set_preferred_fps(new_fps);
    player_quality = new_q;

    uint64_t position = video_player_get_current_time();
    if (position == 0 && strcmp(resume_id, player_video_id) == 0) {
        position = (uint64_t)resume_sec * 1000;
    }
    player_reload(player_video_is_live ? 0 : position);
}

/* What was played lately, so that suggestions do not lead round in circles. */
#define PLAYED_MAX 24
static char played_ids[PLAYED_MAX][32];
static unsigned int played_at;

static int was_played(const char *id)
{
    for (unsigned int i = 0; i < PLAYED_MAX; ++i) {
        if (strcmp(played_ids[i], id) == 0) return 1;
    }
    return 0;
}

static void remember_played(const char *id)
{
    if (was_played(id)) return;
    snprintf(played_ids[played_at], sizeof(played_ids[0]), "%s", id);
    played_at = (played_at + 1) % PLAYED_MAX;
}

/* The video after the current one: the next of an open playlist, or else the
 * first suggestion that has not been played yet. */
static int next_video(YoutubeVideo *out)
{
    if (search_results_active && search_kind == LIST_OF_PLAYLIST) {
        unsigned int i = 0;
        while (i < search_video_count && strcmp(search_videos[i].id, player_video_id) != 0) ++i;
        if (i < search_video_count) {
            while (++i < search_video_count && search_videos[i].is_channel) { }
            if (i >= search_video_count) return 0;      /* its end */
            *out = search_videos[i];
            /* the page follows, which also makes it load further parts */
            content_offset = i / grid_columns() * grid_columns();
            selected_row = 0;
            selected_column = i % grid_columns();
            return 1;
        }
    }
    for (unsigned int i = 0; i < player_related_count; ++i) {
        const YoutubeVideo *v = &player_related_videos[i];
        if (v->is_channel || v->is_live || was_played(v->id)) continue;
        *out = *v;
        return 1;
    }
    return 0;
}

/* Autoplay: at the end of a video the next one is announced, then opened. */
#define AUTOPLAY_FRAMES 300
#define AUTOPLAY_X 260
#define AUTOPLAY_Y 196
#define AUTOPLAY_W 440
#define AUTOPLAY_H 128
static YoutubeVideo autoplay_video;
static int autoplay_left;           /* frames until it starts, 0 = nothing announced */
static int autoplay_settled;        /* decided for this video */

static int player_panel_open(void)
{
    return player_show_settings || player_show_desc || player_show_comments ||
           player_show_channel_card || keyboard_active || account_view;
}

static void autoplay_start_now(void)
{
    YoutubeVideo video = autoplay_video;
    autoplay_left = 0;
    log_event("autoplay video=%s", video.id);
    open_player_for_video(&video);
}

static void update_autoplay(void)
{
    if (!player_active || player_state != 0 || player_error_msg[0] ||
        video_player_get_status() != VPLAYER_COMPLETED) {
        autoplay_left = autoplay_settled = 0;
        return;
    }
    if (player_panel_open()) return;
    if (autoplay_left > 0) {
        if (--autoplay_left == 0) autoplay_start_now();
        return;
    }
    if (autoplay_settled) return;
    autoplay_settled = 1;
    if (!youtube_autoplay() || player_video_is_live) return;
    /* a stream that broke off is not the end */
    if (strcmp(resume_id, player_video_id) == 0 && resume_length > 0 &&
        resume_sec + 20 < resume_length) {
        log_event("autoplay_not_at_end sec=%u of=%u", resume_sec, resume_length);
        return;
    }
    if (next_video(&autoplay_video)) autoplay_left = AUTOPLAY_FRAMES;
}

static void track_resume_position(void)
{
    if (resume_id[0] && (!player_active || strcmp(resume_id, player_video_id) != 0)) {
        save_resume_position();
        resume_id[0] = '\0';
    }
    if (!player_active || player_video_is_live) return;

    uint64_t wanted = 0;
    if (video_player_take_restart(&wanted)) {
        resume_sec = (unsigned int)(wanted / 1000);
        player_reload(wanted);
        return;
    }
    VideoPlayerStatus status = video_player_get_status();
    if (status != VPLAYER_PLAYING && status != VPLAYER_PAUSED) return;
    unsigned int now = (unsigned int)(video_player_get_current_time() / 1000);
    if (now == 0) return;
    if (!resume_id[0]) {
        snprintf(resume_id, sizeof(resume_id), "%s", player_video_id);
        resume_saved_tick = anim_tick;
    }
    resume_sec = now;
    resume_length = player_video_duration;
    /* also while watching, in case the app is closed with the PS button */
    if (anim_tick - resume_saved_tick > 600) save_resume_position();
}

static void player_switch_quality(unsigned int new_q)
{
    player_switch_quality_ex(new_q, youtube_preferred_fps());
}

static int subtitle_worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;
    YoutubeSubtitleCue *cues = (YoutubeSubtitleCue *)calloc(YOUTUBE_MAX_SUBTITLE_CUES, sizeof(YoutubeSubtitleCue));
    if (!cues) {
        sub_worker_cue_count = 0;
        sub_worker_state = -1;
        return 0;
    }
    int cnt = youtube_fetch_subtitles(sub_req_url, cues, YOUTUBE_MAX_SUBTITLE_CUES);
    if (cnt > 0) {
        sub_worker_cues = cues;
        sub_worker_cue_count = (unsigned int)cnt;
        sub_worker_state = 2;
    } else {
        free(cues);
        sub_worker_cues = NULL;
        sub_worker_cue_count = 0;
        sub_worker_state = -1;
    }
    return 0;
}

static void stop_subtitle_worker(void)
{
    if (sub_thread >= 0) {
        sceKernelWaitThreadEnd(sub_thread, NULL, NULL);
        sceKernelDeleteThread(sub_thread);
        sub_thread = -1;
    }
    if (sub_worker_cues) {
        free(sub_worker_cues);
        sub_worker_cues = NULL;
    }
    sub_worker_cue_count = 0;
    sub_worker_state = 0;
}

static void clear_player_subtitles(void)
{
    stop_subtitle_worker();
    if (player_sub_cues) {
        free(player_sub_cues);
        player_sub_cues = NULL;
    }
    player_sub_cue_count = 0;
    player_sub_active_idx = -1;
    snprintf(player_sub_active_label, sizeof(player_sub_active_label), i18n_str(STR_PSET_SUBS_OFF));
    player_sub_track_count = 0;
    player_sub_cursor = 0;
    player_sub_scroll = 0;
}

static void refresh_player_audio_list(void)
{
    player_audio_opt_count = http_get_available_audio_tracks(player_audio_opts, HTTP_MAX_AUDIO_TRACKS);
    player_audio_cursor = 0;
    player_audio_scroll = 0;
    char act_id[64] = {0};
    char act_lbl[64] = {0};
    if (http_get_active_audio_track(act_id, sizeof(act_id), act_lbl, sizeof(act_lbl))) {
        for (int i = 0; i < player_audio_opt_count; i++) {
            if (strcmp(player_audio_opts[i].id, act_id) == 0) {
                player_audio_cursor = i;
                if (player_audio_cursor >= 7) {
                    player_audio_scroll = player_audio_cursor - 6;
                }
                break;
            }
        }
    }
}

static void refresh_player_sub_list(void)
{
    player_sub_track_count = youtube_get_caption_tracks(player_sub_tracks, YOUTUBE_MAX_CAPTION_TRACKS);
    if (player_sub_active_idx >= player_sub_track_count) {
        player_sub_active_idx = -1;
    }
    player_sub_cursor = (player_sub_active_idx >= 0) ? (player_sub_active_idx + 1) : 0;
    player_sub_scroll = (player_sub_cursor >= 7) ? (player_sub_cursor - 6) : 0;
}

static void start_subtitle_load(int track_idx)
{
    stop_subtitle_worker();
    if (player_sub_cues) {
        free(player_sub_cues);
        player_sub_cues = NULL;
    }
    player_sub_cue_count = 0;

    if (track_idx < 0 || track_idx >= player_sub_track_count) {
        player_sub_active_idx = -1;
        snprintf(player_sub_active_label, sizeof(player_sub_active_label), i18n_str(STR_PSET_SUBS_OFF));
        return;
    }

    player_sub_active_idx = track_idx;
    snprintf(player_sub_active_label, sizeof(player_sub_active_label), "%s",
             player_sub_tracks[track_idx].label);
    snprintf(sub_req_url, sizeof(sub_req_url), "%s", player_sub_tracks[track_idx].base_url);
    snprintf(sub_req_video_id, sizeof(sub_req_video_id), "%s", player_video_id);
    sub_worker_state = 1;

    sub_thread = sceKernelCreateThread("VitaTubeSubsCC", subtitle_worker,
                                       0x10000100, 128 * 1024, 0, 0, NULL);
    if (sub_thread < 0 || sceKernelStartThread(sub_thread, 0, NULL) < 0) {
        if (sub_thread >= 0) {
            sceKernelDeleteThread(sub_thread);
            sub_thread = -1;
        }
        sub_worker_state = 0;
        player_sub_active_idx = -1;
        snprintf(player_sub_active_label, sizeof(player_sub_active_label), i18n_str(STR_ERR_LOAD));
    }
}

static void player_switch_audio_track(const char *track_id)
{
    if (player_video_id[0] == '\0') return;
    http_set_preferred_audio_track(track_id ? track_id : "");
    player_resume_ms = 0;

    video_player_close();

    if (player_thread >= 0) {
        player_state = -2;
        sceKernelWaitThreadEnd(player_thread, NULL, NULL);
        sceKernelDeleteThread(player_thread);
        player_thread = -1;
    }

    player_url[0] = 0;
    player_audio_url[0] = 0;
    player_error_msg[0] = 0;
    player_state = 1;
    player_overlay_timer = 240;

    player_thread = sceKernelCreateThread("VitaTubeStreams", player_worker,
                                          0x10000100, 256 * 1024, 0, 0, NULL);
    if (player_thread < 0 ||
        sceKernelStartThread(player_thread, 0, NULL) < 0) {
        player_state = -1;
    }
}

/* Thumbnails of the player's suggestions. A thread downloads them (usually from
 * the disk cache); the UI thread turns them into textures one at a time. */
#define RELATED_MAX 12
#define RELATED_BYTES (64 * 1024)

static YoutubeVideo related_job[RELATED_MAX];
static unsigned int related_job_count;
static unsigned char related_bytes[RELATED_MAX][RELATED_BYTES];
static volatile int related_size[RELATED_MAX];   /* 0 pending, -1 failed */
static vita2d_texture *related_tex[RELATED_MAX];
static volatile unsigned int related_version;    /* bumped when the list changes */
static unsigned int related_loaded_version;
static volatile int related_busy;
static SceUID related_thread = -1;

static int related_worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;
    for (unsigned int i = 0; i < related_job_count; ++i) {
        if (related_version != related_loaded_version) break;
        int size = youtube_download_thumbnail(&related_job[i], related_bytes[i], RELATED_BYTES);
        related_size[i] = size > 0 ? size : -1;
    }
    related_busy = 0;
    return 0;
}

static void free_related_textures(void)
{
    for (unsigned int i = 0; i < RELATED_MAX; ++i) {
        if (related_tex[i]) {
            vita2d_wait_rendering_done();
            vita2d_free_texture(related_tex[i]);
            related_tex[i] = NULL;
        }
    }
}

static void update_related_thumbnails(void)
{
    if (!player_active) {
        if (related_loaded_version != related_version) return;
        ++related_version; /* reload when a video is opened again */
        free_related_textures();
        return;
    }
    if (related_loaded_version != related_version) {
        free_related_textures();
        if (related_busy) return; /* the old download finishes first */
        if (related_thread >= 0) {
            sceKernelWaitThreadEnd(related_thread, NULL, NULL);
            sceKernelDeleteThread(related_thread);
            related_thread = -1;
        }
        related_job_count = player_related_count < RELATED_MAX ? player_related_count : RELATED_MAX;
        memcpy(related_job, player_related_videos, related_job_count * sizeof(related_job[0]));
        for (unsigned int i = 0; i < RELATED_MAX; ++i) related_size[i] = 0;
        related_loaded_version = related_version;
        related_busy = 1;
        related_thread = sceKernelCreateThread("VitaTubeRelated", related_worker,
                                               0x10000100, 256 * 1024, 0, 0, NULL);
        if (related_thread < 0 || sceKernelStartThread(related_thread, 0, NULL) < 0) {
            related_busy = 0;
        }
        return;
    }
    if (anim_tick % 6 != 0) return; /* decoding must not disturb playback */
    for (unsigned int i = 0; i < related_job_count; ++i) {
        if (!related_tex[i] && related_size[i] > 0) {
            related_tex[i] = safe_load_jpeg_thumbnail(related_bytes[i], related_size[i]);
            if (!related_tex[i]) related_size[i] = -1;
            return;
        }
    }
}

static void open_channel_view(const char *channel_id, const char *channel_name,
                              const char *avatar_url, const char *subscriber_text);

static void stop_search_worker(void)
{
    if (search_thread < 0) return;
    search_worker_cancel = 1;
    search_worker_state = -2;
    sceKernelWaitThreadEnd(search_thread, NULL, NULL);
    sceKernelDeleteThread(search_thread);
    search_thread = -1;
}

/* Show one of the account's lists in place of the search results. `count` is not
 * 0 if search_videos already holds the list. */
static void open_account_list(int kind, const char *title, unsigned int count)
{
    /* the old list must not change any more while it is replaced */
    stop_search_worker();
    clear_thumbnails(search_thumbnails);
    if (kind == LIST_OF_PLAYLISTS && count) {
        memcpy(search_videos, saved_playlists, count * sizeof(search_videos[0]));
        memcpy(search_list_more, saved_playlists_more, sizeof(search_list_more));
    } else {
        search_list_more[0] = '\0';
    }
    snprintf(search_label, sizeof(search_label), "%s", title);
    search_kind = kind;
    search_video_count = count;
    search_list_failed = 0;
    search_results_active = 1;
    sidebar_active = 0;
    content_offset = selected_row = selected_column = 0;
    status_message = i18n_str(STR_LOADING_WORD);
    start_search_request();
    log_event("list_opened kind=%d", kind);
}

static void open_playlist(const YoutubeVideo *playlist)
{
    char title[128];
    snprintf(title, sizeof(title), "%s", playlist->title);
    snprintf(search_list_id, sizeof(search_list_id), "%s", playlist->channel);
    if (search_kind == LIST_OF_PLAYLISTS) {
        stop_search_worker();
        saved_playlist_count = search_video_count;
        saved_playlist_focus = content_offset + selected_row * grid_columns() + selected_column;
        memcpy(saved_playlists, search_videos, saved_playlist_count * sizeof(saved_playlists[0]));
        memcpy(saved_playlists_more, search_list_more, sizeof(saved_playlists_more));
    }
    open_account_list(LIST_OF_PLAYLIST, title, 0);
}

/* Back from an account list: a playlist returns to the list of playlists. */
/* From the videos of a playlist back to the playlists; returns 0 elsewhere. */
static int leave_playlist(void)
{
    if (search_kind != LIST_OF_PLAYLIST || saved_playlist_count == 0) return 0;
    open_account_list(LIST_OF_PLAYLISTS, i18n_str(STR_PLAYLISTS), saved_playlist_count);
    content_offset = saved_playlist_focus / CARD_COLUMNS * CARD_COLUMNS;
    selected_column = saved_playlist_focus % CARD_COLUMNS;
    return 1;
}

/* The sidebar item that stands for what is on the screen. */
static unsigned int sidebar_current(void)
{
    if (search_results_active && search_kind == LIST_OF_CHANNELS) return SIDEBAR_CHANNELS;
    if (search_results_active && search_kind != LIST_OF_SEARCH) return SIDEBAR_PLAYLISTS;
    return active_view;
}

static void enter_sidebar(void)
{
    sidebar_active = 1;
    if (selected_sidebar == SIDEBAR_SEARCH) selected_sidebar = sidebar_current();
}

/* The Shorts page has no search bar. */
static int has_search_bar(void)
{
    return active_view != 1 || search_results_active;
}

static void open_player_for_video(const YoutubeVideo *video)
{
    /* lists mix in channel cards, which have no stream to play */
    if (video && video->is_channel == YT_ITEM_PLAYLIST) {
        open_playlist(video);
        return;
    }
    if (video && video->is_channel) {
        open_channel_view(video->id, video->title, video->channel, video->published);
        return;
    }
    if (!video) return;

    /* Reportar el tiempo exacto visto del video anterior antes de abrir otro */
    flush_watch_progress();

    remember_played(video->id);
    s_watch_current_video = *video;
    s_watch_has_video = 1;
    s_watch_marked_local = 0;
    s_watch_max_sec = 0;
    s_watch_last_ping_sec = 0;
    s_watch_playing_frames = 0;
    s_watch_seg_start_sec = 0;
    s_watch_last_pos_sec = 0;
    s_watch_short_completed = 0;
    memset(&s_watch_session, 0, sizeof(s_watch_session));
    s_watch_session.is_short = 0;
    s_watch_session.is_live = (video->is_live || video->duration == 0) ? 1 : 0;

    video_player_close();
    video_player_set_loop(0);

    if (player_thread >= 0) {
        player_state = -2;
        sceKernelWaitThreadEnd(player_thread, NULL, NULL);
        sceKernelDeleteThread(player_thread);
        player_thread = -1;
    }

    strncpy(player_video_id, video->id, sizeof(player_video_id) - 1);
    player_video_id[sizeof(player_video_id) - 1] = 0;
    strncpy(player_video_title, video->title, sizeof(player_video_title) - 1);
    player_video_title[sizeof(player_video_title) - 1] = 0;
    strncpy(player_video_author, video->channel, sizeof(player_video_author) - 1);
    player_video_author[sizeof(player_video_author) - 1] = 0;
    strncpy(player_video_published, video->published, sizeof(player_video_published) - 1);
    player_video_published[sizeof(player_video_published) - 1] = 0;
    player_video_duration = video->duration;
    player_video_views = video->views;
    player_video_is_live = (video->is_live || video->duration == 0);

    memset(&player_channel_brief, 0, sizeof(player_channel_brief));
    player_is_subscribed = player_subscription_state();
    player_like_state = youtube_get_video_rating(player_video_id);
    player_is_saved = account_has_saved(player_video_id);
    youtube_want_video_marks(player_video_id);

    /* En los directos, solicitar 480p 30fps por defecto para máxima fluidez y evitar lag */
    if (player_video_is_live) {
        youtube_set_max_quality(480);
        youtube_set_preferred_fps(30);
    }
    http_clear_available_qualities();
    http_clear_available_audio_tracks();
    http_set_preferred_audio_track("");
    youtube_clear_caption_tracks();
    clear_player_subtitles();

    player_url[0] = 0;
    player_audio_url[0] = 0;
    player_error_msg[0] = 0;
    player_quality = youtube_max_quality();
    player_state = 1;
    player_active = 1;
    player_fullscreen = 1;
    player_overlay_timer = 240;
    player_side_tab = 0;
    player_focus_section = PLAYER_FOCUS_CONTROLS;
    player_focus_btn = PLAYER_BTN_PLAY;
    player_carousel_idx = 0;
    player_list_target = 0.0f;
    player_carousel_scroll = 0.0f;
    player_show_desc = 0;
    player_show_comments = 0;
    player_show_channel_card = 0;
    player_channel_card_btn = 0;
    memset(&player_channel_brief, 0, sizeof(player_channel_brief));
    shorts_comment_scroll = 0;
    player_show_settings = 0;
    player_settings_selected = 0;
    player_show_quality_list = 0;
    player_quality_cursor = 0;
    player_quality_opt_count = 0;
    player_show_audio_list = 0;
    player_audio_cursor = 0;
    player_audio_scroll = 0;
    player_audio_opt_count = 0;
    player_show_sub_list = 0;
    player_sub_cursor = 0;
    player_sub_scroll = 0;
    player_scrub = -1.0f;
    player_resume_ms = player_video_is_live
        ? 0 : (uint64_t)history_position_get(player_video_id) * 1000;
    log_event("resume_lookup video=%s sec=%u live=%d", player_video_id,
              (unsigned int)(player_resume_ms / 1000), player_video_is_live);

    free_author_avatar_texture();
    start_shorts_meta_request(player_video_id);

    /* Cargar videos relacionados inmediatamente desde los disponibles en linea */
    player_related_count = 0;
    for (unsigned int o = 0; o < online_video_count && player_related_count < 10; ++o) {
        /* Shorts carry a placeholder length of 45 s and do not belong here */
        if (online_videos[o].duration != 45 && !online_videos[o].is_channel &&
            strcmp(online_videos[o].id, video->id) != 0) {
            player_related_videos[player_related_count] = online_videos[o];
            player_related_count++;
        }
    }

    ++related_version;

    player_thread = sceKernelCreateThread("VitaTubeStreams", player_worker,
                                          0x10000100, 256 * 1024, 0, 0, NULL);
    if (player_thread < 0 ||
        sceKernelStartThread(player_thread, 0, NULL) < 0) {
        player_state = -1;
    }
}

static void update_player(void)
{
    /* Incorporar silenciosamente los nuevos Shorts precargados en segundo plano sin reiniciar la vista */
    if (shorts_prefetch_state == 2) {
        shorts_prefetch_state = 0;
        if (active_view == 1 && !search_results_active && shorts_prefetch_count > 0) {
            /* Si la lista esta cerca del limite y ya avanzamos varios Shorts, liberar los primeros */
            if (online_video_count + 10 >= ONLINE_VIDEO_CAPACITY && shorts_index > 10) {
                unsigned int drop = 10;
                for (unsigned int i = 0; i < drop; i++) {
                    if (online_thumbnails[i]) {
                        vita2d_wait_rendering_done();
                        vita2d_free_texture(online_thumbnails[i]);
                        online_thumbnails[i] = NULL;
                    }
                }
                for (unsigned int i = drop; i < online_video_count; i++) {
                    online_videos[i - drop] = online_videos[i];
                    online_thumbnails[i - drop] = online_thumbnails[i];
                    online_thumbnails[i] = NULL;
                }
                online_video_count -= drop;
                shorts_index -= drop;
                if (shorts_playing_index >= (int)drop) {
                    shorts_playing_index -= (int)drop;
                }
            }

            unsigned int appended = 0;
            for (unsigned int i = 0; i < shorts_prefetch_count && online_video_count < ONLINE_VIDEO_CAPACITY; i++) {
                int dup = 0;
                for (unsigned int j = 0; j < online_video_count; j++) {
                    if (strcmp(online_videos[j].id, shorts_prefetch_buf[i].id) == 0) {
                        dup = 1;
                        break;
                    }
                }
                if (!dup) {
                    online_videos[online_video_count] = shorts_prefetch_buf[i];
                    online_thumbnails[online_video_count] = NULL;
                    online_video_count++;
                    appended++;
                }
            }
            if (appended > 0) {
                vt_log(VT_LOG_INFO, "[Shorts] Precarga silenciosa: +%u Shorts (total=%u)",
                       appended, online_video_count);
                if (shorts_auto_advance_pending && shorts_index + 1 < online_video_count) {
                    shorts_auto_advance_pending = 0;
                    start_short_playback(shorts_index + 1);
                    status_message = i18n_str(STR_NEXT_SHORT);
                }
            } else {
                shorts_auto_advance_pending = 0;
            }
        } else {
            shorts_auto_advance_pending = 0;
        }
    }

    if (sub_worker_state == 2 || sub_worker_state == -1) {
        int res_st = sub_worker_state;
        YoutubeSubtitleCue *ready_cues = sub_worker_cues;
        unsigned int ready_cnt = sub_worker_cue_count;
        sub_worker_cues = NULL;
        sub_worker_cue_count = 0;
        sub_worker_state = 0;
        if (sub_thread >= 0) {
            sceKernelWaitThreadEnd(sub_thread, NULL, NULL);
            sceKernelDeleteThread(sub_thread);
            sub_thread = -1;
        }
        if (res_st == 2 && ready_cues && ready_cnt > 0 &&
            player_active && player_sub_active_idx >= 0 &&
            strcmp(sub_req_video_id, player_video_id) == 0) {
            if (player_sub_cues) free(player_sub_cues);
            player_sub_cues = ready_cues;
            player_sub_cue_count = ready_cnt;
        } else {
            if (ready_cues) free(ready_cues);
            if (res_st == -1 && player_active && player_sub_active_idx >= 0 &&
                strcmp(sub_req_video_id, player_video_id) == 0) {
                player_sub_active_idx = -1;
                snprintf(player_sub_active_label, sizeof(player_sub_active_label), i18n_str(STR_PSET_SUBS_UNAVAIL));
            }
        }
    }

    if (shorts_meta_state == 2) {
        shorts_meta_state = 0;
        if (player_active && meta_related_count > 0 &&
            strcmp(meta_related_id, player_video_id) == 0) {
            player_related_count = 0;
            for (unsigned int i = 0; i < meta_related_count && i < 12; ++i) {
                if (strcmp(meta_related[i].id, player_video_id) != 0) {
                    player_related_videos[player_related_count++] = meta_related[i];
                }
            }
            meta_related_count = 0;
            player_carousel_idx = 0;
            player_carousel_scroll = player_list_target = 0.0f;
            ++related_version;
        }
        if (shorts_meta_pending_id[0] != '\0') {
            char next_id[32];
            snprintf(next_id, sizeof(next_id), "%s", shorts_meta_pending_id);
            shorts_meta_pending_id[0] = '\0';
            if (strcmp(next_id, player_video_id) == 0) {
                start_shorts_meta_request(next_id);
            }
        } else if (strcmp(player_video_id, shorts_meta_video_id) == 0) {
            video_counts = shorts_meta_counts;
            if (strcmp(s_watch_staged_session.video_id, player_video_id) == 0) {
                s_watch_session = s_watch_staged_session;
                if (s_watch_session.is_live) {
                    player_video_is_live = 1;
                }
                if (s_watch_session.length_sec > 0) {
                    player_video_duration = s_watch_session.length_sec;
                    s_watch_current_video.duration = s_watch_session.length_sec;
                    if (active_view == 1 && shorts_index < online_video_count &&
                        strcmp(online_videos[shorts_index].id, shorts_meta_video_id) == 0) {
                        online_videos[shorts_index].duration = s_watch_session.length_sec;
                    }
                }
                /* Si el Short vino de reel_watch_sequence con titulo generico, actualizar con el real */
                if (s_watch_session.title[0] != '\0' &&
                    (player_video_title[0] == '\0' || strcmp(player_video_title, "YouTube Short") == 0)) {
                    snprintf(player_video_title, sizeof(player_video_title), "%s", s_watch_session.title);
                    snprintf(s_watch_current_video.title, sizeof(s_watch_current_video.title), "%s", s_watch_session.title);
                    if (active_view == 1 && shorts_index < online_video_count &&
                        strcmp(online_videos[shorts_index].id, shorts_meta_video_id) == 0) {
                        snprintf(online_videos[shorts_index].title,
                                 sizeof(online_videos[shorts_index].title), "%s", s_watch_session.title);
                    }
                }
                if (shorts_meta_channel[0] == '\0' && s_watch_session.author[0] != '\0') {
                    snprintf(shorts_meta_channel, sizeof(shorts_meta_channel), "%s", s_watch_session.author);
                }
                if (s_watch_session.view_count > 0) {
                    player_video_views = s_watch_session.view_count;
                    s_watch_current_video.views = s_watch_session.view_count;
                    if (active_view == 1 && shorts_index < online_video_count &&
                        strcmp(online_videos[shorts_index].id, shorts_meta_video_id) == 0) {
                        online_videos[shorts_index].views = s_watch_session.view_count;
                    }
                }
            }
            if (shorts_meta_channel[0] != '\0') {
                snprintf(player_video_author, sizeof(player_video_author), "%s", shorts_meta_channel);
                snprintf(s_watch_current_video.channel, sizeof(s_watch_current_video.channel), "%s", shorts_meta_channel);
                player_is_subscribed = player_subscription_state();
                if (active_view == 1 && shorts_index < online_video_count &&
                    strcmp(online_videos[shorts_index].id, shorts_meta_video_id) == 0) {
                    snprintf(online_videos[shorts_index].channel,
                             sizeof(online_videos[shorts_index].channel), "%s", shorts_meta_channel);
                }
            }
            if (shorts_meta_avatar_bytes > 64) {
                free_author_avatar_texture();
                player_author_avatar_tex = safe_load_jpeg_thumbnail(
                    shorts_meta_avatar_buf, shorts_meta_avatar_bytes);
                shorts_meta_avatar_bytes = 0;
            }
        }
        s_phone_ui_dirty = 1;
    }

    /* Seguimiento de tiempo real visto para reportar al historial de YouTube solo segun lo visto */
    if (s_watch_has_video && video_player_has_frame() &&
        !(s_watch_session.is_short && s_watch_short_completed) &&
        (player_active || channel_shorts_active || (active_view == 1 && !search_results_active))) {
        VideoPlayerStatus vst = video_player_get_status();
        int is_live_now = (player_video_is_live || s_watch_session.is_live) ? 1 : 0;

        if (vst == VPLAYER_PLAYING) {
            s_watch_playing_frames++;
        }

        if (vst == VPLAYER_PLAYING || vst == VPLAYER_PAUSED) {
            unsigned int real_watched = s_watch_playing_frames / 60;
            unsigned int cur_sec = is_live_now
                ? real_watched
                : (unsigned int)(video_player_get_current_time() / 1000);
            if (!is_live_now && s_watch_session.length_sec > 0 && cur_sec > s_watch_session.length_sec) {
                cur_sec = s_watch_session.length_sec;
            }

            /* En Shorts en bucle: si el tiempo regresa al inicio desde el final o alcanza el ultimo
             * segundo, reportar 1 sola vez como visto completo y no volver a reportar en bucles. */
            if (s_watch_session.is_short && !is_live_now) {
                int looped_back = (s_watch_last_pos_sec >= 3 && cur_sec + 3 < s_watch_last_pos_sec);
                int reached_end = (s_watch_session.length_sec >= 3 &&
                                   real_watched >= 2 &&
                                   cur_sec + 1 >= s_watch_session.length_sec);
                if (looped_back || reached_end) {
                    unsigned int end_mark = (s_watch_session.length_sec > 0)
                        ? s_watch_session.length_sec
                        : (s_watch_max_sec > s_watch_last_pos_sec ? s_watch_max_sec : s_watch_last_pos_sec);
                    complete_short_watch_once(end_mark);
                    goto watch_tracking_done;
                }
            }

            /* Si el usuario adelanto o retrocedio manualmente el video, reiniciar inicio de segmento */
            if (!is_live_now && (cur_sec + 3 < s_watch_last_pos_sec || cur_sec > s_watch_last_pos_sec + 5)) {
                s_watch_seg_start_sec = cur_sec;
                s_watch_last_ping_sec = real_watched;
            }
            s_watch_last_pos_sec = cur_sec;
            if (cur_sec > s_watch_max_sec) {
                s_watch_max_sec = cur_sec;
            }

            unsigned int min_thresh = s_watch_session.is_short ? 3 : 5;
            if (!is_live_now && s_watch_session.length_sec > 0 && s_watch_session.length_sec < min_thresh) {
                min_thresh = 2;
            }
            if (real_watched >= min_thresh) {
                if (!s_watch_marked_local && s_watch_current_video.id[0]) {
                    history_add(&s_watch_current_video);
                    youtube_mark_video_watched(s_watch_current_video.id);
                    s_watch_marked_local = 1;
                }
                if (s_watch_session.valid) {
                    if (!s_watch_session.playback_sent) {
                        unsigned int st = s_watch_seg_start_sec;
                        if (st > cur_sec) st = 0;
                        trigger_watch_ping(st, cur_sec, 0);
                        s_watch_seg_start_sec = cur_sec;
                        s_watch_last_ping_sec = real_watched;
                    } else if (real_watched >= s_watch_last_ping_sec + 15) {
                        unsigned int st = s_watch_seg_start_sec;
                        if (st > cur_sec) st = cur_sec;
                        trigger_watch_ping(st, cur_sec, 0);
                        s_watch_seg_start_sec = cur_sec;
                        s_watch_last_ping_sec = real_watched;
                    }
                }
            }
        } else if (vst == VPLAYER_COMPLETED && !is_live_now) {
            if (s_watch_session.is_short) {
                complete_short_watch_once(s_watch_max_sec);
            } else if (player_active) {
                if (s_watch_session.length_sec > 0) {
                    s_watch_last_pos_sec = s_watch_session.length_sec;
                }
                flush_watch_progress();
            }
        }
    }
watch_tracking_done: ;

    if (player_state == 2) {
        player_state = 0;
        player_error_msg[0] = '\0';
        status_message = i18n_str(STR_PLAYING_VIDEO);
        log_event("player_stream video=%s quality=%up",
                  player_video_id, player_quality);
        video_player_set_video_id(player_video_id);
        video_player_set_start(player_resume_ms);
        if (video_player_open_av(player_url, player_audio_url) < 0) {
            const char *verr = video_player_get_error();
            snprintf(player_error_msg, sizeof(player_error_msg), "%s",
                     (verr && verr[0]) ? verr : i18n_str(STR_ERR_PLAYBACK));
            status_message = player_error_msg;
            player_overlay_timer = 240;
        } else {
            player_resume_ms = 0;
            video_player_set_volume(shorts_muted && (channel_shorts_active || (active_view == 1 && !player_active)) ? 0 : player_volume);
            player_overlay_timer = 180;
        }
    } else if (player_state == -1) {
        snprintf(player_error_msg, sizeof(player_error_msg), "%s",
                 player_video_is_live
                     ? i18n_str(STR_ERR_LIVE_RETRY)
                     : i18n_str(STR_ERR_STREAM));
        status_message = player_error_msg;
        log_event("player_stream_failed video=%s", player_video_id);
        player_state = 0;
        player_overlay_timer = 240;
    }

    if ((player_active || (active_view == 1 && !search_results_active)) &&
        player_error_msg[0] == '\0' &&
        video_player_get_status() == VPLAYER_ERROR) {
        const char *verr = video_player_get_error();
        snprintf(player_error_msg, sizeof(player_error_msg), "%s",
                 (verr && verr[0]) ? verr : i18n_str(STR_ERR_PLAYBACK));
        status_message = player_error_msg;
        log_event("player_playback_error video=%s msg=%s", player_video_id, player_error_msg);
        player_overlay_timer = 240;
    }
}

/* The account's lists can be long: only pictures near the visible rows are kept
 * in memory, and further parts are fetched when the end comes near. */
static void update_list_loading(void)
{
    ++loading_frame;
    if (search_worker_state == 2) {
        clear_thumbnails(search_thumbnails);
        memset(search_thumb_missing, 0, sizeof(search_thumb_missing));
        search_worker_state = 0;
        status_message = i18n_str(STR_SELECT_VIDEO_HINT);
        log_event("list_loaded kind=%d count=%u", search_kind, search_video_count);
    } else if (search_worker_state == 4) {
        if (!can_decode_thumbnail_this_frame()) return;
        unsigned int i = search_thumbnail_index;
        if (search_thumbnails[i]) {
            vita2d_wait_rendering_done();
            vita2d_free_texture(search_thumbnails[i]);
        }
        search_thumbnails[i] = safe_load_jpeg_thumbnail(search_thumbnail_buffer,
                                                        search_thumbnail_bytes);
        if (!search_thumbnails[i]) search_thumb_missing[i] = 1;
        search_worker_state = 0;
    } else if (search_worker_state == 5) {
        search_thumb_missing[search_thumbnail_index] = 1;
        search_worker_state = 0;
    } else if (search_worker_state == -1) {
        search_list_failed = 1;
        search_worker_state = 0;
        status_message = i18n_str(STR_LIST_FAILED);
        log_event("list_failed kind=%d", search_kind);
    }
    if (search_worker_state != 0 || search_thread < 0) return;

    int step = next_list_step(search_videos, search_thumbnails, search_thumb_missing, search_video_count,
                              search_list_more[0] && search_video_count < SEARCH_LIST_CAPACITY,
                              &search_thumbnail_index);
    if (step) search_worker_state = step;
}

static void update_search_loading(void)
{
    if (!search_results_active && search_thread >= 0 && !search_worker_cancel) {
        cancel_search_worker();
    }
    reap_search_worker_if_done();
    if (search_worker_cancel || !search_results_active) {
        return;
    }

    if (search_kind != LIST_OF_SEARCH) {
        update_list_loading();
        return;
    }

    if (search_worker_state == 2) {
        clear_thumbnails(search_thumbnails);
        clear_thumbnails(home_shorts_thumbnails);
        search_thumbnail_index = 0;
        search_worker_state = search_video_count > 0 ? 3 : (home_shorts_count > 0 ? 6 : 0);
        status_message = i18n_str(STR_SEARCH_LOADING_THUMBS);
        log_event("youtube_search videos=%u shorts=%u", search_video_count, home_shorts_count);
    }

    if (search_worker_state == 4) {
        if (!can_decode_thumbnail_this_frame()) {
            return;
        }
        if (search_thumbnail_index < ONLINE_VIDEO_CAPACITY) {
            if (search_thumbnails[search_thumbnail_index]) {
                vita2d_wait_rendering_done();
                vita2d_free_texture(search_thumbnails[search_thumbnail_index]);
                search_thumbnails[search_thumbnail_index] = NULL;
            }
            search_thumbnails[search_thumbnail_index] =
                safe_load_jpeg_thumbnail(search_thumbnail_buffer,
                                         search_thumbnail_bytes);
        }
        ++search_thumbnail_index;
        if (!home_shorts_thumbs_done &&
            (search_thumbnail_index == 3 || search_thumbnail_index >= search_video_count)) {
            home_shorts_thumb_idx = 0;
            search_worker_state = 6;
        } else if (search_thumbnail_index >= search_video_count) {
            search_worker_state = 0;
            status_message = i18n_str(STR_RESULTS_READY);
            log_event("youtube_search thumbnails_loaded=%u", search_video_count);
        } else {
            search_worker_state = 3;
        }
    } else if (search_worker_state == 5) {
        ++search_thumbnail_index;
        if (!home_shorts_thumbs_done &&
            (search_thumbnail_index == 3 || search_thumbnail_index >= search_video_count)) {
            home_shorts_thumb_idx = 0;
            search_worker_state = 6;
        } else if (search_thumbnail_index >= search_video_count) {
            search_worker_state = 0;
            status_message = i18n_str(STR_RESULTS_READY);
        } else {
            search_worker_state = 3;
        }
    } else if (search_worker_state == 7) {
        if (!can_decode_thumbnail_this_frame()) {
            return;
        }
        if (home_shorts_thumb_idx < HOME_SHORTS_SHELF_COLS &&
            home_shorts_thumb_idx < ONLINE_VIDEO_CAPACITY) {
            if (home_shorts_thumbnails[home_shorts_thumb_idx]) {
                vita2d_wait_rendering_done();
                vita2d_free_texture(home_shorts_thumbnails[home_shorts_thumb_idx]);
                home_shorts_thumbnails[home_shorts_thumb_idx] = NULL;
            }
            home_shorts_thumbnails[home_shorts_thumb_idx] =
                safe_load_jpeg_thumbnail(search_thumbnail_buffer, search_thumbnail_bytes);
        }
        ++home_shorts_thumb_idx;
        unsigned int max_sh = home_shorts_count < HOME_SHORTS_SHELF_COLS ? home_shorts_count : HOME_SHORTS_SHELF_COLS;
        if (home_shorts_thumb_idx >= max_sh) {
            home_shorts_thumbs_done = 1;
            if (search_thumbnail_index < search_video_count) {
                search_worker_state = 3;
            } else {
                search_worker_state = 0;
                status_message = i18n_str(STR_RESULTS_READY);
            }
        } else {
            search_worker_state = 6;
        }
    } else if (search_worker_state == 8) {
        ++home_shorts_thumb_idx;
        unsigned int max_sh = home_shorts_count < HOME_SHORTS_SHELF_COLS ? home_shorts_count : HOME_SHORTS_SHELF_COLS;
        if (home_shorts_thumb_idx >= max_sh) {
            home_shorts_thumbs_done = 1;
            if (search_thumbnail_index < search_video_count) {
                search_worker_state = 3;
            } else {
                search_worker_state = 0;
                status_message = i18n_str(STR_RESULTS_READY);
            }
        } else {
            search_worker_state = 6;
        }
    } else if (search_worker_state == -1) {
        search_worker_state = 0;
        status_message = i18n_str(STR_OFFLINE_LOCAL);
        log_event("youtube_search failed");
    }
    ++loading_frame;
}

static void free_channel_textures(void)
{
    vita2d_wait_rendering_done();
    if (channel_banner_tex) {
        vita2d_free_texture(channel_banner_tex);
        channel_banner_tex = NULL;
    }
    if (channel_avatar_tex) {
        vita2d_free_texture(channel_avatar_tex);
        channel_avatar_tex = NULL;
    }
    for (unsigned int i = 0; i < CHANNEL_MAX_LIVE; i++) {
        if (channel_live_thumbs[i]) {
            vita2d_free_texture(channel_live_thumbs[i]);
            channel_live_thumbs[i] = NULL;
        }
    }
    for (unsigned int i = 0; i < CHANNEL_MAX_VIDEOS; i++) {
        if (channel_video_thumbs[i]) {
            vita2d_free_texture(channel_video_thumbs[i]);
            channel_video_thumbs[i] = NULL;
        }
    }
    for (unsigned int i = 0; i < CHANNEL_MAX_POSTS; i++) {
        if (channel_post_thumbs[i]) {
            vita2d_free_texture(channel_post_thumbs[i]);
            channel_post_thumbs[i] = NULL;
        }
    }
    for (unsigned int i = 0; i < CHANNEL_MAX_SHORTS; i++) {
        if (channel_short_thumbs[i]) {
            vita2d_free_texture(channel_short_thumbs[i]);
            channel_short_thumbs[i] = NULL;
        }
    }
    vita2d_wait_rendering_done();
}

static void stop_channel_worker(void)
{
    if (channel_thread >= 0) {
        channel_worker_cancel = 1;
        channel_worker_state = -2;
        sceKernelWaitThreadEnd(channel_thread, NULL, NULL);
        sceKernelDeleteThread(channel_thread);
        channel_thread = -1;
    }
    channel_worker_cancel = 0;
    channel_worker_state = 0;
}

static void rebuild_channel_sections(void)
{
    channel_section_count = 0;
    memset(channel_row_x, 0, sizeof(channel_row_x));

    /* 0. Cabecera / Hero del canal (banner + tarjeta + botones Mirar en vivo/Reproducir y Suscribirse) */
    channel_sections[channel_section_count].type = CH_SEC_HEADER;
    channel_sections[channel_section_count].start_idx = 0;
    channel_sections[channel_section_count].count = 2;
    channel_section_count++;

    /* 1. Si el canal esta en directo, la transmision aparece PRIMERO antes de los demas videos */
    if (channel_page.live_count > 0 && channel_section_count < CHANNEL_MAX_SECTIONS) {
        channel_sections[channel_section_count].type = CH_SEC_LIVE;
        channel_sections[channel_section_count].start_idx = 0;
        channel_sections[channel_section_count].count = channel_page.live_count;
        channel_section_count++;
    }

    /* 2. Primera fila de videos normales del canal (hasta 6 en estanteria horizontal) */
    if (channel_page.video_count > 0 && channel_section_count < CHANNEL_MAX_SECTIONS) {
        unsigned int top_cnt = channel_page.video_count > 6 ? 6 : channel_page.video_count;
        channel_sections[channel_section_count].type = CH_SEC_VIDEOS_TOP;
        channel_sections[channel_section_count].start_idx = 0;
        channel_sections[channel_section_count].count = top_cnt;
        channel_section_count++;
    }

    /* 3. Fila de Publicaciones de comunidad (si no tiene publicaciones, se salta directo a Shorts) */
    if (channel_page.post_count > 0 && channel_section_count < CHANNEL_MAX_SECTIONS) {
        channel_sections[channel_section_count].type = CH_SEC_POSTS;
        channel_sections[channel_section_count].start_idx = 0;
        channel_sections[channel_section_count].count = channel_page.post_count;
        channel_section_count++;
    }

    /* 4. Fila de Shorts del canal */
    if (channel_page.shorts_count > 0 && channel_section_count < CHANNEL_MAX_SECTIONS) {
        channel_sections[channel_section_count].type = CH_SEC_SHORTS;
        channel_sections[channel_section_count].start_idx = 0;
        channel_sections[channel_section_count].count = channel_page.shorts_count;
        channel_section_count++;
    }

    /* 5. Resto de videos del canal en filas de 3 tarjetas */
    if (channel_page.video_count > 6) {
        unsigned int off = 6;
        while (off < channel_page.video_count && channel_section_count < CHANNEL_MAX_SECTIONS) {
            unsigned int rem = channel_page.video_count - off;
            channel_sections[channel_section_count].type = CH_SEC_MORE_VIDEOS;
            channel_sections[channel_section_count].start_idx = off;
            channel_sections[channel_section_count].count = rem > 3 ? 3 : rem;
            channel_section_count++;
            off += 3;
        }
    }
}

static int channel_download_and_stage_url(const char *url, int kind, unsigned int idx)
{
    if (channel_worker_cancel || !url || !url[0]) return 0;
    int bytes = http_get_binary(url, channel_img_buf, sizeof(channel_img_buf));
    if (channel_worker_cancel) return 0;
    if (bytes > 64) {
        channel_img_bytes = bytes;
        channel_img_kind = kind;
        channel_img_idx = idx;
        channel_worker_state = 4;
        while (channel_worker_state == 4 && !channel_worker_cancel) {
            sceKernelDelayThread(8000);
        }
        return 1;
    }
    return 0;
}

static int channel_download_and_stage_video(const YoutubeVideo *v, int kind, unsigned int idx)
{
    if (channel_worker_cancel || !v || !v->id[0]) return 0;
    int bytes = youtube_download_thumbnail(v, channel_img_buf, sizeof(channel_img_buf));
    if (channel_worker_cancel) return 0;
    if (bytes > 64) {
        channel_img_bytes = bytes;
        channel_img_kind = kind;
        channel_img_idx = idx;
        channel_worker_state = 4;
        while (channel_worker_state == 4 && !channel_worker_cancel) {
            sceKernelDelayThread(8000);
        }
        return 1;
    }
    return 0;
}

static int channel_worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;

    YoutubeChannelPage tmp_page;
    memset(&tmp_page, 0, sizeof(tmp_page));
    int rc = youtube_get_channel_page(channel_req_id, channel_req_name, &tmp_page);
    if (channel_worker_cancel) return 0;

    if (rc < 0) {
        channel_worker_state = -1;
        return 0;
    }

    channel_page = tmp_page;
    channel_worker_state = 2;
    while (channel_worker_state == 2 && !channel_worker_cancel) {
        sceKernelDelayThread(10000);
    }
    if (channel_worker_cancel) return 0;

    /* Descargar imagenes en orden de prioridad visual */
    if (channel_page.banner_url[0]) {
        channel_download_and_stage_url(channel_page.banner_url, 1, 0);
    }
    if (channel_page.avatar_url[0]) {
        channel_download_and_stage_url(channel_page.avatar_url, 2, 0);
    }
    for (unsigned int i = 0; i < channel_page.live_count && !channel_worker_cancel; i++) {
        channel_download_and_stage_video(&channel_page.live_videos[i], 3, i);
    }
    unsigned int first_vids = channel_page.video_count > 6 ? 6 : channel_page.video_count;
    for (unsigned int i = 0; i < first_vids && !channel_worker_cancel; i++) {
        channel_download_and_stage_video(&channel_page.videos[i], 4, i);
    }
    for (unsigned int i = 0; i < channel_page.post_count && !channel_worker_cancel; i++) {
        if (channel_page.posts[i].image_url[0]) {
            channel_download_and_stage_url(channel_page.posts[i].image_url, 5, i);
        }
    }
    for (unsigned int i = 0; i < channel_page.shorts_count && !channel_worker_cancel; i++) {
        channel_download_and_stage_video(&channel_page.shorts[i], 6, i);
    }
    for (unsigned int i = first_vids; i < channel_page.video_count && !channel_worker_cancel; i++) {
        channel_download_and_stage_video(&channel_page.videos[i], 4, i);
    }

    if (!channel_worker_cancel) {
        channel_worker_state = 0;
    }
    return 0;
}

static void open_channel_view(const char *channel_id, const char *channel_name,
                              const char *handle, const char *subscribers)
{
    /* Si ya esta abierto este mismo canal, solo regresar a el sin recargarlo */
    if (channel_view_active && channel_worker_state != -1 &&
        ((channel_id && channel_id[0] && strcmp(channel_page.channel_id, channel_id) == 0) ||
         (channel_name && channel_name[0] && strcmp(channel_page.name, channel_name) == 0))) {
        channel_is_subscribed = channel_page_subscription_state();
        return;
    }

    stop_channel_worker();
    free_channel_textures();
    memset(&channel_page, 0, sizeof(channel_page));

    snprintf(channel_req_id, sizeof(channel_req_id), "%s", channel_id ? channel_id : "");
    snprintf(channel_req_name, sizeof(channel_req_name), "%s", channel_name ? channel_name : "");

    /* Pre-rellenar datos breves conocidos para que la cabecera muestre el canal de inmediato */
    if (channel_name && channel_name[0]) {
        snprintf(channel_page.name, sizeof(channel_page.name), "%s", channel_name);
    }
    if (handle && handle[0]) {
        snprintf(channel_page.handle, sizeof(channel_page.handle), "%s", handle);
    }
    if (subscribers && subscribers[0]) {
        snprintf(channel_page.subscribers, sizeof(channel_page.subscribers), "%s", subscribers);
    }
    channel_is_subscribed = channel_page_subscription_state();

    channel_view_active = 1;
    channel_focus_sec = 0;
    channel_focus_col = 0;
    channel_scroll = 0.0f;
    channel_follow = 0;
    channel_post_modal_idx = -1;
    channel_desc_modal = 0;
    rebuild_channel_sections();

    channel_worker_cancel = 0;
    channel_worker_state = 1;
    channel_thread = sceKernelCreateThread("VitaTubeChannel", channel_worker,
                                           0x10000100, 256 * 1024, 0, 0, NULL);
    if (channel_thread < 0 || sceKernelStartThread(channel_thread, 0, NULL) < 0) {
        if (channel_thread >= 0) {
            sceKernelDeleteThread(channel_thread);
            channel_thread = -1;
        }
        channel_worker_state = -1;
    }
    status_message = i18n_str(STR_CH_LOADING);
}

static void close_channel_shorts(void)
{
    if (!channel_shorts_active) return;
    flush_watch_progress();
    video_player_close();
    channel_shorts_active = 0;
    shorts_index = saved_feed_shorts_index;
    shorts_playing_index = -1;
    shorts_show_comments = 0;
    shorts_phone_mode = 0;
    player_show_channel_card = 0;
    player_error_msg[0] = '\0';
    status_message = channel_page.name[0] ? channel_page.name : i18n_str(STR_CHANNEL);
}

static void open_channel_short_at(unsigned int idx)
{
    if (idx >= channel_page.shorts_count) return;
    if (!channel_shorts_active) {
        saved_feed_shorts_index = shorts_index;
    }
    channel_shorts_active = 1;
    shorts_phone_mode = 0;
    shorts_show_comments = 0;
    shorts_focus_btn = SHORTS_BTN_LIKE;
    player_show_channel_card = 0;
    sidebar_active = 0;
    start_short_playback(idx);
    status_message = i18n_str(STR_CHANNEL_SHORTS);
}

static void close_channel_view(void)
{
    if (channel_shorts_active) {
        close_channel_shorts();
    }
    stop_channel_worker();
    free_channel_textures();
    channel_view_active = 0;
    channel_post_modal_idx = -1;
    channel_desc_modal = 0;
    status_message = i18n_str(STR_SELECT_VIDEO_HINT);
}

static void update_channel_loading(void)
{
    if (!channel_view_active) return;

    if (channel_worker_state == 2) {
        rebuild_channel_sections();
        channel_is_subscribed = channel_page_subscription_state();
        status_message = channel_page.name[0] ? channel_page.name : i18n_str(STR_CHANNEL_LOADED);
        channel_worker_state = 3;
    } else if (channel_worker_state == 4) {
        if (!can_decode_thumbnail_this_frame()) return;
        vita2d_texture *tex = safe_load_jpeg_thumbnail(channel_img_buf, channel_img_bytes);
        if (tex) {
            if (channel_img_kind == 1) {
                if (channel_banner_tex) vita2d_free_texture(channel_banner_tex);
                channel_banner_tex = tex;
            } else if (channel_img_kind == 2) {
                if (channel_avatar_tex) vita2d_free_texture(channel_avatar_tex);
                channel_avatar_tex = tex;
            } else if (channel_img_kind == 3 && channel_img_idx < CHANNEL_MAX_LIVE) {
                if (channel_live_thumbs[channel_img_idx]) vita2d_free_texture(channel_live_thumbs[channel_img_idx]);
                channel_live_thumbs[channel_img_idx] = tex;
            } else if (channel_img_kind == 4 && channel_img_idx < CHANNEL_MAX_VIDEOS) {
                if (channel_video_thumbs[channel_img_idx]) vita2d_free_texture(channel_video_thumbs[channel_img_idx]);
                channel_video_thumbs[channel_img_idx] = tex;
            } else if (channel_img_kind == 5 && channel_img_idx < CHANNEL_MAX_POSTS) {
                if (channel_post_thumbs[channel_img_idx]) vita2d_free_texture(channel_post_thumbs[channel_img_idx]);
                channel_post_thumbs[channel_img_idx] = tex;
            } else if (channel_img_kind == 6 && channel_img_idx < CHANNEL_MAX_SHORTS) {
                if (channel_short_thumbs[channel_img_idx]) vita2d_free_texture(channel_short_thumbs[channel_img_idx]);
                channel_short_thumbs[channel_img_idx] = tex;
            } else {
                vita2d_free_texture(tex);
            }
        }
        channel_img_bytes = 0;
        channel_worker_state = 3;
    }
}

static void update_startup_loading(void)
{
    /* Incorporar silenciosamente los nuevos videos de Inicio del scroll infinito */
    if (home_more_state == 2) {
        home_more_state = 0;
        if (active_view == 0 && !search_results_active && loaded_feed_view == 0 && home_more_count > 0) {
            /* Si estamos cerca del tope del arreglo y ya bajamos varias filas, liberar las 12 tarjetas mas viejas */
            if (online_video_count + 18 >= ONLINE_VIDEO_CAPACITY && content_offset >= 18 &&
                startup_worker_state == 0) {
                unsigned int drop = 12;
                for (unsigned int i = 0; i < drop; i++) {
                    if (online_thumbnails[i]) {
                        vita2d_wait_rendering_done();
                        vita2d_free_texture(online_thumbnails[i]);
                        online_thumbnails[i] = NULL;
                    }
                }
                for (unsigned int i = drop; i < online_video_count; i++) {
                    online_videos[i - drop] = online_videos[i];
                    online_thumbnails[i - drop] = online_thumbnails[i];
                    online_thumbnails[i] = NULL;
                }
                online_video_count -= drop;
                content_offset -= drop;
                scroll_px -= (float)(drop / CARD_COLUMNS) * CARD_PITCH_Y;
                if (scroll_px < 0.0f) scroll_px = 0.0f;
                if (startup_thumbnail_index >= drop) {
                    startup_thumbnail_index -= drop;
                } else {
                    startup_thumbnail_index = 0;
                }
            }

            unsigned int old_count = online_video_count;
            unsigned int appended = 0;
            for (unsigned int i = 0; i < home_more_count && online_video_count < ONLINE_VIDEO_CAPACITY; i++) {
                int dup = 0;
                for (unsigned int j = 0; j < online_video_count; j++) {
                    if (strcmp(online_videos[j].id, home_more_buf[i].id) == 0) {
                        dup = 1;
                        break;
                    }
                }
                if (!dup) {
                    online_videos[online_video_count] = home_more_buf[i];
                    online_thumbnails[online_video_count] = NULL;
                    online_video_count++;
                    appended++;
                }
            }

            if (appended > 0) {
                vt_log(VT_LOG_INFO, "[Inicio] Scroll infinito: +%u videos (total=%u)",
                       appended, online_video_count);
                /* Despertar al hilo de miniaturas para descargar las tarjetas nuevas */
                if (startup_worker_state == 0 && startup_thread >= 0) {
                    startup_thumbnail_index = old_count;
                    startup_worker_state = 3;
                }
                if (home_more_auto_scroll_pending &&
                    content_offset + (selected_row + 1) * CARD_COLUMNS < online_video_count) {
                    content_offset += (selected_row + 1) * CARD_COLUMNS;
                    selected_row = 0;
                    status_message = i18n_str(STR_MORE_LOADED);
                }
            } else if (home_more_auto_scroll_pending) {
                status_message = i18n_str(STR_NO_MORE);
            }
        } else if (home_more_auto_scroll_pending) {
            status_message = i18n_str(STR_NO_MORE);
        }
        home_more_auto_scroll_pending = 0;
    }

    if (!channel_view_active && !player_active && active_view == 1 && !search_results_active &&
        startup_worker_state == 0 &&
        loaded_feed_view == 1 && online_video_count > 0 && shorts_playing_index < 0) {
        start_short_playback(shorts_index < online_video_count ? shorts_index : 0);
        return;
    }

    if (startup_worker_state == 4) {
        if (!can_decode_thumbnail_this_frame()) {
            return;
        }
        if (startup_thumbnail_index < ONLINE_VIDEO_CAPACITY) {
            vt_log(VT_LOG_DEBUG, "[Inicio] Decodificando miniatura %u bytes=%d",
                   startup_thumbnail_index, startup_thumbnail_bytes);
            if (online_thumbnails[startup_thumbnail_index]) {
                vita2d_wait_rendering_done();
                vita2d_free_texture(online_thumbnails[startup_thumbnail_index]);
                online_thumbnails[startup_thumbnail_index] = NULL;
            }
            online_thumbnails[startup_thumbnail_index] =
                safe_load_jpeg_thumbnail(startup_thumbnail_buffer,
                                         startup_thumbnail_bytes);
            vt_log(VT_LOG_DEBUG, "[Inicio] Miniatura %u textura=%s",
                   startup_thumbnail_index,
                   online_thumbnails[startup_thumbnail_index] ? "ok" : "null");
        }
        ++startup_thumbnail_index;
        /* En Inicio y Tendencias, apenas cargan las 3 primeras miniaturas de arriba, cargar las 5 de la fila de Shorts */
        if ((active_view == 0 || active_view == 2) && !home_shorts_thumbs_done &&
            (startup_thumbnail_index == 3 || startup_thumbnail_index >= online_video_count)) {
            home_shorts_thumb_idx = 0;
            startup_worker_state = 6;
        } else if (startup_thumbnail_index >= online_video_count) {
            startup_worker_state = 0;
            status_message = i18n_str(STR_SELECT_VIDEO_HINT);
            log_event("home_thumbnails_loaded=%u", online_video_count);
        } else {
            startup_worker_state = 3;
        }
    } else if (startup_worker_state == 5) {
        ++startup_thumbnail_index;
        if ((active_view == 0 || active_view == 2) && !home_shorts_thumbs_done &&
            (startup_thumbnail_index == 3 || startup_thumbnail_index >= online_video_count)) {
            home_shorts_thumb_idx = 0;
            startup_worker_state = 6;
        } else if (startup_thumbnail_index >= online_video_count) {
            startup_worker_state = 0;
            status_message = i18n_str(STR_SELECT_VIDEO_HINT);
        } else {
            startup_worker_state = 3;
        }
    } else if (startup_worker_state == 7) {
        if (!can_decode_thumbnail_this_frame()) {
            return;
        }
        if (home_shorts_thumb_idx < HOME_SHORTS_SHELF_COLS &&
            home_shorts_thumb_idx < ONLINE_VIDEO_CAPACITY) {
            if (home_shorts_thumbnails[home_shorts_thumb_idx]) {
                vita2d_wait_rendering_done();
                vita2d_free_texture(home_shorts_thumbnails[home_shorts_thumb_idx]);
                home_shorts_thumbnails[home_shorts_thumb_idx] = NULL;
            }
            home_shorts_thumbnails[home_shorts_thumb_idx] =
                safe_load_jpeg_thumbnail(startup_thumbnail_buffer, startup_thumbnail_bytes);
        }
        ++home_shorts_thumb_idx;
        unsigned int max_sh = home_shorts_count < HOME_SHORTS_SHELF_COLS ? home_shorts_count : HOME_SHORTS_SHELF_COLS;
        if (home_shorts_thumb_idx >= max_sh) {
            home_shorts_thumbs_done = 1;
            startup_worker_state = (startup_thumbnail_index < online_video_count) ? 3 : 0;
        } else {
            startup_worker_state = 6;
        }
    } else if (startup_worker_state == 8) {
        ++home_shorts_thumb_idx;
        unsigned int max_sh = home_shorts_count < HOME_SHORTS_SHELF_COLS ? home_shorts_count : HOME_SHORTS_SHELF_COLS;
        if (home_shorts_thumb_idx >= max_sh) {
            home_shorts_thumbs_done = 1;
            startup_worker_state = (startup_thumbnail_index < online_video_count) ? 3 : 0;
        } else {
            startup_worker_state = 6;
        }
    } else if (startup_worker_state == -1) {
        startup_worker_state = 0;
        status_message = (active_view == 1) ? i18n_str(STR_FAIL_SHORTS)
                       : (active_view == 2) ? i18n_str(STR_FAIL_TRENDING)
                       : i18n_str(STR_OFFLINE_HOME);
        log_event("home_feed_failed view=%u", active_view);
        vt_log(VT_LOG_ERROR, "[Feed] No se pudo cargar la seccion (view=%u)", active_view);
    }
    ++startup_frame;
}

static void save_recent_searches(void)
{
    mkdir("ux0:data/VitaTube", 0777);
    FILE *f = fopen("ux0:data/VitaTube/searches.txt", "w");
    if (!f) return;
    for (unsigned int i = 0; i < recent_search_count; i++) {
        fprintf(f, "%s\n", recent_searches[i]);
    }
    fclose(f);
}

static void load_recent_searches(void)
{
    FILE *f = fopen("ux0:data/VitaTube/searches.txt", "r");
    if (!f) return;
    char line[128];
    unsigned int count = 0;
    while (fgets(line, sizeof(line), f) && count < SEARCH_HISTORY_MAX) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) {
            line[len - 1] = 0;
            len--;
        }
        if (len > 0) {
            strncpy(recent_searches[count], line, sizeof(recent_searches[0]) - 1);
            recent_searches[count][sizeof(recent_searches[0]) - 1] = 0;
            count++;
        }
    }
    if (count > 0) {
        recent_search_count = count;
    }
    fclose(f);
}

static void add_recent_search(const char *query)
{
    if (!query || !query[0]) return;
    for (unsigned int i = 0; i < recent_search_count; i++) {
        if (strcmp(recent_searches[i], query) == 0) {
            char tmp[64];
            strncpy(tmp, recent_searches[i], sizeof(tmp) - 1);
            tmp[sizeof(tmp) - 1] = 0;
            for (unsigned int j = i; j > 0; j--) {
                strcpy(recent_searches[j], recent_searches[j - 1]);
            }
            strcpy(recent_searches[0], tmp);
            save_recent_searches();
            return;
        }
    }
    for (unsigned int j = SEARCH_HISTORY_MAX - 1; j > 0; j--) {
        strcpy(recent_searches[j], recent_searches[j - 1]);
    }
    strncpy(recent_searches[0], query, sizeof(recent_searches[0]) - 1);
    recent_searches[0][sizeof(recent_searches[0]) - 1] = 0;
    if (recent_search_count < SEARCH_HISTORY_MAX) recent_search_count++;
    save_recent_searches();
}

static void keyboard_backspace(void)
{
    size_t len = strlen(keyboard_text);
    if (len == 0) return;
    do --len; while (len > 0 && ((unsigned char)keyboard_text[len] & 0xC0) == 0x80);
    keyboard_text[len] = 0;
}

static void keyboard_append(const char *text)
{
    size_t used = strlen(keyboard_text), length = strlen(text);
    if (used + length < sizeof(keyboard_text)) memcpy(keyboard_text + used, text, length + 1);
}

static float measure_text_width_with_spaces(float scale, const char *s)
{
    if (!s || !s[0]) return 0.0f;
    char probe[160];
    snprintf(probe, sizeof(probe), "%s|", s);
    float w_all = (float)text_width(scale, probe);
    float w_bar = (float)text_width(scale, "|");
    float w = w_all - w_bar;
    return (w > 0.0f) ? w : 0.0f;
}

static void reset_search_scroll(void);

static void open_search_dialog(void)
{
    if (keyboard_active) {
        return;
    }

    /* Detener inmediatamente la descarga de resultados/miniaturas de una busqueda anterior */
    cancel_search_worker();
    if (status_message &&
        (strcmp(status_message, i18n_str(STR_SEARCH_LOADING_THUMBS)) == 0 ||
         strcmp(status_message, i18n_str(STR_SEARCH_SEARCHING)) == 0)) {
        status_message = i18n_str(STR_SEARCH_TYPE_HINT);
    }

    keyboard_text[0] = 0;
    keyboard_row = 1;    /* the first letter, below the digits */
    keyboard_column = 0;
    keyboard_shift = 0;
    keyboard_touch_latched = 0;
    keyboard_active = 1;
    keyboard_target = 0;
    search_section = SEARCH_SECTION_KEYBOARD;
    search_history_selected = 0;
    search_carousel_selected = 0;
    search_watch_selected = 0;
    reset_search_scroll();
    search_symbols_mode = 0;
    search_shift = 0;
    search_latin_keys = 0;
    live_suggestions_count = 0;
    suggestions_last_fetched[0] = 0;
    suggestions_query[0] = 0;
    suggestions_worker_state = 0;
    /* Descargar solo las hasta 12 miniaturas visibles en "Ver de nuevo" al abrir Buscar */
    history_thumb_limit = 12;
    start_history_thumbnails();
    log_event("keyboard_open");
}

static void draw_text(float x, float y, unsigned int color, float scale,
                      const char *text)
{
    text_draw(x, y, color, scale, text);
}

static void draw_text_centered(float cx, float y, unsigned int color, float scale,
                               const char *text)
{
    float x = cx - (float)text_width(scale, text) * 0.5f;
    /* never run into the Shorts video to the left of the action column */
    if (x < cx - 22.0f) x = cx - 22.0f;
    draw_text(x, y, color, scale, text);
}

/* Returns the width; with a fully transparent color it only measures. */
static float draw_text_with_buttons(float x, float y, unsigned int color, float scale,
                                    const char *text)
{
    if (!text) return 0.0f;
    int draw = (color >> 24) != 0;

    /* Determinar si el color de texto es oscuro (ej. boton blanco) para invertir el tinte del icono */
    unsigned int r = color & 0xFF;
    unsigned int g = (color >> 8) & 0xFF;
    unsigned int b = (color >> 16) & 0xFF;
    int dark_text = ((r + g + b) / 3 < 100);
    unsigned int icon_tint = dark_text ? RGBA8(35, 35, 42, 255) : RGBA8(245, 245, 250, 255);

    float cur_x = x;
    const char *p = text;
    char seg[160];

    while (*p) {
        const char *br = strchr(p, '[');
        if (!br) {
            if (draw) text_draw(cur_x, y, color, scale, p);
            cur_x += (float)text_width(scale, p);
            break;
        }

        if (br > p) {
            size_t len = (size_t)(br - p);
            if (len >= sizeof(seg)) len = sizeof(seg) - 1;
            memcpy(seg, p, len);
            seg[len] = '\0';
            if (draw) text_draw(cur_x, y, color, scale, seg);
            cur_x += (float)text_width(scale, seg);
        }

        int icon_id = -1;
        size_t tok_len = 0;
        const char *fallback = NULL;

        if (strncmp(br, "[X]", 3) == 0) {
            icon_id = i18n_enter_is_circle() ? BTN_ICON_CIRCLE : BTN_ICON_CROSS;
            tok_len = 3; fallback = i18n_enter_is_circle() ? "O" : "X";
        } else if (strncmp(br, "[O]", 3) == 0) {
            icon_id = i18n_enter_is_circle() ? BTN_ICON_CROSS : BTN_ICON_CIRCLE;
            tok_len = 3; fallback = i18n_enter_is_circle() ? "X" : "O";
        } else if (strncmp(br, "[T]", 3) == 0) {
            icon_id = BTN_ICON_TRIANGLE; tok_len = 3; fallback = "TRIANGULO";
        } else if (strncmp(br, "[S]", 3) == 0) {
            icon_id = BTN_ICON_SQUARE; tok_len = 3; fallback = "CUADRADO";
        } else if (strncmp(br, "[D]", 3) == 0) {
            icon_id = BTN_ICON_DPAD; tok_len = 3; fallback = "Cruceta";
        } else if (strncmp(br, "[SEL]", 5) == 0) {
            icon_id = BTN_ICON_SELECT; tok_len = 5; fallback = "SELECT";
        } else if (strncmp(br, "[STA]", 5) == 0) {
            icon_id = BTN_ICON_START; tok_len = 5; fallback = "START";
        } else if (strncmp(br, "[L]", 3) == 0) {
            icon_id = BTN_ICON_L; tok_len = 3; fallback = "L";
        } else if (strncmp(br, "[R]", 3) == 0) {
            icon_id = BTN_ICON_R; tok_len = 3; fallback = "R";
        }

        if (icon_id >= 0) {
            vita2d_texture *tex = s_btn_icons[icon_id];
            if (tex) {
                float base_sz = scale * 33.0f;
                if (base_sz < 15.0f) base_sz = 15.0f;
                if (base_sz > 24.0f) base_sz = 24.0f;
                float draw_sz = base_sz * s_btn_icon_meta[icon_id].size_mult;
                float s = draw_sz / s_btn_icon_meta[icon_id].crop_h;
                float draw_w = s_btn_icon_meta[icon_id].crop_w * s;
                /* Centrar verticalmente el icono respecto a la altura de mayusculas de PGF */
                float icon_y = y - (scale * 9.5f) - (draw_sz * 0.5f);

                if (!draw) {
                    /* only measured */
                } else if (dark_text) {
                    vita2d_draw_texture_tint_part_scale(
                        tex, cur_x, icon_y,
                        s_btn_icon_meta[icon_id].crop_x,
                        s_btn_icon_meta[icon_id].crop_y,
                        s_btn_icon_meta[icon_id].crop_w,
                        s_btn_icon_meta[icon_id].crop_h,
                        s, s, icon_tint);
                } else {
                    vita2d_draw_texture_part_scale(
                        tex, cur_x, icon_y,
                        s_btn_icon_meta[icon_id].crop_x,
                        s_btn_icon_meta[icon_id].crop_y,
                        s_btn_icon_meta[icon_id].crop_w,
                        s_btn_icon_meta[icon_id].crop_h,
                        s, s);
                }
                cur_x += draw_w + 3.0f;
            } else if (fallback) {
                if (draw) text_draw(cur_x, y, color, scale, fallback);
                cur_x += (float)text_width(scale, fallback);
            }
            p = br + tok_len;
        } else {
            /* Corchete normal que no es un token de boton */
            char ch[2] = { '[', '\0' };
            if (draw) text_draw(cur_x, y, color, scale, ch);
            cur_x += (float)text_width(scale, ch);
            p = br + 1;
        }
    }
    return cur_x - x;
}

static void draw_hint_right(float right, float y, unsigned int color, float scale,
                            const char *text)
{
    /* measure by drawing off screen, then draw in place */
    float w = draw_text_with_buttons(2000.0f, y, color, scale, text);
    draw_text_with_buttons(right - w, y, color, scale, text);
}

static void keyboard_add_char(char value)
{
    size_t length = strlen(keyboard_text);

    if (length + 1 < sizeof(keyboard_text)) {
        keyboard_text[length] = keyboard_shift
            && value >= 'a' && value <= 'z' ? value - ('a' - 'A') : value;
        keyboard_text[length + 1] = 0;
    }
}

static void keyboard_confirm(void)
{
    if (keyboard_target != 0) {
        if (keyboard_target == 1) {
            strncpy(account_username, keyboard_text,
                    sizeof(account_username) - 1);
            account_username[sizeof(account_username) - 1] = 0;
        } else if (keyboard_target == 2) {
            strncpy(account_password, keyboard_text,
                    sizeof(account_password) - 1);
            account_password[sizeof(account_password) - 1] = 0;
        } else {
            strncpy(account_confirm_password, keyboard_text,
                    sizeof(account_confirm_password) - 1);
            account_confirm_password[sizeof(account_confirm_password) - 1] = 0;
        }
        keyboard_active = 0;
        account_field = keyboard_target;
        account_status = "Campo actualizado";
        return;
    }
    strcpy(search_label, keyboard_text);
    search_kind = LIST_OF_SEARCH;
    search_results_active = search_label[0] != 0;
    if (search_results_active) {
        add_recent_search(search_label);
        if (channel_view_active) {
            close_channel_view();
        }
    }
    keyboard_active = 0;
    sidebar_active = 0;
    active_view = 0;
    selected_row = 0;
    selected_column = 0;
    content_offset = 0;
    if (search_results_active) {
        clear_thumbnails(search_thumbnails);
        search_video_count = 0;
        status_message = i18n_str(STR_SEARCH_SEARCHING);
        start_search_request();
        log_event("youtube_search_started value=%s", search_label);
    } else {
        search_video_count = 0;
        status_message = i18n_str(STR_SEARCH_TYPE_HINT);
    }
    log_event("keyboard_confirm value=%s", search_label);
}

static void keyboard_press(void)
{
    unsigned int length = keyboard_row < 4
        ? (unsigned int)strlen(keyboard_rows[keyboard_row]) : 0;

    if (keyboard_row < 4 && keyboard_column < length) {
        keyboard_add_char(keyboard_rows[keyboard_row][keyboard_column]);
        return;
    }

    if (keyboard_row == 4 && keyboard_column == 0) {
        if (strlen(keyboard_text) > 0) {
            keyboard_text[strlen(keyboard_text) - 1] = 0;
        }
    } else if (keyboard_row == 4 && keyboard_column == 1) {
        keyboard_add_char(' ');
    } else if (keyboard_row == 4 && keyboard_column == 2) {
        keyboard_shift = !keyboard_shift;
    } else if (keyboard_row == 4 && keyboard_column == 3) {
        keyboard_confirm();
    } else if (keyboard_row == 4 && keyboard_column == 4) {
        keyboard_active = 0;
        account_status = keyboard_target != 0 ? "Edicion cancelada" :
            account_status;
        status_message = keyboard_target == 0 ? i18n_str(STR_SEARCH_CANCELLED) : status_message;
    }
}

static void draw_keyboard(void)
{
    unsigned int row;

    vita2d_draw_rectangle(0, 270, 960, 274, RGBA8(20, 20, 20, 250));
    const char *keyboard_title = keyboard_target == 0 ? "Buscar en VitaTube"
        : keyboard_target == 1 ? "Escribe tu usuario"
        : keyboard_target == 2 ? "Escribe tu contrasena"
        : "Confirma tu contrasena";
    const char *keyboard_action = keyboard_target == 0 ? "BUSCAR" : "ACEPTAR";
    draw_text(35, 278, RGBA8(235, 238, 245, 255), 0.72f,
              keyboard_title);
    vita2d_draw_rectangle(35, 285, 890, 38, RGBA8(50, 53, 64, 255));
    draw_text(52, 311, RGBA8(245, 245, 248, 255), 0.8f,
              keyboard_text[0] ? keyboard_text :
              (keyboard_target == 0 ? "Escribe tu busqueda" : "Escribe aqui"));

    for (row = 0; row < 4; ++row) {
        unsigned int column;
        unsigned int length = (unsigned int)strlen(keyboard_rows[row]);
        float width = row == 0 ? 75.0f : 82.0f;
        float start = row == 0 ? 105.0f : 70.0f;

        for (column = 0; column < length; ++column) {
            char label[2] = {keyboard_rows[row][column], 0};
            float x = start + column * width;
            unsigned int color = row == keyboard_row &&
                                 column == keyboard_column
                ? RGBA8(235, 35, 50, 255) : RGBA8(58, 61, 72, 255);
            vita2d_draw_rectangle(x, 325 + row * 36, width - 6, 30, color);
            draw_text(x + 27, 347 + row * 36, RGBA8(245, 245, 248, 255),
                      0.78f, label);
        }
    }

    vita2d_draw_rectangle(35, 470, 175, 42, RGBA8(58, 61, 72, 255));
    vita2d_draw_rectangle(220, 470, 175, 42, RGBA8(58, 61, 72, 255));
    vita2d_draw_rectangle(405, 470, 175, 42, RGBA8(58, 61, 72, 255));
    vita2d_draw_rectangle(590, 470, 175, 42, RGBA8(205, 35, 48, 255));
    vita2d_draw_rectangle(775, 470, 150, 42, RGBA8(58, 61, 72, 255));
    draw_text(70, 497, RGBA8(220, 223, 230, 255), 0.7f, "Borrar");
    draw_text(260, 497, RGBA8(220, 223, 230, 255), 0.7f, "Espacio");
    draw_text(460, 497, RGBA8(220, 223, 230, 255), 0.7f,
              keyboard_shift ? "Mayus: SI" : "Mayus: NO");
    draw_text(650, 497, RGBA8(255, 255, 255, 255), 0.7f, keyboard_action);
    draw_text(820, 497, RGBA8(220, 223, 230, 255), 0.7f, "CERRAR");
}

/* The shapes below are one strip of triangles each. Put together from lines
 * and rectangles they took up to hundreds of drawing operations apiece, and a
 * page full of channel pictures brought the GPU down. */
#define ARC_STEPS 72
#define QUARTER_TURN 1.57079632679f

static vita2d_color_vertex *new_strip(unsigned int count)
{
    return vita2d_pool_memalign(count * sizeof(vita2d_color_vertex), sizeof(vita2d_color_vertex));
}

static void set_vertex(vita2d_color_vertex *vertex, float x, float y, unsigned int color)
{
    vertex->x = x;
    vertex->y = y;
    vertex->z = 0.5f;
    vertex->color = color;
}

/* Steps for a quarter of a circle that look round at this size. */
static unsigned int corner_steps(float r)
{
    return r > 40.0f ? ARC_STEPS / 4 : r > 12.0f ? 9 : 5;
}

static void draw_vertical_gradient(float x, float y, float w, float h,
                                   unsigned int top, unsigned int bottom)
{
    vita2d_color_vertex *strip = new_strip(4);
    if (!strip) return;
    set_vertex(&strip[0], x, y, top);
    set_vertex(&strip[1], x + w, y, top);
    set_vertex(&strip[2], x, y + h, bottom);
    set_vertex(&strip[3], x + w, y + h, bottom);
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, strip, 4);
}

static void draw_rounded_rectangle(float x, float y, float w, float h, float r, unsigned int color)
{
    if (r <= 1.0f || w < 6.0f || h < 6.0f) {
        vita2d_draw_rectangle(x, y, w, h, color);
        return;
    }
    if (r * 2.0f > w) r = w * 0.5f;
    if (r * 2.0f > h) r = h * 0.5f;

    /* from top to bottom, left and right edge in turn */
    const unsigned int steps = corner_steps(r), levels = (steps + 1) * 2;
    vita2d_color_vertex *strip = new_strip(levels * 2);
    if (!strip) return;
    for (unsigned int i = 0; i <= steps; ++i) {
        float angle = QUARTER_TURN * (float)i / (float)steps;
        float inset = r * (1.0f - sinf(angle)), depth = r * (1.0f - cosf(angle));
        unsigned int below = levels - 1 - i;
        set_vertex(&strip[i * 2], x + inset, y + depth, color);
        set_vertex(&strip[i * 2 + 1], x + w - inset, y + depth, color);
        set_vertex(&strip[below * 2], x + inset, y + h - depth, color);
        set_vertex(&strip[below * 2 + 1], x + w - inset, y + h - depth, color);
    }
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, strip, levels * 2);
}

static void draw_rounded_outline(float x, float y, float w, float h, float r, float thickness, unsigned int color)
{
    if (r * 2.0f > w) r = w * 0.5f;
    if (r * 2.0f > h) r = h * 0.5f;
    const unsigned int steps = corner_steps(r), count = (4 * (steps + 1) + 1) * 2;
    const float inner = r > thickness ? r - thickness : 0.0f;
    vita2d_color_vertex *strip = new_strip(count);
    if (!strip) return;
    unsigned int n = 0;
    for (unsigned int corner = 0; corner < 4; ++corner) {
        /* clockwise from the top left */
        float cx = (corner == 1 || corner == 2) ? x + w - r : x + r;
        float cy = corner >= 2 ? y + h - r : y + r;
        for (unsigned int i = 0; i <= steps; ++i) {
            float angle = QUARTER_TURN * ((float)i / (float)steps + (float)corner + 2.0f);
            float c = cosf(angle), v = sinf(angle);
            set_vertex(&strip[n++], cx + c * r, cy + v * r, color);
            set_vertex(&strip[n++], cx + c * inner, cy + v * inner, color);
        }
    }
    strip[n] = strip[0];
    strip[n + 1] = strip[1];
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, strip, count);
}

/* The whole first character of a name, which can be several bytes long. */
static void first_letter(const char *name, const char *otherwise, char out[5])
{
    if (!name || !name[0]) name = otherwise;
    unsigned int n = 0;
    do {
        out[n] = name[n];
        ++n;
    } while (n < 4 && ((unsigned char)name[n] & 0xC0) == 0x80);
    out[n] = '\0';
    if ((unsigned char)out[0] < 0x80) out[0] = (char)toupper((unsigned char)out[0]);
}

static void draw_circle_outline(float cx, float cy, float radius, float thickness, unsigned int color)
{
    const unsigned int count = (ARC_STEPS + 1) * 2;
    vita2d_color_vertex *strip = new_strip(count);
    if (!strip) return;
    for (unsigned int i = 0; i <= ARC_STEPS; ++i) {
        float angle = 6.28318530718f * (float)i / (float)ARC_STEPS;
        float c = cosf(angle), n = sinf(angle);
        set_vertex(&strip[i * 2], cx + c * radius, cy + n * radius, color);
        set_vertex(&strip[i * 2 + 1], cx + c * (radius + thickness), cy + n * (radius + thickness), color);
    }
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, strip, count);
}

/* Covers what lies outside of rounded corners with the background color. */
static void draw_rounded_corner_mask(float x, float y, float w, float h, float r, unsigned int bg_color)
{
    const unsigned int steps = corner_steps(r);
    const unsigned int count = 4 * (steps + 1) * 2;
    vita2d_color_vertex *strip = new_strip(count);
    if (!strip) return;
    unsigned int n = 0;
    for (unsigned int corner = 0; corner < 4; ++corner) {
        /* clockwise from the top left; between two corners the strip runs
         * along the edge and covers nothing */
        int right = corner == 1 || corner == 2, bottom = corner >= 2;
        float corner_x = right ? x + w : x, corner_y = bottom ? y + h : y;
        float cx = right ? x + w - r : x + r, cy = bottom ? y + h - r : y + r;
        for (unsigned int i = 0; i <= steps; ++i) {
            float angle = QUARTER_TURN * ((float)i / (float)steps + (float)corner + 2.0f);
            set_vertex(&strip[n++], corner_x, corner_y, bg_color);
            set_vertex(&strip[n++], cx + cosf(angle) * r, cy + sinf(angle) * r, bg_color);
        }
    }
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, strip, count);
}

static void draw_sidebar_icon(unsigned int index, float y, unsigned int color, int filled)
{
    float cx = 28.0f;
    float cy = y;
    UiIconId id = UI_ICON_CONFIGURACIONES;

    if (index == 0) {
        id = filled ? UI_ICON_CASA : UI_ICON_CASA_LINEAS;
    } else if (index == 1) {
        id = filled ? UI_ICON_SHORTS : UI_ICON_SHORTS_LINEAS;
    } else if (index == 2) {
        id = filled ? UI_ICON_TENDENCIA : UI_ICON_TENDENCIA_LINEAS;
    } else if (index == 3) {
        /* En assets/buttons, suscripciones_lineas.png es la version rellena y suscripciones.png el contorno */
        id = filled ? UI_ICON_SUSCRIPCIONES_LINEAS : UI_ICON_SUSCRIPCIONES;
    } else if (index == 4) {
        id = UI_ICON_HISTORIAL;
    } else if (index == SIDEBAR_CHANNELS) {
        id = filled ? UI_ICON_CANALES : UI_ICON_CANALES_LINEAS;
    } else if (index == SIDEBAR_PLAYLISTS) {
        id = filled ? UI_ICON_PLAYLISTS : UI_ICON_PLAYLISTS_LINEAS;
    } else {
        id = filled ? UI_ICON_CONFIGURACIONES : UI_ICON_CONFIGURACIONES_LINEAS;
    }

    draw_ui_icon(id, cx, cy, 30.0f, color);
}

static void shorten_title(const char *source, char *target,
                          unsigned int target_size)
{
    unsigned int length;

    if (target_size == 0) return;
    if (!source) {
        target[0] = 0;
        return;
    }

    length = (unsigned int)strlen(source);
    if (length + 1 < target_size) {
        strcpy(target, source);
        return;
    }
    if (target_size < 4) {
        strncpy(target, source, target_size - 1);
        target[target_size - 1] = 0;
        return;
    }

    unsigned int max_len = target_size - 4;
    while (max_len > 0 && ((unsigned char)source[max_len] & 0xC0) == 0x80) {
        max_len--;
    }

    memcpy(target, source, max_len);
    target[max_len] = '.';
    target[max_len + 1] = '.';
    target[max_len + 2] = '.';
    target[max_len + 3] = 0;
}

static void format_duration(unsigned int seconds, char *output,
                            unsigned int output_size)
{
    if (seconds >= 3600) {
        snprintf(output, output_size, "%u:%02u:%02u", seconds / 3600,
                 (seconds / 60) % 60, seconds % 60);
    } else {
        snprintf(output, output_size, "%u:%02u", seconds / 60,
                 seconds % 60);
    }
}

static void format_views(unsigned long views, char *output,
                         unsigned int output_size)
{
    if (views >= 1000000) {
        snprintf(output, output_size, "%.1f M", views / 1000000.0);
    } else if (views >= 1000) {
        snprintf(output, output_size, "%.1f K", views / 1000.0);
    } else {
        snprintf(output, output_size, "%lu", views);
    }
}

static vita2d_texture *find_history_card_texture(unsigned int video_index, const YoutubeVideo *hv)
{
    if (!hv || !hv->id[0]) return NULL;
    if (video_index < ONLINE_VIDEO_CAPACITY &&
        history_thumbnails[video_index] &&
        strcmp(history_thumb_ids[video_index], hv->id) == 0) {
        return history_thumbnails[video_index];
    }
    for (unsigned int i = 0; i < ONLINE_VIDEO_CAPACITY; i++) {
        if (history_thumbnails[i] && strcmp(history_thumb_ids[i], hv->id) == 0) {
            return history_thumbnails[i];
        }
    }
    for (unsigned int i = 0; i < home_shorts_count && i < ONLINE_VIDEO_CAPACITY; i++) {
        if (home_shorts_thumbnails[i] && strcmp(home_shorts_videos[i].id, hv->id) == 0) {
            return home_shorts_thumbnails[i];
        }
    }
    for (unsigned int i = 0; i < online_video_count; i++) {
        if (online_thumbnails[i] && strcmp(online_videos[i].id, hv->id) == 0) {
            return online_thumbnails[i];
        }
    }
    for (unsigned int i = 0; i < subs_video_count; i++) {
        if (subs_thumbnails[i] && strcmp(subs_videos[i].id, hv->id) == 0) {
            return subs_thumbnails[i];
        }
    }
    for (unsigned int i = 0; i < search_video_count; i++) {
        if (search_thumbnails[i] && strcmp(search_videos[i].id, hv->id) == 0) {
            return search_thumbnails[i];
        }
    }
    return NULL;
}

static void open_home_short_at(unsigned int short_idx)
{
    if (short_idx >= home_shorts_count) return;
    stop_startup_worker();
    clear_thumbnails(online_thumbnails);
    for (unsigned int i = 0; i < home_shorts_count && i < ONLINE_VIDEO_CAPACITY; i++) {
        online_videos[i] = home_shorts_videos[i];
        online_thumbnails[i] = home_shorts_thumbnails[i];
        home_shorts_thumbnails[i] = NULL;
    }
    online_video_count = home_shorts_count;
    loaded_feed_view = 1;
    active_view = 1;
    selected_sidebar = 1;
    sidebar_active = 0;
    cancel_search_worker();
    search_results_active = 0;
    status_message = i18n_str(STR_PLAYING_SHORTS);
    start_short_playback(short_idx);
    start_shorts_prefetch();
}

static int shelf_exists(void)
{
    if (home_shorts_count == 0) return 0;
    if (search_results_active) return search_kind == LIST_OF_SEARCH;
    return (active_view == 0 || active_view == 2);
}

static int shelf_focused(void)
{
    return has_home_shorts_shelf() && selected_row == 1;
}

/* absolute row of the focused card (not meaningful while the shelf is focused) */
static unsigned int focus_row(void)
{
    return content_offset / grid_columns() + selected_row;
}

static void set_focus_row(unsigned int row)
{
    content_offset = row * grid_columns();
    selected_row = 0;
}

static void set_focus_shelf(void)
{
    content_offset = 0;
    selected_row = 1;
}

static unsigned int grid_total(void)
{
    if (search_results_active) return search_video_count;
    if (active_view == 3) return subs_video_count;
    if (active_view == 4) return history_count();
    return online_video_count;
}

static unsigned int grid_rows(void)
{
    return (grid_total() + grid_columns() - 1) / grid_columns();
}

/* position of a row within the page */
static float row_top(unsigned int row)
{
    float y = (float)row * grid_pitch_y();
    if (row > 0 && shelf_exists()) y += SHELF_BLOCK_H;
    return y;
}

static float grid_row_y(unsigned int row)
{
    return GRID_ORIGIN + row_top(row) - scroll_px;
}

/* y of the "Shorts" header of the home shelf, which follows the first row */
static float shelf_top(void)
{
    return GRID_ORIGIN + CARD_PITCH_Y - scroll_px;
}

static float scroll_limit(void)
{
    unsigned int rows = grid_rows();
    float height = rows ? row_top(rows - 1) + grid_pitch_y() : 0.0f;
    if (shelf_exists() && rows < 2) height = CARD_PITCH_Y + SHELF_BLOCK_H;
    return height > GRID_VIEW_H ? height - GRID_VIEW_H : 0.0f;
}

static void draw_home_shorts_shelf(void)
{
    /* Cabecera "Shorts" con icono rojo de YouTube Shorts a la izquierda */
    float hx = 76.0f;
    float hy = shelf_top();
    vita2d_draw_rectangle(hx + 4.0f, hy + 5.0f, 7.5f, 8.0f, RGBA8(255, 255, 255, 255));
    draw_ui_icon(UI_ICON_SHORTS, hx + 8.0f, hy + 9.0f, 19.0f, RGBA8(255, 0, 35, 255));
    draw_text(hx + 22.0f, hy + 15.0f, RGBA8(255, 255, 255, 255), 0.68f, "Shorts");

    /* 3 puntos verticales a la derecha del encabezado Shorts */
    draw_ui_icon(UI_ICON_TRES_PUNTOS, 934.0f, hy + 10.0f, 14.0f, RGBA8(200, 200, 200, 255));

    unsigned int cols = home_shorts_count < HOME_SHORTS_SHELF_COLS
        ? home_shorts_count : HOME_SHORTS_SHELF_COLS;

    for (unsigned int c = 0; c < cols; c++) {
        float sx = GRID_X + (float)c * SHELF_PITCH_X;
        float sy = hy + 28.0f;
        float sw = SHELF_CARD_W;
        float sh = SHELF_CARD_H;
        int is_sel = (!sidebar_active && shelf_focused() && selected_column == c);

        if (is_sel) {
            draw_rounded_outline(sx - 3.0f, sy - 3.0f, sw + 6.0f, sh + 6.0f, 11.0f, 2.5f,
                                 RGBA8(255, 255, 255, 255));
        }

        const YoutubeVideo *sv = &home_shorts_videos[c];
        vita2d_texture *stex = home_shorts_thumbnails[c];

        if (stex) {
            float tw = (float)vita2d_texture_get_width(stex);
            float th = (float)vita2d_texture_get_height(stex);
            if (tw > 0.0f && th > 0.0f) {
                /* Recortar la franja central vertical 9:16 de la miniatura 16:9 para llenar la tarjeta */
                float target_aspect = sw / sh;
                float crop_w = th * target_aspect;
                if (crop_w > tw) crop_w = tw;
                float crop_x = (tw - crop_w) * 0.5f;
                vita2d_draw_texture_part_scale(stex, sx, sy, crop_x, 0.0f, crop_w, th,
                                               sw / crop_w, sh / th);
            }
        } else {
            draw_rounded_rectangle(sx, sy, sw, sh, 9.0f, RGBA8(32, 32, 36, 255));
            vita2d_draw_fill_circle(sx + sw * 0.5f, sy + sh * 0.5f, 16.0f, RGBA8(48, 48, 54, 255));
            draw_ui_icon(UI_ICON_PLAY, sx + sw * 0.5f + 1.0f, sy + sh * 0.5f, 13.0f, RGBA8(150, 150, 155, 255));
        }

        draw_rounded_corner_mask(sx, sy, sw, sh, 9.0f, RGBA8(15, 15, 15, 255));

        /* Titulo en 2 lineas compactas + 3 puntos a la derecha + visualizaciones */
        const char *raw_t = sv->title[0] ? sv->title : "YouTube Short";
        char l1[96];
        char l2[96] = {0};
        unsigned int kept = text_fit(0.58f, raw_t, sw - 16.0f, l1, sizeof(l1));
        if (raw_t[kept]) {
            unsigned int sp = kept;
            while (sp > kept / 2 && raw_t[sp] != ' ') sp--;
            if (raw_t[sp] != ' ') sp = kept;
            memcpy(l1, raw_t, sp);
            l1[sp] = '\0';
            const char *rem = raw_t + sp;
            while (*rem == ' ') rem++;
            text_fit(0.58f, rem, sw - 4.0f, l2, sizeof(l2));
        }

        draw_text(sx + 2.0f, sy + sh + 20.0f, RGBA8(255, 255, 255, 255),
                               0.58f, l1);
        /* Icono 3 puntos de cada tarjeta Short */
        draw_ui_icon(UI_ICON_TRES_PUNTOS, sx + sw - 5.0f, sy + sh + 14.0f, 14.0f, RGBA8(190, 190, 190, 255));

        float v_y = sy + sh + 42.0f;
        if (l2[0] != '\0') {
            draw_text(sx + 2.0f, v_y, RGBA8(255, 255, 255, 255), 0.58f, l2);
            v_y += 21.0f;
        }

        char v_num[24];
        char v_line[64];
        format_views(sv->views > 0 ? sv->views : 37200, v_num, sizeof(v_num));
        snprintf(v_line, sizeof(v_line), "%s %s", v_num, i18n_str(STR_PLAYER_VIEWS_LONG));
        draw_text(sx + 2.0f, v_y, RGBA8(165, 165, 165, 255), 0.50f, v_line);
    }
}

static void draw_playlist_card(const YoutubeVideo *playlist, vita2d_texture *cover,
                               float x, float y, int selected)
{
    const float w = CARD_W, h = CARD_H;
    if (selected) {
        draw_rounded_outline(x - 3.0f, y - 3.0f, w + 6.0f, h + 6.0f, 13.0f, 2.5f,
                             RGBA8(255, 255, 255, 255));
    }
    float cover_w = cover ? (float)vita2d_texture_get_width(cover) : 0.0f;
    float cover_h = cover ? (float)vita2d_texture_get_height(cover) : 0.0f;
    if (cover_w > 0.0f && cover_h > 0.0f) {
        /* fill the card; albums have square covers */
        float part_h = cover_w * h / w;
        if (part_h > cover_h) part_h = cover_h;
        vita2d_draw_texture_part_scale(cover, x, y, 0.0f, (cover_h - part_h) * 0.5f,
                                       cover_w, part_h, w / cover_w, h / part_h);
    } else {
        draw_rounded_rectangle(x, y, w, h, 10.0f, RGBA8(40, 40, 46, 255));
        /* three lines, as on YouTube's own playlist symbol */
        for (int i = 0; i < 3; ++i) {
            draw_rounded_rectangle(x + w * 0.5f - 34.0f, y + h * 0.5f - 24.0f + (float)i * 20.0f,
                                   i == 2 ? 40.0f : 68.0f, 7.0f, 3.5f, RGBA8(135, 135, 145, 255));
        }
        draw_ui_icon(UI_ICON_PLAY, x + w * 0.5f + 24.0f, y + h * 0.5f + 20.0f, 20.0f,
                     RGBA8(135, 135, 145, 255));
    }
    draw_rounded_corner_mask(x, y, w, h, 10.0f, RGBA8(15, 15, 15, 255));

    if (playlist->published[0]) {
        char size[48];
        text_fit(0.54f, playlist->published, 200.0f, size, sizeof(size));
        float badge_w = (float)text_width(0.54f, size) + 38.0f;
        float badge_x = x + w - badge_w - 8.0f, badge_y = y + h - 32.0f;
        draw_rounded_rectangle(badge_x, badge_y, badge_w, 24.0f, 5.0f, RGBA8(0, 0, 0, 225));
        draw_ui_icon(UI_ICON_PLAY, badge_x + 15.0f, badge_y + 12.0f, 12.0f, RGBA8(255, 255, 255, 255));
        draw_text(badge_x + 28.0f, badge_y + 17.5f, RGBA8(255, 255, 255, 255), 0.54f, size);
    }
    char title[128];
    text_fit(0.66f, playlist->title, w - 8.0f, title, sizeof(title));
    draw_text(x + 2.0f, y + h + 24.0f, RGBA8(255, 255, 255, 255), 0.66f, title);
}

static void draw_card(unsigned int row, unsigned int column)
{
    const float card_w = CARD_W;
    const float card_h = CARD_H;
    const float x = GRID_X + column * grid_pitch_x();
    const float y = grid_row_y(row);
    const unsigned int selected =
        !shelf_focused() && row == focus_row() && column == selected_column && !sidebar_active;

    unsigned int video_index = row * grid_columns() + column;
    const unsigned int remote_view = active_view <= 2;
    const unsigned int is_subs_view = (active_view == 3 && !search_results_active);
    const unsigned int is_history_view = (active_view == 4 && !search_results_active);
    YoutubeVideo *videos = search_results_active ? search_videos : online_videos;
    vita2d_texture **textures = search_results_active
        ? search_thumbnails : online_thumbnails;
    unsigned int video_count = search_results_active
        ? search_video_count : (remote_view ? online_video_count : (is_subs_view ? subs_video_count : (is_history_view ? history_count() : 0)));
    const YoutubeVideo *hist_video = (is_history_view && video_index < video_count) ? history_get(video_index) : NULL;
    const YoutubeVideo *subs_video = (is_subs_view && video_index < video_count) ? &subs_videos[video_index] : NULL;
    const YoutubeVideo *card_video = hist_video ? hist_video : (subs_video ? subs_video : (video_index < video_count ? &videos[video_index] : NULL));

    /* En filas finales parciales, no dibujar tarjetas de relleno falsas */
    if (video_count > 0 && !card_video) {
        return;
    }

    /* Tarjeta de Canal en resultados de busqueda (logo circular grande, nombre, @handle y suscriptores) */
    if (card_video && card_video->is_channel == YT_ITEM_PLAYLIST) {
        draw_playlist_card(card_video, textures[video_index], x, y, (int)selected);
        return;
    }
    if (card_video && card_video->is_channel) {
        /* Subscriptions keep their images apart from Home and search */
        vita2d_texture *av_tex = is_subs_view
            ? (video_index < subs_video_count ? subs_thumbnails[video_index] : NULL)
            : (video_index < video_count ? textures[video_index] : NULL);
        const int small = channel_list_shown();
        float cx = x + (small ? CHANNEL_PITCH_X - 16.0f : card_w) * 0.5f;
        float av_r = small ? 68.0f : 90.0f;
        float av_cy = y + (small ? 74.0f : 110.0f);
        float name_y = y + (small ? 172.0f : 232.0f);
        float handle_y = y + (small ? 194.0f : 256.0f);
        float subs_y = y + 278.0f;
        float name_scale = small ? 0.68f : 0.76f;
        float handle_scale = 0.54f;
        float subs_scale = 0.52f;

        if (av_tex) {
            float tw = (float)vita2d_texture_get_width(av_tex);
            float th = (float)vita2d_texture_get_height(av_tex);
            if (tw > 0.0f && th > 0.0f) {
                vita2d_draw_texture_scale(av_tex, cx - av_r, av_cy - av_r,
                                          (av_r * 2.0f) / tw, (av_r * 2.0f) / th);
                draw_rounded_corner_mask(cx - av_r, av_cy - av_r, av_r * 2.0f, av_r * 2.0f,
                                         av_r, RGBA8(15, 15, 15, 255));
            }
        } else {
            vita2d_draw_fill_circle(cx, av_cy, av_r, RGBA8(52, 95, 175, 255));
            char ci[5];
            first_letter(card_video->title, "C", ci);
            float iscale = 1.80f;
            float iw = (float)text_width(iscale, ci);
            draw_text(cx - iw * 0.5f, av_cy + 20.0f,
                      RGBA8(255, 255, 255, 255), iscale, ci);
        }

        /* Anillo circular blanco continuo rodeando solo el logo del canal cuando tiene el foco */
        if (selected) {
            draw_circle_outline(cx, av_cy, av_r - 0.5f, 3.0f, RGBA8(255, 255, 255, 255));
        }

        char ch_name[128];
        text_fit(name_scale, card_video->title[0] ? card_video->title : i18n_str(STR_CHANNEL),
                 small ? CHANNEL_PITCH_X - 20.0f : card_w - 20.0f, ch_name, sizeof(ch_name));
        float nw = (float)text_width(name_scale, ch_name);
        draw_text(cx - nw * 0.5f, name_y, RGBA8(255, 255, 255, 255), name_scale, ch_name);

        if (card_video->channel[0]) {
            char ch_h[36];
            shorten_title(card_video->channel, ch_h, sizeof(ch_h));
            float hw = (float)text_width(handle_scale, ch_h);
            draw_text(cx - hw * 0.5f, handle_y, RGBA8(170, 173, 182, 255), handle_scale, ch_h);
        }
        if (card_video->published[0] && !small) {
            char ch_s[36];
            shorten_title(card_video->published, ch_s, sizeof(ch_s));
            float sw = (float)text_width(subs_scale, ch_s);
            draw_text(cx - sw * 0.5f, subs_y, RGBA8(150, 153, 162, 255), subs_scale, ch_s);
        }
        return;
    }

    /* Contorno blanco fino si está enfocado (YouTube TV style) */
    if (selected) {
        draw_rounded_outline(x - 3.0f, y - 3.0f, card_w + 6.0f, card_h + 6.0f, 13.0f, 2.5f,
                             RGBA8(255, 255, 255, 255));
    }
    const char *title = card_video
        ? card_video->title
        : (active_view == 3 ? i18n_str(STR_NEED_LOGIN)
           : active_view == 4 ? i18n_str(STR_NO_VIDEO_AVAILABLE)
           : i18n_str(STR_NO_VIDEO_AVAILABLE));
    char visible_title[128];
    char duration_text[16] = {0};
    char views_text[24];
    char metadata[96];
    char visible_metadata[96];
    const char *channel = (card_video && card_video->channel[0])
        ? card_video->channel : i18n_str(STR_UNKNOWN_CHANNEL);

    vita2d_texture *card_tex = NULL;
    if (is_history_view && hist_video) {
        card_tex = find_history_card_texture(video_index, hist_video);
    } else if (is_subs_view && video_index < subs_video_count) {
        card_tex = subs_thumbnails[video_index];
    } else if (!is_history_view && !is_subs_view && video_index < video_count) {
        card_tex = textures[video_index];
    }

    /* Dibujar miniatura con esquinas redondeadas */
    if (card_tex) {
        float texture_width = (float)vita2d_texture_get_width(card_tex);
        float texture_height = (float)vita2d_texture_get_height(card_tex);
        float scale_x = texture_width > 0.0f ? card_w / texture_width : 1.0f;
        float scale_y = texture_height > 0.0f ? card_h / texture_height : 1.0f;
        vita2d_draw_texture_scale(card_tex, x, y, scale_x, scale_y);
    } else {
        draw_rounded_rectangle(x, y, card_w, card_h, 10.0f, RGBA8(32, 32, 32, 255));
    }

    /* Redondear esquinas de la miniatura usando máscara del color de fondo (#0f0f0f) */
    draw_rounded_corner_mask(x, y, card_w, card_h, 10.0f, RGBA8(15, 15, 15, 255));

    if (!card_tex) {
        vita2d_draw_fill_circle(x + card_w * 0.5f, y + card_h * 0.5f, 18.0f, RGBA8(48, 48, 48, 255));
        draw_ui_icon(UI_ICON_PLAY, x + card_w * 0.5f + 1.0f, y + card_h * 0.5f, 14.0f, RGBA8(135, 135, 140, 255));
    }

    if (active_view == 1 && card_video) {
        draw_rounded_rectangle(x + 8.0f, y + 8.0f, 60.0f, 20.0f, 4.0f, RGBA8(204, 0, 0, 230));
        draw_text(x + 14.0f, y + 23.0f, RGBA8(255, 255, 255, 255), 0.48f, "SHORTS");
    }

    /* Badge de duracion o EN VIVO en la esquina inferior derecha */
    if (card_video) {
        if (card_video->is_live) {
            float badge_w = 78.0f;
            float badge_h = 20.0f;
            float badge_x = x + card_w - badge_w - 6.0f;
            float badge_y = y + card_h - badge_h - 6.0f;
            draw_rounded_rectangle(badge_x, badge_y, badge_w, badge_h, 4.0f,
                                  RGBA8(220, 10, 35, 255));
            draw_ui_icon(UI_ICON_DIRECTO, badge_x + 12.0f, badge_y + 10.0f, 14.0f, RGBA8(255, 255, 255, 255));
            draw_text(badge_x + 22.0f, badge_y + 14.5f, RGBA8(255, 255, 255, 255),
                      0.52f, i18n_str(STR_PLAYER_LIVE_BADGE));
        } else if (card_video->duration > 0 && card_video->duration < 86400) {
            format_duration(card_video->duration, duration_text, sizeof(duration_text));
            float tw = (float)text_width(0.44f, duration_text);
            float badge_w = tw + 10.0f;
            float badge_h = 16.0f;
            float badge_x = x + card_w - badge_w - 6.0f;
            float badge_y = y + card_h - badge_h - 6.0f;
            draw_rounded_rectangle(badge_x, badge_y, badge_w, badge_h, 3.5f, RGBA8(0, 0, 0, 225));
            draw_text(badge_x + 5.0f, badge_y + 12.0f, RGBA8(255, 255, 255, 255),
                      0.44f, duration_text);
        }
    }

    /* Jerarquía tipográfica de YouTube TV: Título blanco puro, canal y vistas + tiempo de subida */
    char stats_line[96] = {0};
    char visible_stats[96] = {0};
    char ch_short[64] = {0};
    shorten_title(channel, ch_short, sizeof(ch_short));

    if (card_video) {
        format_views(card_video->views, views_text, sizeof(views_text));
        if (card_video->is_live) {
            snprintf(metadata, sizeof(metadata), "%s  *  %s %s", ch_short, views_text, i18n_str(STR_PLAYER_VIEWERS));
        } else if (card_video->published[0] != '\0') {
            snprintf(metadata, sizeof(metadata), "%s", ch_short);
            snprintf(stats_line, sizeof(stats_line), "%s %s  *  %s", views_text, i18n_str(STR_PLAYER_VIEWS), card_video->published);
        } else {
            snprintf(metadata, sizeof(metadata), "%s  *  %s %s", ch_short, views_text, i18n_str(STR_PLAYER_VIEWS));
        }
    } else {
        snprintf(metadata, sizeof(metadata), "%s", ch_short);
    }

    text_fit(0.66f, title, card_w - 8.0f, visible_title, sizeof(visible_title));
    float title_y = y + card_h + 24.0f;
    draw_text(x + 2.0f, title_y, RGBA8(255, 255, 255, 255),
                           0.66f, visible_title);

    text_fit(0.54f, metadata, card_w - 4.0f, visible_metadata, sizeof(visible_metadata));
    float meta_y = title_y + 21.0f;
    draw_text(x + 2.0f, meta_y, RGBA8(170, 170, 170, 255),
              0.54f, visible_metadata);

    if (stats_line[0] != '\0') {
        text_fit(0.50f, stats_line, card_w - 4.0f, visible_stats, sizeof(visible_stats));
        draw_text(x + 2.0f, meta_y + 19.0f, RGBA8(150, 153, 163, 255),
                  0.50f, visible_stats);
    }
}

/* Picture of the signed-in account, or the first letter of its name. */
static void draw_account_picture(float cx, float cy, float radius, unsigned int background)
{
    float w = account_picture ? (float)vita2d_texture_get_width(account_picture) : 0.0f;
    float h = account_picture ? (float)vita2d_texture_get_height(account_picture) : 0.0f;
    if (w > 0.0f && h > 0.0f) {
        float size = radius * 2.0f;
        vita2d_draw_texture_scale(account_picture, cx - radius, cy - radius, size / w, size / h);
        draw_rounded_corner_mask(cx - radius, cy - radius, size, size, radius, background);
        return;
    }
    char name[96], letter[5];
    account_name(name, sizeof(name));
    first_letter(name, "A", letter);
    float scale = radius * 0.045f;
    vita2d_draw_fill_circle(cx, cy, radius, RGBA8(220, 85, 20, 255));
    draw_text(cx - (float)text_width(scale, letter) * 0.5f, cy + radius * 0.5f,
              RGBA8(255, 255, 255, 255), scale, letter);
}

/* The account window: everything is centred in it. */
#define ACCOUNT_X 140.0f
#define ACCOUNT_Y 40.0f
#define ACCOUNT_W 680.0f
#define ACCOUNT_H 464.0f
#define ACCOUNT_CX (ACCOUNT_X + ACCOUNT_W * 0.5f)

static const PlayerRect account_sign_out_button = {ACCOUNT_CX - 292.0f, 408.0f, 280.0f, 60.0f};
static const PlayerRect account_back_button = {ACCOUNT_CX + 12.0f, 408.0f, 280.0f, 60.0f};
static const PlayerRect account_sign_in_button = {ACCOUNT_CX - 200.0f, 296.0f, 400.0f, 60.0f};

static int in_account_button(const PlayerRect *r, int x, int y)
{
    return (float)x >= r->x && (float)x < r->x + r->w &&
           (float)y >= r->y && (float)y < r->y + r->h;
}

/* A line in the middle of the window, made smaller if it is too long. */
static void draw_account_line(float y, unsigned int color, float scale, const char *text)
{
    float width = draw_text_with_buttons(0.0f, 0.0f, 0, scale, text);
    if (width > ACCOUNT_W - 40.0f) {
        scale *= (ACCOUNT_W - 40.0f) / width;
        width = draw_text_with_buttons(0.0f, 0.0f, 0, scale, text);
    }
    draw_text_with_buttons(ACCOUNT_CX - width * 0.5f, y, color, scale, text);
}

static void draw_account_button(const PlayerRect *r, unsigned int color, const char *text)
{
    const float scale = 0.72f;
    float width = draw_text_with_buttons(0.0f, 0.0f, 0, scale, text);
    draw_rounded_rectangle(r->x, r->y, r->w, r->h, 12.0f, color);
    draw_text_with_buttons(r->x + (r->w - width) * 0.5f, r->y + r->h * 0.5f + 8.0f,
                           RGBA8(255, 255, 255, 255), scale, text);
}

static void draw_account_view(void)
{
    const unsigned int panel = RGBA8(24, 24, 28, 255);
    const unsigned int front = RGBA8(255, 255, 255, 255);
    const unsigned int soft = RGBA8(190, 193, 205, 255);

    vita2d_draw_rectangle(0, 0, 960, 544, RGBA8(15, 15, 15, 255));
    draw_rounded_rectangle(ACCOUNT_X, ACCOUNT_Y, ACCOUNT_W, ACCOUNT_H, 16.0f, panel);
    draw_rounded_outline(ACCOUNT_X, ACCOUNT_Y, ACCOUNT_W, ACCOUNT_H, 16.0f, 2.0f,
                         RGBA8(55, 55, 65, 255));

    /* logo and title together in the middle */
    const char *title = i18n_str(STR_OAUTH_TITLE);
    float left = ACCOUNT_CX - (54.0f + (float)text_width(0.88f, title)) * 0.5f;
    draw_logo(s_logo, left + 21.0f, 82.0f);
    draw_text(left + 54.0f, 91.0f, front, 0.88f, title);
    vita2d_draw_rectangle(ACCOUNT_X + 24.0f, 118.0f, ACCOUNT_W - 48.0f, 1.0f,
                          RGBA8(55, 55, 65, 255));

    if (youtube_is_logged_in()) {
        char name[96], fitted[96], back[48];
        account_name(name, sizeof(name));
        text_fit(1.10f, name, ACCOUNT_W - 60.0f, fitted, sizeof(fitted));
        draw_account_picture(ACCOUNT_CX, 214.0f, 72.0f, panel);
        draw_text(ACCOUNT_CX - (float)text_width(1.10f, fitted) * 0.5f, 332.0f,
                               front, 1.10f, fitted);
        draw_account_line(366.0f, RGBA8(120, 230, 145, 255), 0.70f, i18n_str(STR_OAUTH_ACTIVE));

        snprintf(back, sizeof(back), "[O] %s", i18n_str(STR_PLAYER_BACK));
        draw_account_button(&account_sign_out_button, RGBA8(200, 35, 45, 255),
                            i18n_str(STR_OAUTH_SIGNOUT));
        draw_account_button(&account_back_button, RGBA8(48, 50, 60, 255), back);
        return;
    }

    if (oauth_worker_state == 1) {
        draw_account_line(290.0f, front, 0.78f, i18n_str(STR_OAUTH_CONNECTING));
    } else if (oauth_worker_state == 2 && oauth_device_code.user_code[0] != '\0') {
        draw_account_line(168.0f, soft, 0.68f, i18n_str(STR_OAUTH_STEP1));
        draw_account_line(210.0f, RGBA8(95, 185, 255, 255), 0.95f,
                          oauth_device_code.verification_url[0]
                              ? oauth_device_code.verification_url
                              : "https://www.google.com/device");

        draw_account_line(268.0f, soft, 0.68f, i18n_str(STR_OAUTH_STEP2));
        draw_rounded_rectangle(ACCOUNT_CX - 230.0f, 290.0f, 460.0f, 84.0f, 12.0f,
                               RGBA8(38, 40, 50, 255));
        draw_rounded_outline(ACCOUNT_CX - 230.0f, 290.0f, 460.0f, 84.0f, 12.0f, 2.0f, front);
        draw_account_line(347.0f, front, 1.40f, oauth_device_code.user_code);

        unsigned int lit = (anim_tick / 20) % 3;
        for (unsigned int i = 0; i < 3; ++i) {
            vita2d_draw_fill_circle(ACCOUNT_CX + ((float)i - 1.0f) * 20.0f, 410.0f, 5.0f,
                                    i == lit ? RGBA8(120, 230, 145, 255) : RGBA8(70, 72, 84, 255));
        }
    } else {
        draw_account_line(208.0f, front, 0.78f, i18n_str(STR_OAUTH_INTRO));
        draw_account_line(244.0f, soft, 0.60f, "Google OAuth 2.0 Device Flow");
        draw_account_button(&account_sign_in_button, RGBA8(200, 35, 45, 255),
                            i18n_str(STR_OAUTH_GENERATE));
    }

    draw_account_line(476.0f, RGBA8(145, 148, 158, 255), 0.58f, i18n_str(STR_OAUTH_FOOTER));
}

static void draw_history_icon(float cx, float cy, float r, unsigned int color)
{
    (void)r;
    draw_ui_icon(UI_ICON_HISTORIAL, cx, cy, 15.0f, color);
}

static unsigned int get_search_recommended_count(void)
{
    if (online_video_count > 0) return online_video_count > 12 ? 12 : online_video_count;
    if (subs_video_count > 0) return subs_video_count > 12 ? 12 : subs_video_count;
    return 0;
}

static const YoutubeVideo *get_search_recommended_item(unsigned int idx, vita2d_texture **out_tex)
{
    if (out_tex) *out_tex = NULL;
    if (online_video_count > 0) {
        if (idx >= online_video_count) return NULL;
        const YoutubeVideo *v = &online_videos[idx];
        if (out_tex) *out_tex = online_thumbnails[idx];
        return v;
    }
    if (subs_video_count > 0) {
        if (idx >= subs_video_count) return NULL;
        const YoutubeVideo *v = &subs_videos[idx];
        if (out_tex) *out_tex = subs_thumbnails[idx];
        return v;
    }
    return NULL;
}

/* The search screen is one page: the keyboard with the searches beside it, and
 * two rows of videos below. The page scrolls up and down, the rows sideways.
 * Drawing, buttons and touch all take their places from here. */
#define SEARCH_MARGIN 24.0f
#define SEARCH_BOTTOM 508.0f            /* the key hints are below */
#define SEARCH_TOP 14.0f
#define SEARCH_KEY_H 42.0f
#define SEARCH_KEY_PITCH_Y 46.0f
#define SEARCH_KEY_GAP 4.0f
#define SEARCH_KEYS_W 560.0f
#define SEARCH_KEYS_EDGE 16.0f          /* from the side of the screen */
#define SEARCH_LIST_W 340.0f
#define SEARCH_LIST_TOP 56.0f
#define SEARCH_LIST_PITCH 37.0f
#define SEARCH_LIST_H 34.0f
#define SEARCH_LIST_MAX 5
#define SEARCH_ROW_TOP 280.0f           /* the pictures of the first row */
#define SEARCH_ROW_PITCH 196.0f
#define SEARCH_CARD_W 208.0f
#define SEARCH_CARD_H 117.0f
#define SEARCH_CARD_PITCH 222.0f
#define SEARCH_CARD_TEXT_H 40.0f
#define SEARCH_ROW_MAX 12
#define SEARCH_KEY_ROWS 5
#define SEARCH_SHIFT_ROW 3              /* shift, letters, backspace */
#define SEARCH_BUTTON_ROW 4             /* the one with the space bar */

enum { SEARCH_ROW_RECOMMENDED, SEARCH_ROW_WATCH_AGAIN, SEARCH_ROWS };

typedef struct { float pos, target, velocity; } SearchScroll;
static SearchScroll search_page, search_rows[SEARCH_ROWS];

static void reset_search_scroll(void)
{
    memset(&search_page, 0, sizeof(search_page));
    memset(search_rows, 0, sizeof(search_rows));
}

static float search_keys_x(void)
{
    return youtube_left_keyboard() ? SEARCH_KEYS_EDGE : 960.0f - SEARCH_KEYS_EDGE - SEARCH_KEYS_W;
}

static float search_list_x(void)
{
    return youtube_left_keyboard() ? 960.0f - SEARCH_MARGIN - SEARCH_LIST_W : SEARCH_MARGIN;
}

/* The letters as on a phone set to the language, and the accented ones that go
 * on the page of symbols. A row is as wide as `units` keys. */
typedef struct { const char *letters[3], *accents; unsigned int units; } SearchLayout;

static const SearchLayout search_layouts[I18N_LANG_COUNT] = {
    [I18N_LANG_ES] = { { "qwertyuiop", "asdfghjklñ", "zxcvbnm" }, "áéíóúü¿¡", 10 },
    [I18N_LANG_EN] = { { "qwertyuiop", "asdfghjkl", "zxcvbnm" }, "éñçäöü", 10 },
    [I18N_LANG_PT] = { { "qwertyuiop", "asdfghjklç", "zxcvbnm" }, "ãõáéíóúê", 10 },
    [I18N_LANG_FR] = { { "azertyuiop", "qsdfghjklm", "wxcvbn'" }, "éèàçùêôî", 10 },
    [I18N_LANG_DE] = { { "qwertzuiopü", "asdfghjklöä", "yxcvbnmß" }, "éèàç", 11 },
    [I18N_LANG_IT] = { { "qwertyuiop", "asdfghjkl", "zxcvbnm" }, "àèéìòù", 10 },
    [I18N_LANG_RU] = { { "йцукенгшщзхъ", "фывапролджэ", "ячсмитьбю" }, "ё№", 12 },
    [I18N_LANG_JA] = { { "qwertyuiop", "asdfghjkl", "zxcvbnm" }, "", 10 }
};

typedef enum {
    SEARCH_KEY_TEXT, SEARCH_KEY_SHIFT, SEARCH_KEY_BACKSPACE, SEARCH_KEY_PAGE,
    SEARCH_KEY_ALPHABET, SEARCH_KEY_SPACE, SEARCH_KEY_GO
} SearchKeyKind;

typedef struct {
    SearchKeyKind kind;
    char text[8];
    PlayerRect rect;
} SearchKey;

static unsigned int utf8_length(const char *text)
{
    unsigned int n = 0;
    for (; *text; ++text) n += ((unsigned char)*text & 0xC0) != 0x80;
    return n;
}

/* The capital of a letter with two bytes: Latin-1 and Cyrillic. */
static void utf8_capital(char *text)
{
    unsigned char *c = (unsigned char *)text;
    if (c[0] >= 'a' && c[0] <= 'z') c[0] -= 32;
    else if (c[0] == 0xC3 && c[1] >= 0xA0) c[1] -= 32;
    else if (c[0] == 0xD0 && c[1] >= 0xB0) c[1] -= 32;
    else if (c[0] == 0xD1 && c[1] < 0x90) { c[0] = 0xD0; c[1] += 32; }
}

static int search_has_own_alphabet(void)
{
    return i18n_get_lang() == I18N_LANG_RU;
}

static const SearchLayout *search_layout(void)
{
    return &search_layouts[search_latin_keys ? I18N_LANG_EN : i18n_get_lang()];
}

static const char *search_row_letters(unsigned int row)
{
    static const char *symbols[2] = { "@#&_-()+=%", "*\"':;!?/[]" };
    if (row == 0) return "1234567890";
    if (!search_symbols_mode) return search_layout()->letters[row - 1];
    return row < SEARCH_SHIFT_ROW ? symbols[row - 1] : search_layouts[i18n_get_lang()].accents;
}

static unsigned int search_key_columns(unsigned int row)
{
    if (row == SEARCH_BUTTON_ROW) return search_has_own_alphabet() ? 6 : 5;
    unsigned int letters = utf8_length(search_row_letters(row));
    if (row == SEARCH_SHIFT_ROW) letters += search_symbols_mode ? 1 : 2;
    return letters;
}

static SearchKey search_key(unsigned int row, unsigned int column)
{
    SearchKey key = { SEARCH_KEY_TEXT, "", { 0.0f, 0.0f, 0.0f, 0.0f } };
    const unsigned int columns = search_key_columns(row);
    float x, w;

    if (row == SEARCH_BUTTON_ROW) {
        static const SearchKeyKind kinds[6] = {
            SEARCH_KEY_PAGE, SEARCH_KEY_ALPHABET, SEARCH_KEY_TEXT, SEARCH_KEY_SPACE, SEARCH_KEY_TEXT, SEARCH_KEY_GO
        };
        static const float widths[6] = { 84.0f, 56.0f, 56.0f, 0.0f, 56.0f, 100.0f };
        const unsigned int skipped = columns == 6 ? 6 : 1;      /* without the key for the alphabet */
        const float space = SEARCH_KEYS_W - 296.0f - (columns == 6 ? 56.0f : 0.0f);
        unsigned int at = 0;
        x = 0.0f;
        for (unsigned int i = 0; ; ++at) {
            if (at == skipped) continue;
            w = widths[at] > 0.0f ? widths[at] : space;
            if (i++ == column) break;
            x += w;
        }
        key.kind = kinds[at];
        if (key.kind == SEARCH_KEY_TEXT) strcpy(key.text, at == 2 ? "," : ".");
        else if (key.kind == SEARCH_KEY_SPACE) strcpy(key.text, " ");
    } else {
        const char *letters = search_row_letters(row);
        const unsigned int count = utf8_length(letters);
        const unsigned int shift = row == SEARCH_SHIFT_ROW && !search_symbols_mode;
        const float unit = SEARCH_KEYS_W / (float)(row == 0 || search_symbols_mode ? 10 : search_layout()->units);
        const float edge = unit * 1.5f;

        if (shift && column == 0) {
            key.kind = SEARCH_KEY_SHIFT;
            x = 0.0f;
            w = edge;
        } else if (row == SEARCH_SHIFT_ROW && column == columns - 1) {
            key.kind = SEARCH_KEY_BACKSPACE;
            x = SEARCH_KEYS_W - edge;
            w = edge;
        } else {
            unsigned int i = column - shift, n = 0;
            const char *c = letters;
            /* in the middle; beside a backspace alone, of what that leaves */
            x = (SEARCH_KEYS_W - unit * (float)count) * 0.5f;
            if (row == SEARCH_SHIFT_ROW && !shift) x -= edge * 0.5f;
            x += unit * (float)i;
            w = unit;
            while (i > 0) {
                ++c;
                if (((unsigned char)*c & 0xC0) != 0x80) --i;
            }
            do key.text[n++] = *c++; while (((unsigned char)*c & 0xC0) == 0x80);
            key.text[n] = 0;
            if (search_shift && !search_symbols_mode && row > 0) utf8_capital(key.text);
        }
    }
    key.rect.x = search_keys_x() + x;
    key.rect.y = SEARCH_TOP + (float)row * SEARCH_KEY_PITCH_Y - search_page.pos;
    key.rect.w = w - SEARCH_KEY_GAP;
    key.rect.h = SEARCH_KEY_H;
    return key;
}

/* Suggestions while something is typed, otherwise the latest searches. */
static int search_shows_suggestions(void)
{
    return keyboard_text[0] != 0 && live_suggestions_count > 0;
}

static unsigned int search_list_count(void)
{
    unsigned int count = search_shows_suggestions() ? live_suggestions_count : recent_search_count;
    return count > SEARCH_LIST_MAX ? SEARCH_LIST_MAX : count;
}

static const char *search_list_item(unsigned int i)
{
    return search_shows_suggestions() ? live_suggestions[i] : recent_searches[i];
}

static PlayerRect search_list_rect(unsigned int i)
{
    PlayerRect r = { search_list_x(), SEARCH_LIST_TOP + (float)i * SEARCH_LIST_PITCH - search_page.pos,
                     SEARCH_LIST_W, SEARCH_LIST_H };
    return r;
}

static unsigned int search_row_count(int row)
{
    unsigned int count = row == SEARCH_ROW_WATCH_AGAIN ? history_count() : get_search_recommended_count();
    return count > SEARCH_ROW_MAX ? SEARCH_ROW_MAX : count;
}

static const YoutubeVideo *search_row_video(int row, unsigned int i, vita2d_texture **tex)
{
    const YoutubeVideo *v;
    if (tex) *tex = NULL;
    if (i >= search_row_count(row)) return NULL;
    v = row == SEARCH_ROW_WATCH_AGAIN ? history_get(i) : get_search_recommended_item(i, tex);
    if (v && tex && !*tex) *tex = find_history_card_texture(i, v);
    return v;
}

static PlayerRect search_card_rect(int row, unsigned int i)
{
    PlayerRect r = { SEARCH_MARGIN + (float)i * SEARCH_CARD_PITCH - search_rows[row].pos,
                     SEARCH_ROW_TOP + (float)row * SEARCH_ROW_PITCH - search_page.pos,
                     SEARCH_CARD_W, SEARCH_CARD_H };
    return r;
}

static float search_page_limit(void)
{
    return search_row_count(SEARCH_ROW_WATCH_AGAIN) == 0 ? 0.0f
        : SEARCH_ROW_TOP + SEARCH_ROW_PITCH + SEARCH_CARD_H + SEARCH_CARD_TEXT_H + 8.0f - SEARCH_BOTTOM;
}

static float search_row_limit(int row)
{
    float limit = (float)search_row_count(row) * SEARCH_CARD_PITCH
        - (SEARCH_CARD_PITCH - SEARCH_CARD_W) + 2.0f * SEARCH_MARGIN - 960.0f;
    return limit > 0.0f ? limit : 0.0f;
}

static void draw_search_card(int row, unsigned int i, int focused)
{
    vita2d_texture *t = NULL;
    const YoutubeVideo *v = search_row_video(row, i, &t);
    const PlayerRect r = search_card_rect(row, i);
    if (!v || r.x >= 960.0f || r.x + r.w <= 0.0f) return;

    if (t) {
        float tw = (float)vita2d_texture_get_width(t);
        float th = (float)vita2d_texture_get_height(t);
        vita2d_draw_texture_scale(t, r.x, r.y, tw > 0.0f ? r.w / tw : 1.0f,
                                  th > 0.0f ? r.h / th : 1.0f);
    } else {
        draw_rounded_rectangle(r.x, r.y, r.w, r.h, 8.0f, RGBA8(32, 32, 32, 255));
        draw_ui_icon(UI_ICON_PLAY, r.x + r.w * 0.5f, r.y + r.h * 0.5f, 16.0f, RGBA8(130, 130, 130, 255));
    }
    draw_rounded_corner_mask(r.x, r.y, r.w, r.h, 8.0f, RGBA8(15, 15, 15, 255));
    if (focused) {
        draw_rounded_outline(r.x - 4.0f, r.y - 4.0f, r.w + 8.0f, r.h + 8.0f, 12.0f, 3.0f,
                             RGBA8(255, 255, 255, 255));
    }

    if (v->is_live) {
        const char *label = i18n_str(STR_PLAYER_LIVE_BADGE);
        float bw = (float)text_width(0.52f, label) + 30.0f;
        float bx = r.x + r.w - bw - 6.0f, by = r.y + r.h - 26.0f;
        draw_rounded_rectangle(bx, by, bw, 20.0f, 4.0f, RGBA8(220, 10, 35, 255));
        draw_ui_icon(UI_ICON_DIRECTO, bx + 12.0f, by + 10.0f, 14.0f, RGBA8(255, 255, 255, 255));
        draw_text(bx + 22.0f, by + 14.5f, RGBA8(255, 255, 255, 255), 0.52f, label);
    } else if (v->duration > 0 && v->duration < 86400) {
        char duration[16];
        format_duration(v->duration, duration, sizeof(duration));
        float bw = (float)text_width(0.44f, duration) + 10.0f;
        float bx = r.x + r.w - bw - 6.0f, by = r.y + r.h - 22.0f;
        draw_rounded_rectangle(bx, by, bw, 16.0f, 3.5f, RGBA8(0, 0, 0, 225));
        draw_text(bx + 5.0f, by + 12.0f, RGBA8(255, 255, 255, 255), 0.44f, duration);
    }

    char text[128];
    text_fit(0.56f, v->title[0] ? v->title : "Video", r.w, text, sizeof(text));
    draw_text(r.x, r.y + r.h + 19.0f, RGBA8(255, 255, 255, 255), 0.56f, text);
    text_fit(0.48f, v->channel[0] ? v->channel : "VitaTube", r.w, text, sizeof(text));
    draw_text(r.x, r.y + r.h + 36.0f, RGBA8(160, 160, 160, 255), 0.48f, text);
}

static void draw_search_row(int row)
{
    int again = row == SEARCH_ROW_WATCH_AGAIN;
    unsigned int count = search_row_count(row);
    float y = search_card_rect(row, 0).y;
    if (y - 30.0f >= SEARCH_BOTTOM) return;

    draw_text(SEARCH_MARGIN, y - 12.0f, RGBA8(255, 255, 255, 255), 0.72f,
              i18n_str(again ? STR_SEARCH_WATCH_AGAIN : STR_SEARCH_RECOMMENDED));
    if (count == 0) {
        draw_text(SEARCH_MARGIN, y + 40.0f, RGBA8(145, 148, 158, 255), 0.56f,
                  i18n_str(again ? STR_SEARCH_NO_HISTORY : STR_SEARCH_LOADING_REC));
    }
    int focused = search_section == (again ? SEARCH_SECTION_WATCH_AGAIN : SEARCH_SECTION_CAROUSEL);
    unsigned int selected = again ? search_watch_selected : search_carousel_selected;
    for (unsigned int i = 0; i < count; ++i) draw_search_card(row, i, focused && i == selected);
}

static void draw_search_input_pill(float px, float py, float pw)
{
    draw_rounded_rectangle(px, py, pw, 34.0f, 17.0f, RGBA8(38, 38, 38, 255));
    if (keyboard_text[0] != 0) {
        /* Mostrar siempre el tramo final visible del texto para que el cursor siga exactamente al ultimo caracter o espacio */
        const char *vis_start = keyboard_text;
        float max_txt_w = pw - 36.0f;
        while (*vis_start && measure_text_width_with_spaces(0.70f, vis_start) > max_txt_w) {
            unsigned char ch = (unsigned char)*vis_start;
            if ((ch & 0xE0) == 0xC0) vis_start += 2;
            else if ((ch & 0xF0) == 0xE0) vis_start += 3;
            else if ((ch & 0xF8) == 0xF0) vis_start += 4;
            else vis_start += 1;
        }
        draw_text(px + 18.0f, py + 25.0f, RGBA8(245, 245, 245, 255), 0.70f, vis_start);
        if ((anim_tick / 20) % 2 == 0) {
            float txt_w = measure_text_width_with_spaces(0.70f, vis_start);
            float cursor_x = px + 18.0f + txt_w + 1.0f;
            if (cursor_x > px + pw - 14.0f) cursor_x = px + pw - 14.0f;
            vita2d_draw_rectangle(cursor_x, py + 7.0f, 2.0f, 20.0f, RGBA8(255, 255, 255, 255));
        }
    } else {
        draw_text(px + 18.0f, py + 25.0f, RGBA8(140, 140, 140, 255), 0.70f, i18n_str(STR_SEARCH_PLACEHOLDER));
    }
}

static void draw_search_list(void)
{
    int suggestions = search_shows_suggestions();
    unsigned int count = search_list_count();
    for (unsigned int i = 0; i < count; ++i) {
        const PlayerRect r = search_list_rect(i);
        int focused = search_section == SEARCH_SECTION_HISTORY && search_history_selected == i;
        unsigned int icon = focused ? RGBA8(15, 15, 15, 255) : RGBA8(160, 160, 160, 255);
        char text[96];

        if (focused) draw_rounded_rectangle(r.x, r.y, r.w, r.h, 17.0f, RGBA8(255, 255, 255, 255));
        if (suggestions) draw_ui_icon(UI_ICON_BUSCAR, r.x + 20.0f, r.y + 17.0f, 14.0f, icon);
        else draw_history_icon(r.x + 20.0f, r.y + 17.0f, 5.5f, icon);
        text_fit(0.64f, search_list_item(i), r.w - 56.0f, text, sizeof(text));
        draw_text(r.x + 40.0f, r.y + 24.0f,
                  focused ? RGBA8(15, 15, 15, 255) : RGBA8(210, 210, 210, 255), 0.64f, text);
    }
}

static void draw_shift_icon(float cx, float cy, unsigned int color)
{
    for (int i = 0; i < 10; ++i) {
        vita2d_draw_rectangle(cx - (float)i - 1.0f, cy - 10.0f + (float)i, 2.0f * (float)i + 2.0f, 1.0f, color);
    }
    vita2d_draw_rectangle(cx - 5.0f, cy, 10.0f, 9.0f, color);
}

static void draw_search_keys(void)
{
    for (unsigned int row = 0; row < SEARCH_KEY_ROWS; ++row) {
        for (unsigned int column = 0; column < search_key_columns(row); ++column) {
            const SearchKey key = search_key(row, column);
            const PlayerRect r = key.rect;
            const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
            const int focused = search_section == SEARCH_SECTION_KEYBOARD &&
                                keyboard_row == row && keyboard_column == column;
            const int letter = key.kind == SEARCH_KEY_TEXT || key.kind == SEARCH_KEY_SPACE;
            const unsigned int color = focused ? RGBA8(15, 15, 15, 255) : RGBA8(235, 235, 235, 255);
            const char *label = key.text;
            float scale = 0.88f;

            draw_rounded_rectangle(r.x, r.y, r.w, r.h, 7.0f,
                                   focused ? RGBA8(255, 255, 255, 255)
                                   : key.kind == SEARCH_KEY_GO ? RGBA8(200, 35, 45, 255)
                                   : letter && row > 0 ? RGBA8(58, 58, 64, 255) : RGBA8(34, 34, 38, 255));
            if (key.kind == SEARCH_KEY_BACKSPACE) {
                draw_ui_icon(UI_ICON_BORRAR_LINEAS, cx, cy, 24.0f, color);
                continue;
            }
            if (key.kind == SEARCH_KEY_GO) {
                draw_ui_icon(UI_ICON_BUSCAR, cx, cy, 22.0f, color);
                continue;
            }
            if (key.kind == SEARCH_KEY_SHIFT) {
                draw_shift_icon(cx, cy, search_shift && !focused ? RGBA8(255, 90, 100, 255)
                                        : search_shift ? RGBA8(200, 35, 45, 255) : color);
                continue;
            }
            if (key.kind != SEARCH_KEY_TEXT) {
                scale = 0.62f;
                if (key.kind == SEARCH_KEY_SPACE) label = i18n_str(STR_KEY_SPACE);
                else if (key.kind == SEARCH_KEY_ALPHABET) label = search_latin_keys ? "РУ" : "EN";
                else label = !search_symbols_mode ? "?123"
                           : search_has_own_alphabet() && !search_latin_keys ? "АБВ" : "ABC";
            }
            draw_text(cx - (float)text_width(scale, label) * 0.5f, cy + (scale < 0.8f ? 7.0f : 9.0f),
                      color, scale, label);
        }
    }
}

static void draw_search_view(void)
{
    vita2d_draw_rectangle(0, 0, 960, 544, RGBA8(15, 15, 15, 255));
    draw_search_input_pill(search_list_x(), SEARCH_TOP - search_page.pos, SEARCH_LIST_W);
    draw_search_list();
    draw_search_keys();
    for (int row = 0; row < SEARCH_ROWS; ++row) draw_search_row(row);

    vita2d_draw_rectangle(0, SEARCH_BOTTOM, 960, 544.0f - SEARCH_BOTTOM, RGBA8(15, 15, 15, 255));
    draw_text_with_buttons(SEARCH_MARGIN, 530.0f, RGBA8(120, 120, 120, 255), 0.48f,
                           i18n_str(STR_HINT_SEARCH_SCREEN));
}

static void advance_to_next_short(void)
{
    unsigned int total_sh = active_shorts_count();
    if (total_sh == 0) return;
    if (shorts_index + 1 < total_sh) {
        shorts_auto_advance_pending = 0;
        start_short_playback(shorts_index + 1);
        status_message = channel_shorts_active ? i18n_str(STR_NEXT_CH_SHORT) : i18n_str(STR_NEXT_SHORT);
    } else if (channel_shorts_active) {
        /* En Shorts de un canal nunca mezclar Shorts globales: avisar fin de lista del canal */
        status_message = i18n_str(STR_LAST_CH_SHORT);
    } else {
        /* Nunca borrar la pantalla ni reiniciar la interfaz de Shorts: precargar mas y avanzar automaticamente al llegar */
        shorts_auto_advance_pending = 1;
        if (shorts_prefetch_state == 0) {
            start_shorts_prefetch();
        }
        status_message = i18n_str(STR_LOADING_MORE_SHORTS);
    }
}

/* Region or language changed: feeds have to be fetched again */
static void invalidate_feeds(void)
{
    stop_startup_worker();
    innertube_reset_feed_cache();
    loaded_feed_view = -1;
    drop_subs_feed();
}

/* List shown on top of the settings screen to pick a region or language. */
#define LIST_POPUP_X 280.0f
#define LIST_POPUP_W 400.0f
#define LIST_POPUP_Y 56.0f
#define LIST_POPUP_H 452.0f
#define LIST_Y 110.0f
#define LIST_ROW_H 43.0f
#define LIST_ROWS_SHOWN 9

enum { LIST_NONE, LIST_REGION, LIST_LANGUAGE };

static int list_popup;   /* which list is open */
static unsigned int list_focus;
static float list_scroll;

static unsigned int list_count(void)
{
    return list_popup == LIST_LANGUAGE ? i18n_option_count() : youtube_region_count();
}

static unsigned int list_selected(void)
{
    return list_popup == LIST_LANGUAGE ? i18n_option_selected() : youtube_region_selected();
}

static float list_scroll_limit(void)
{
    int hidden = (int)list_count() - LIST_ROWS_SHOWN;
    return hidden > 0 ? (float)hidden * LIST_ROW_H : 0.0f;
}

static void list_scroll_to_focus(void)
{
    float top = (float)list_focus * LIST_ROW_H;
    float bottom = top + LIST_ROW_H - LIST_ROWS_SHOWN * LIST_ROW_H;
    if (list_scroll > top) list_scroll = top;
    if (list_scroll < bottom) list_scroll = bottom;
}

static void open_list_popup(int list)
{
    list_popup = list;
    list_focus = list_selected();
    /* start with the current choice in the middle */
    list_scroll = ((float)list_focus - LIST_ROWS_SHOWN / 2) * LIST_ROW_H;
    if (list_scroll > list_scroll_limit()) list_scroll = list_scroll_limit();
    if (list_scroll < 0.0f) list_scroll = 0.0f;
    audio_play_select();
}

static void choose_list_option(unsigned int option)
{
    int list = list_popup;
    int changed = option != list_selected();
    list_popup = LIST_NONE;
    audio_play_select();
    if (!changed) return;
    stop_startup_worker();
    if (list == LIST_LANGUAGE) i18n_select_option(option);
    else youtube_select_region(option);
    youtube_save_config();
    invalidate_feeds();
    status_message = i18n_str(list == LIST_LANGUAGE ? STR_STATUS_LANG_UPD
                                                    : STR_STATUS_REGION_UPD);
}

static void draw_list_popup(void)
{
    vita2d_draw_rectangle(0.0f, 0.0f, 960.0f, 544.0f, RGBA8(0, 0, 0, 170));
    draw_rounded_rectangle(LIST_POPUP_X, LIST_POPUP_Y, LIST_POPUP_W, LIST_POPUP_H,
                           14.0f, RGBA8(32, 32, 36, 255));
    draw_text(LIST_POPUP_X + 24.0f, LIST_POPUP_Y + 38.0f, RGBA8(255, 255, 255, 255),
              0.80f, i18n_str(list_popup == LIST_LANGUAGE ? STR_SET_LANGUAGE : STR_SET_REGION));

    vita2d_enable_clipping();
    vita2d_set_clip_rectangle((int)LIST_POPUP_X, (int)LIST_Y,
                              (int)(LIST_POPUP_X + LIST_POPUP_W),
                              (int)(LIST_Y + LIST_ROWS_SHOWN * LIST_ROW_H));
    for (unsigned int i = 0; i < list_count(); ++i) {
        float y = LIST_Y + (float)i * LIST_ROW_H - list_scroll;
        if (y + LIST_ROW_H < LIST_Y ||
            y > LIST_Y + LIST_ROWS_SHOWN * LIST_ROW_H) continue;
        if (i == list_focus) {
            draw_rounded_rectangle(LIST_POPUP_X + 10.0f, y + 2.0f, LIST_POPUP_W - 30.0f,
                                   LIST_ROW_H - 4.0f, 8.0f, RGBA8(70, 70, 76, 255));
        }
        char label[48];
        if (list_popup == LIST_LANGUAGE) i18n_option_label(i, label, sizeof(label));
        else snprintf(label, sizeof(label), "%s", youtube_region_option_label(i));
        draw_text(LIST_POPUP_X + 28.0f, y + 29.0f, RGBA8(255, 255, 255, 255), 0.72f, label);
        if (i == list_selected()) {
            vita2d_draw_fill_circle(LIST_POPUP_X + LIST_POPUP_W - 46.0f,
                                    y + LIST_ROW_H * 0.5f, 6.0f, RGBA8(255, 40, 60, 255));
        }
    }
    vita2d_disable_clipping();

    float limit = list_scroll_limit();
    if (limit > 0.0f) {
        float track_h = LIST_ROWS_SHOWN * LIST_ROW_H;
        float thumb_h = track_h * track_h / (track_h + limit);
        draw_rounded_rectangle(LIST_POPUP_X + LIST_POPUP_W - 12.0f,
                               LIST_Y + (track_h - thumb_h) * list_scroll / limit,
                               4.0f, thumb_h, 2.0f, RGBA8(150, 150, 150, 220));
    }
}

static void switch_to_sidebar_view(unsigned int new_view)
{
    if (channel_shorts_active) {
        close_channel_shorts();
    }
    if (channel_view_active) {
        close_channel_view();
    }
    unsigned int prev_view = active_view;
    if (prev_view == 1 && new_view != 1 && !player_active) {
        flush_watch_progress();
        video_player_close();
        shorts_playing_index = -1;
        shorts_show_comments = 0;
        shorts_phone_mode = 0;
    }

    selected_sidebar = new_view;
    if (new_view == SIDEBAR_CHANNELS || new_view == SIDEBAR_PLAYLISTS) {
        int channels = new_view == SIDEBAR_CHANNELS;
        active_view = channels ? 3 : 4;
        home_more_auto_scroll_pending = 0;
        shorts_touch_start_x = shorts_touch_start_y = -1;
        shorts_swipe_handled = 0;
        open_account_list(channels ? LIST_OF_CHANNELS : LIST_OF_PLAYLISTS,
                          i18n_str(channels ? STR_CHANNELS : STR_PLAYLISTS), 0);
        return;
    }

    active_view = new_view;
    settings_in_group = 0;
    home_more_auto_scroll_pending = 0;
    cancel_search_worker();
    search_results_active = 0;
    search_label[0] = 0;
    sidebar_active = 0;
    content_offset = 0;
    selected_row = 0;
    selected_column = 0;
    shorts_touch_start_x = -1;
    shorts_touch_start_y = -1;
    shorts_swipe_handled = 0;

    if (new_view == 1 && loaded_feed_view == 1 && online_video_count > 0) {
        /* Filtrar cualquier Short que ya haya sido visto antes de volver a mostrar el feed */
        unsigned int write_idx = 0;
        for (unsigned int i = 0; i < online_video_count; i++) {
            if (!youtube_is_video_watched(online_videos[i].id)) {
                if (write_idx != i) {
                    online_videos[write_idx] = online_videos[i];
                    online_thumbnails[write_idx] = online_thumbnails[i];
                    online_thumbnails[i] = NULL;
                }
                write_idx++;
            } else if (online_thumbnails[i]) {
                vita2d_wait_rendering_done();
                vita2d_free_texture(online_thumbnails[i]);
                online_thumbnails[i] = NULL;
            }
        }
        online_video_count = write_idx;
        shorts_index = 0;
        shorts_playing_index = -1;
        if (online_video_count < 4) {
            online_video_count = 0;
        }
    }

    if (new_view == 0 || new_view == 1 || new_view == 2) {
        if (loaded_feed_view != (int)new_view || online_video_count == 0) {
            /* Si ya estamos cargando esta misma vista, no cancelar ni duplicar la peticion */
            if (prev_view == new_view && startup_worker_state == 1) {
                return;
            }
            stop_startup_worker();
            clear_thumbnails(online_thumbnails);
            if (new_view == 0 || new_view == 2) {
                clear_thumbnails(home_shorts_thumbnails);
                home_shorts_count = 0;
                home_shorts_thumbs_done = 0;
            }
            online_video_count = 0;
            shorts_index = 0;
            shorts_playing_index = -1;
            shorts_show_comments = 0;
            status_message = (new_view == 1) ? i18n_str(STR_LOADING_SHORTS)
                           : (new_view == 2) ? i18n_str(STR_LOADING_TRENDING)
                           : i18n_str(STR_LOADING_HOME);
            start_startup_request();
        } else if (new_view == 1 && online_video_count > 0) {
            status_message = i18n_str(STR_PLAYING_SHORTS);
            if (shorts_playing_index != (int)shorts_index) {
                start_short_playback(shorts_index < online_video_count ? shorts_index : 0);
            }
        } else {
            status_message = i18n_str(STR_SELECT_VIDEO_HINT);
        }
    } else if (new_view == 3) {
        if (youtube_has_subscriptions()) {
            if (subs_feed_stale && subs_worker_state != 1) drop_subs_feed();
            if (subs_video_count == 0 && subs_worker_state != 1) {
                status_message = i18n_str(STR_SUBS_LOADING);
                start_subs_request();
            } else {
                status_message = i18n_str(STR_NAV_SUBSCRIPTIONS);
            }
        } else {
            status_message = i18n_str(STR_NEED_LOGIN);
        }
    } else if (new_view == 4) {
        history_thumb_limit = ONLINE_VIDEO_CAPACITY;
        start_history_thumbnails();
        status_message = i18n_str(STR_LIBRARY_STATUS);
    } else if (new_view == 5) {
        status_message = i18n_str(STR_SET_TITLE);
    }
}

void home_init(void)
{
    log_event("home_init");
    text_init();
    load_button_icons();
    selected_row = 0;
    selected_column = 0;
    content_offset = 0;
    selected_sidebar = 0;
    active_view = 0;
    player_active = 0;
    search_results_active = 0;
    sidebar_active = 0;
    status_message = i18n_str(STR_SELECT_VIDEO_HINT);
    keyboard_active = 0;
    keyboard_text[0] = 0;
    search_label[0] = 0;
    strncpy(account_username, youtube_username(), sizeof(account_username) - 1);
    account_username[sizeof(account_username) - 1] = 0;
    account_password[0] = 0;
    account_view = 0;
    account_confirm_password[0] = 0;
    account_field = 0;
    account_status = youtube_is_logged_in()
        ? "Sesion guardada en esta consola"
        : "Inicia sesion con Google";
    online_video_count = 0;
    search_video_count = 0;
    drop_subs_feed();
    loaded_feed_view = -1;
    shorts_index = 0;
    shorts_playing_index = -1;
    shorts_focus_btn = SHORTS_BTN_LIKE;
    shorts_show_comments = 0;
    shorts_phone_mode = 0;
    shorts_phone_clockwise = 0;
    s_phone_ui_dirty = 1;
    home_shorts_count = 0;
    home_shorts_thumbs_done = 0;
    anim_tick = 0;
    thumb_nav_cooldown = 0;
    thumb_decoded_this_frame = 0;
    previous_back_touch_y = -1;
    previous_touch_x = -1;
    previous_touch_y = -1;
    touch_wait_release = 0;
    memset(online_thumbnails, 0, sizeof(online_thumbnails));
    memset(home_shorts_thumbnails, 0, sizeof(home_shorts_thumbnails));
    memset(search_thumbnails, 0, sizeof(search_thumbnails));
    memset(subs_thumbnails, 0, sizeof(subs_thumbnails));
    memset(history_thumbnails, 0, sizeof(history_thumbnails));
    memset(history_thumb_ids, 0, sizeof(history_thumb_ids));
    memset(channel_live_thumbs, 0, sizeof(channel_live_thumbs));
    memset(channel_video_thumbs, 0, sizeof(channel_video_thumbs));
    memset(channel_post_thumbs, 0, sizeof(channel_post_thumbs));
    memset(channel_short_thumbs, 0, sizeof(channel_short_thumbs));
    memset(&channel_page, 0, sizeof(channel_page));
    memset(&player_channel_brief, 0, sizeof(player_channel_brief));
    channel_view_active = 0;
    channel_shorts_active = 0;
    saved_feed_shorts_index = 0;
    player_show_channel_card = 0;
    load_recent_searches();
    start_startup_request();
    if (suggestions_thread < 0) {
        suggestions_worker_state = 0;
        suggestions_thread = sceKernelCreateThread("VitaTubeSuggestions", suggestions_worker,
                                                  0x10000100, 64 * 1024, 0, 0, NULL);
        if (suggestions_thread >= 0) {
            sceKernelStartThread(suggestions_thread, 0, NULL);
        }
    }
}

/* A finger counts as a tap only if it lifts again without having moved more
 * than TOUCH_SLOP; otherwise it is a drag. Vertical drags report one step per
 * TOUCH_STEP pixels, sideways swipes are reported once when the finger lifts. */
#define TOUCH_SLOP 18
#define TOUCH_STEP 90
#define TOUCH_SWIPE 80

/* The bar at the right edge of the channel list: dragging it runs through the
 * whole alphabet, and a bubble shows the letter that has been reached. */
#define LETTER_BAR_X 936.0f
#define LETTER_BAR_Y 92.0f
#define LETTER_BAR_H 406.0f
#define LETTER_THUMB_H 56.0f
#define LETTER_TOUCH_X 900
#define LETTER_FRAMES 45

static unsigned int letter_item, letter_until;

static int on_letter_bar(int x, int y)
{
    return channel_list_shown() && !list_popup && scroll_limit() > 0.0f &&
           x >= LETTER_TOUCH_X && y >= (int)GRID_TOP - 10;
}

static void show_letter(unsigned int item)
{
    letter_item = item < search_video_count ? item : 0;
    letter_until = anim_tick + LETTER_FRAMES;
}

/* The letter of what is seen at the height of the thumb: from the first row at
 * the top of the list to the last one at its end. */
static void show_letter_here(void)
{
    float limit = scroll_limit();
    float at = scroll_px + (limit > 0.0f ? scroll_px / limit : 0.0f) * (GRID_VIEW_H - 1.0f);
    show_letter((unsigned int)(at / CHANNEL_PITCH_Y) * CHANNEL_COLUMNS);
}

/* L and R: to the start of this letter or the one before, or to the next. */
static void jump_to_letter(int direction)
{
    unsigned int at = content_offset + selected_row * grid_columns() + selected_column;
    if (at >= search_video_count) return;
    char here[5], other[5];
    names_letter(search_videos[at].title, here);
    if (direction > 0) {
        unsigned int next = at;
        do {
            if (++next >= search_video_count) return;
            names_letter(search_videos[next].title, other);
        } while (strcmp(here, other) == 0);
        at = next;
    } else {
        unsigned int start = at;
        for (int pass = 0; pass < 2 && start == at && at > 0; ++pass) {
            if (pass) names_letter(search_videos[--start].title, here);
            while (start > 0) {
                names_letter(search_videos[start - 1].title, other);
                if (strcmp(here, other) != 0) break;
                --start;
            }
        }
        at = start;
    }
    set_focus_row(at / grid_columns());
    selected_column = at % grid_columns();
    scroll_px = row_top(focus_row());
    if (scroll_px > scroll_limit()) scroll_px = scroll_limit();
    scroll_vel = 0.0f;
    thumb_nav_cooldown = THUMB_PAUSE_FRAMES;
    show_letter(at);
}

typedef enum {
    GESTURE_NONE, GESTURE_TAP,
    GESTURE_DRAG_UP, GESTURE_DRAG_DOWN,
    GESTURE_SWIPE_LEFT, GESTURE_SWIPE_RIGHT
} Gesture;

static struct {
    int down, dragging, scrolled;
    int fast;   /* on the bar at the right edge */
    int axis;   /* 0 undecided, 1 vertical, 2 horizontal */
    int x0, y0, x, y, anchor_y;
    unsigned int frame;
} s_gesture;

static void draw_letter_bar(void)
{
    float limit = scroll_limit();
    if (limit <= 0.0f) return;
    int held = s_gesture.down && s_gesture.fast && s_gesture.frame == anim_tick;
    float progress = scroll_px / limit;
    if (progress > 1.0f) progress = 1.0f;
    float y = LETTER_BAR_Y + progress * (LETTER_BAR_H - LETTER_THUMB_H);
    float w = held ? 14.0f : 8.0f;
    float x = LETTER_BAR_X + 4.0f - w * 0.5f;
    draw_rounded_rectangle(LETTER_BAR_X + 2.0f, LETTER_BAR_Y, 4.0f, LETTER_BAR_H, 2.0f,
                           RGBA8(45, 45, 48, 255));
    draw_rounded_rectangle(x, y, w, LETTER_THUMB_H, w * 0.5f,
                           held ? RGBA8(255, 255, 255, 255) : RGBA8(150, 150, 150, 255));

    if ((!held && (int)(letter_until - anim_tick) <= 0) || letter_item >= search_video_count) return;
    char letter[5];
    names_letter(search_videos[letter_item].title, letter);
    float cx = LETTER_BAR_X - 62.0f, cy = y + LETTER_THUMB_H * 0.5f;
    vita2d_draw_fill_circle(cx, cy, 40.0f, RGBA8(220, 30, 45, 255));
    draw_text(cx - (float)text_width(1.6f, letter) * 0.5f, cy + 18.0f,
              RGBA8(255, 255, 255, 255), 1.6f, letter);
}

static Gesture gesture_update(const SceTouchData *touch, int *tap_x, int *tap_y)
{
    /* A gesture only continues over consecutive frames: one that another view
     * interrupted must not turn into a tap later. */
    if (s_gesture.frame + 1 != anim_tick || touch_wait_release) s_gesture.down = 0;
    s_gesture.frame = anim_tick;

    if (touch && touch->reportNum > 0) {
        int x = touch->report[0].x / 2;
        int y = touch->report[0].y / 2;
        if (!s_gesture.down) {
            s_gesture.down = 1;
            s_gesture.scrolled = s_gesture.axis = 0;
            /* (the settings lists do not fling, and settings has no grid) */
            s_gesture.dragging = active_view != 5 && !player_active &&
                                 (fabsf(scroll_vel) > 2.0f || fabsf(channel_row_vel) > 2.0f);
            s_gesture.x0 = x;
            s_gesture.y0 = s_gesture.anchor_y = y;
            s_gesture.fast = on_letter_bar(x, y);
            if (s_gesture.fast) {
                s_gesture.dragging = s_gesture.axis = 1;   /* never a tap or a swipe */
            }
        }
        s_gesture.x = x;
        s_gesture.y = y;
        if (abs(x - s_gesture.x0) > TOUCH_SLOP || abs(y - s_gesture.y0) > TOUCH_SLOP) {
            s_gesture.dragging = 1;
            if (!s_gesture.axis) {
                s_gesture.axis = abs(y - s_gesture.y0) >= abs(x - s_gesture.x0) ? 1 : 2;
            }
        }
        if (s_gesture.axis == 1) {
            if (s_gesture.anchor_y - y >= TOUCH_STEP) {
                s_gesture.anchor_y -= TOUCH_STEP;
                s_gesture.scrolled = 1;
                return GESTURE_DRAG_UP;
            }
            if (y - s_gesture.anchor_y >= TOUCH_STEP) {
                s_gesture.anchor_y += TOUCH_STEP;
                s_gesture.scrolled = 1;
                return GESTURE_DRAG_DOWN;
            }
        }
        return GESTURE_NONE;
    }

    if (!s_gesture.down) return GESTURE_NONE;
    s_gesture.down = 0;
    if (!s_gesture.dragging) {
        *tap_x = s_gesture.x0;
        *tap_y = s_gesture.y0;
        return GESTURE_TAP;
    }
    int dx = s_gesture.x - s_gesture.x0;
    if (s_gesture.axis == 2 && abs(dx) >= TOUCH_SWIPE) {
        return dx < 0 ? GESTURE_SWIPE_LEFT : GESTURE_SWIPE_RIGHT;
    }
    return GESTURE_NONE;
}

static float item_top(int item)
{
    return item < 0 ? CARD_PITCH_Y : row_top((unsigned int)item);
}

static float item_height(int item)
{
    return item < 0 ? SHELF_VISIBLE_H
         : channel_list_shown() ? CHANNEL_PITCH_Y : ROW_VISIBLE_H;
}

/* item: a row number, or -1 for the Shorts shelf */
static int focused_item(void)
{
    return shelf_focused() ? -1 : (int)focus_row();
}

/* After scrolling by touch, move the selection onto something on screen. */
static void keep_focus_visible(void)
{
    int current = focused_item();
    float top = item_top(current);
    if (top >= scroll_px - 40.0f &&
        top + item_height(current) <= scroll_px + GRID_VIEW_H + 40.0f) return;

    float middle = scroll_px + GRID_VIEW_H * 0.5f;
    float best_distance = 1.0e9f;
    int best = current;
    for (int item = shelf_exists() ? -1 : 0; item < (int)grid_rows(); ++item) {
        float distance = fabsf(item_top(item) + item_height(item) * 0.5f - middle);
        if (distance < best_distance) {
            best_distance = distance;
            best = item;
        }
    }
    if (best < 0) {
        set_focus_shelf();
        if (selected_column >= home_shorts_count) selected_column = home_shorts_count - 1;
    } else {
        set_focus_row((unsigned int)best);
        if (selected_column >= grid_columns()) selected_column = grid_columns() - 1;
        if (content_offset + selected_column >= grid_total()) selected_column = 0;
    }
}

/* Runs once per frame while a video grid is shown: finger drag and fling, rear
 * pad, and gliding to the selection after it was moved with the buttons. */
static void update_grid_scroll(const SceTouchData *touch_back)
{
    static unsigned int last_frame, more_requested_for;
    static int last_list = -1, last_item, follow, tracking, last_y;
    int list = (int)active_view * 8 + (search_results_active ? 1 + search_kind : 0);
    int item = focused_item();
    int manual = 0;

    if (list != last_list) {
        scroll_px = 0.0f;
        scroll_vel = 0.0f;
        follow = 1;
        last_list = list;
        more_requested_for = 0;
    } else if (item != last_item) {
        follow = 1;
        scroll_vel = 0.0f;
    }
    if (last_frame + 1 != anim_tick) {
        scroll_vel = 0.0f;
        tracking = 0;
        previous_back_touch_y = -1;
    }
    last_frame = anim_tick;

    if (s_gesture.down && s_gesture.frame == anim_tick) {
        if (s_gesture.axis == 1) {
            if (!tracking) {
                tracking = 1;
                last_y = s_gesture.y;
                more_requested_for = 0;
            }
            float delta = (float)(last_y - s_gesture.y);
            last_y = s_gesture.y;
            if (s_gesture.fast) {
                float along = ((float)s_gesture.y - LETTER_BAR_Y - LETTER_THUMB_H * 0.5f) /
                              (LETTER_BAR_H - LETTER_THUMB_H);
                scroll_px = (along < 0.0f ? 0.0f : along > 1.0f ? 1.0f : along) * scroll_limit();
                scroll_vel = 0.0f;
                /* pictures are loaded where the finger rests */
                if (delta != 0.0f) thumb_nav_cooldown = THUMB_PAUSE_FRAMES;
            } else {
                scroll_px += delta;
                scroll_vel = scroll_vel * 0.4f + delta * 0.6f;
            }
            follow = 0;
            manual = 1;
            sidebar_active = 0;
        } else {
            scroll_vel = 0.0f;
        }
    } else {
        tracking = 0;
        if (fabsf(scroll_vel) > 0.5f) {
            scroll_px += scroll_vel;
            scroll_vel *= 0.95f;
            manual = 1;
        } else {
            scroll_vel = 0.0f;
        }
    }

    if (touch_back && touch_back->reportNum > 0) {
        int back_y = touch_back->report[0].y;
        if (previous_back_touch_y >= 0 && back_y != previous_back_touch_y) {
            scroll_px += (float)(back_y - previous_back_touch_y);
            scroll_vel = 0.0f;
            follow = 0;
            manual = 1;
        }
        previous_back_touch_y = back_y;
    } else {
        previous_back_touch_y = -1;
    }

    float limit = scroll_limit();
    if (scroll_px >= limit) {
        scroll_px = limit;
        scroll_vel = 0.0f;
    }
    if (scroll_px <= 0.0f) {
        scroll_px = 0.0f;
        scroll_vel = 0.0f;
    }

    if (manual) {
        keep_focus_visible();
        if (channel_list_shown()) show_letter_here();
        if (active_view == 0 && !search_results_active && online_video_count > 0 &&
            scroll_px > limit - 2.0f * CARD_PITCH_Y && more_requested_for != online_video_count) {
            more_requested_for = online_video_count;
            start_home_more_request();
        }
        if (fabsf(scroll_vel) > 3.0f) thumb_nav_cooldown = THUMB_PAUSE_FRAMES;
    } else if (follow) {
        float top = item_top(item);
        float target = scroll_px;
        if (top < target) target = top;
        else if (top + item_height(item) > target + GRID_VIEW_H) {
            target = top + item_height(item) - GRID_VIEW_H;
        }
        if (item == 0) target = 0.0f;
        if (target > limit) target = limit;
        if (fabsf(target - scroll_px) < 1.5f) {
            scroll_px = target;
            follow = 0;
        } else {
            scroll_px += (target - scroll_px) * 0.3f;
        }
    }
    last_item = focused_item();
}

/* ---- Player overlay layout: suggestions on the left, controls bottom right ---- */
#define PLIST_W 256.0f
#define PLIST_CARD_W 224.0f
#define PLIST_CARD_H 126.0f
#define PLIST_PITCH 136.0f
#define PCTL_W 668.0f
/* Left-handed mode swaps the two sides: suggestions right, controls left. */
#define PLIST_LEFT (youtube_left_handed() ? 960.0f - PLIST_W : 0.0f)
#define PCTL_X (youtube_left_handed() ? 16.0f : 276.0f)
/* floating panels open next to the controls */
#define PANEL_X(width) (youtube_left_handed() ? 24.0f : 960.0f - (width) - 24.0f)
#define PCTL_SIZE 60.0f
#define PCTL_ROW_H 74.0f
#define PCTL_GAP 12.0f


/* Places the control buttons, wrapping into as many rows as needed, and
 * returns the y of the seek bar above them. */
static float player_layout(PlayerRect r[PLAYER_BTN_COUNT])
{
    int row_of[PLAYER_BTN_COUNT];
    int rows = 0;
    float used = 0.0f;

    for (int i = 0; i < PLAYER_BTN_COUNT; ++i) {
        float w = PCTL_SIZE;
        if (i == PLAYER_BTN_PLAY) w = 68.0f;
        if (i == PLAYER_BTN_DESC) {
            w = (float)text_width(0.62f, i18n_str(STR_PLAYER_DESC)) + 36.0f;
        }
        if (i == PLAYER_BTN_SUBS) {
            w = (float)text_width(0.62f, i18n_str(player_is_subscribed
                    ? STR_PLAYER_SUBSCRIBED : STR_PLAYER_SUBSCRIBE)) + 36.0f;
        }
        /* the rating and option icons always start a row of their own */
        if (i > 0 && (i == PLAYER_BTN_LIKE || used + PCTL_GAP + w > PCTL_W)) {
            ++rows;
            used = 0.0f;
        }
        if (used > 0.0f) used += PCTL_GAP;
        r[i].x = used;
        r[i].w = w;
        r[i].h = PCTL_SIZE;
        row_of[i] = rows;
        used += w;
    }
    ++rows;

    float top = 544.0f - 8.0f - (float)rows * PCTL_ROW_H;
    for (int first = 0; first < PLAYER_BTN_COUNT; ) {
        int last = first;
        while (last + 1 < PLAYER_BTN_COUNT && row_of[last + 1] == row_of[first]) ++last;
        float left = PCTL_X + (PCTL_W - (r[last].x + r[last].w)) * 0.5f;
        for (int i = first; i <= last; ++i) {
            r[i].x += left;
            r[i].y = top + (float)row_of[i] * PCTL_ROW_H + (PCTL_ROW_H - PCTL_SIZE) * 0.5f;
        }
        first = last + 1;
    }
    return top - 26.0f;
}

/* Button in the row above (step -1) or below (step 1) closest to `from`, or -1. */
static int player_button_in_next_row(const PlayerRect *r, int from, int step)
{
    float middle = r[from].x + r[from].w * 0.5f;
    float row_y = 0.0f, best_distance = 1.0e9f;
    int best = -1;
    for (int i = from + step; i >= 0 && i < PLAYER_BTN_COUNT; i += step) {
        if (r[i].y == r[from].y) continue;
        if (best >= 0 && r[i].y != row_y) break;
        float distance = fabsf(r[i].x + r[i].w * 0.5f - middle);
        if (distance < best_distance) {
            best_distance = distance;
            best = i;
            row_y = r[i].y;
        }
    }
    return best;
}

static int player_overlay_visible(void)
{
    return player_overlay_timer > 0 || player_state == 1 ||
           video_player_get_status() == VPLAYER_BUFFERING ||
           player_show_desc || player_show_comments || player_show_settings;
}

static float player_bar_part(int x)
{
    float part = ((float)x - PCTL_X) / PCTL_W;
    return part < 0.0f ? 0.0f : part > 1.0f ? 1.0f : part;
}

static unsigned int player_total_sec(void)
{
    if (player_video_duration > 0) return player_video_duration;
    return (unsigned int)(video_player_get_duration() / 1000);
}

/* Follow a finger that started on the seek bar and jump when it is lifted.
 * Sliding far above the bar cancels. Returns 1 while it owns the touch. */
static int player_scrub_update(void)
{
    static int was_down, active;
    int down = s_gesture.down && s_gesture.frame == anim_tick;
    PlayerRect r[PLAYER_BTN_COUNT];
    float bar_y = player_layout(r);

    if (down && !was_down) {
        active = player_overlay_visible() && !player_video_is_live &&
                 player_total_sec() > 0 &&
                 s_gesture.y0 >= bar_y - 30 && s_gesture.y0 <= bar_y + 22 &&
                 s_gesture.x0 >= PCTL_X - 20 && s_gesture.x0 <= PCTL_X + PCTL_W + 20;
    }
    was_down = down;
    if (!active) return 0;

    if (down) {
        player_scrub = s_gesture.y < bar_y - 110 ? -1.0f : player_bar_part(s_gesture.x);
        player_overlay_timer = 240;
    } else {
        if (player_scrub >= 0.0f) {
            video_player_seek_to((uint64_t)(player_scrub * player_total_sec() * 1000.0f));
        }
        player_scrub = -1.0f;
        active = 0;
    }
    return 1;
}

static float player_list_limit(void)
{
    float height = (float)player_related_count * PLIST_PITCH + 10.0f;
    return height > 544.0f ? height - 544.0f : 0.0f;
}

static void player_list_show_focus(void)
{
    float top = (float)player_carousel_idx * PLIST_PITCH;
    float bottom = top + PLIST_PITCH + 10.0f - 544.0f;
    if (player_list_target > top) player_list_target = top;
    if (player_list_target < bottom) player_list_target = bottom;
}

/* Tap while a player settings panel is open: select the row that was hit and
 * return the button press that acts on it. Outside the panel closes it. */
static unsigned int player_panel_tap(int x, int y)
{
    if (player_show_quality_list || player_show_audio_list || player_show_sub_list) {
        float width = player_show_quality_list ? 340.0f : 370.0f;
        if (x < PANEL_X(width) || x > PANEL_X(width) + width || y < 44) return SCE_CTRL_CIRCLE;
        int row = y >= 92 ? (y - 92) / 48 : -1;
        if (row < 0 || row >= 7) return 0;
        if (player_show_quality_list) {
            if (row >= player_quality_opt_count) return SCE_CTRL_CIRCLE;
            player_quality_cursor = row;
        } else if (player_show_audio_list) {
            if (player_audio_scroll + row >= player_audio_opt_count) return SCE_CTRL_CIRCLE;
            player_audio_cursor = player_audio_scroll + row;
        } else {
            if (player_sub_scroll + row >= player_sub_track_count + 1) return SCE_CTRL_CIRCLE;
            player_sub_cursor = player_sub_scroll + row;
        }
        return SCE_CTRL_CROSS;
    }
    int left = (int)PANEL_X(376.0f);
    if (x < left || x > left + 376 || y < 22 || y > 364) return SCE_CTRL_CIRCLE;
    if (y < 70 || y >= 70 + 4 * 64) return 0;
    player_settings_selected = (y - 70) / 64;
    if (player_settings_selected == 3) { /* time: back 30 s, restart, ahead 30 s */
        if (x < left + 130) return SCE_CTRL_LEFT;
        if (x > left + 246) return SCE_CTRL_RIGHT;
    }
    return SCE_CTRL_CROSS;
}

static void player_activate(int button)
{
    switch (button) {
        case PLAYER_BTN_AVATAR:
            player_show_channel_card = 1;
            player_channel_card_btn = 0;
            player_show_desc = 0;
            player_show_comments = 0;
            player_show_settings = 0;
            break;
        case PLAYER_BTN_DESC:
            player_show_desc = !player_show_desc;
            player_show_comments = 0;
            player_show_settings = 0;
            player_show_channel_card = 0;
            break;
        case PLAYER_BTN_SUBS:
            toggle_player_subscription();
            break;
        case PLAYER_BTN_PREV: {
            uint64_t cur_sec = video_player_get_current_time() / 1000;
            if (cur_sec > 3) {
                video_player_seek(-(int64_t)cur_sec);
            } else if (history_count() > 1) {
                const YoutubeVideo *prev = history_get(1);
                if (prev) {
                    YoutubeVideo v = *prev;
                    open_player_for_video(&v);
                }
            }
            break;
        }
        case PLAYER_BTN_PLAY:
            video_player_toggle_pause();
            break;
        case PLAYER_BTN_NEXT: {
            YoutubeVideo next_v;
            if (next_video(&next_v)) {
                open_player_for_video(&next_v);
            } else if (player_related_count > 0) {
                next_v = player_related_videos[0];
                open_player_for_video(&next_v);
            }
            break;
        }
        case PLAYER_BTN_LIKE:
            player_like_state = (player_like_state == 1) ? 0 : 1;
            youtube_set_video_rating(player_video_id, player_like_state);
            break;
        case PLAYER_BTN_DISLIKE:
            player_like_state = (player_like_state == -1) ? 0 : -1;
            youtube_set_video_rating(player_video_id, player_like_state);
            break;
        case PLAYER_BTN_COMMENTS:
            player_show_comments = !player_show_comments;
            player_show_desc = 0;
            player_show_settings = 0;
            shorts_comment_scroll = 0;
            if (player_show_comments && shorts_comment_count == 0 && shorts_meta_state != 1) {
                start_shorts_meta_request(player_video_id);
            }
            break;
        case PLAYER_BTN_SAVE:
            toggle_player_saved();
            break;
        case PLAYER_BTN_SETTINGS:
            player_show_settings = !player_show_settings;
            player_show_quality_list = 0;
            player_show_audio_list = 0;
            player_show_sub_list = 0;
            player_show_desc = 0;
            player_show_comments = 0;
            player_settings_selected = 0;
            break;
        default:
            break;
    }
}

/* The channel page: the banner, then one row of cards per section. Positions are
 * in page pixels; a section starts at the baseline of its title. */
#define CHANNEL_ROWS_TOP 422.0f
#define CHANNEL_TOP_BAR_H 50.0f
#define CHANNEL_VIEW_BOTTOM 514.0f
#define CHANNEL_ROW_X 36.0f

static int channel_section_titled(const ChannelSection *sec)
{
    return sec->type != CH_SEC_MORE_VIDEOS || sec->start_idx == 6;
}

static float channel_section_height(unsigned int index)
{
    const ChannelSection *sec = &channel_sections[index];
    float title = channel_section_titled(sec) ? 14.0f : 0.0f;
    if (sec->type == CH_SEC_HEADER) return CHANNEL_ROWS_TOP;
    if (sec->type == CH_SEC_POSTS) return title + 312.0f;
    if (sec->type == CH_SEC_SHORTS) return title + 304.0f;
    return title + 226.0f;
}

static float channel_section_top(unsigned int index)
{
    float top = 0.0f;
    for (unsigned int i = 0; i < index; ++i) top += channel_section_height(i);
    return top;
}

static float channel_scroll_limit(void)
{
    float limit = channel_section_top(channel_section_count) - CHANNEL_VIEW_BOTTOM;
    return channel_section_count > 1 && limit > 0.0f ? limit : 0.0f;
}

static float channel_card_step(const ChannelSection *sec)
{
    return sec->type == CH_SEC_SHORTS ? 176.0f : sec->type == CH_SEC_POSTS ? 284.0f : 292.0f;
}

static float channel_card_width(const ChannelSection *sec)
{
    return sec->type == CH_SEC_SHORTS ? 162.0f : sec->type == CH_SEC_POSTS ? 268.0f : 274.0f;
}

static float channel_row_limit(const ChannelSection *sec)
{
    if (sec->type == CH_SEC_HEADER || sec->count == 0) return 0.0f;
    float width = (float)(sec->count - 1) * channel_card_step(sec) + channel_card_width(sec);
    float limit = width + 2.0f * CHANNEL_ROW_X - 960.0f;
    return limit > 0.0f ? limit : 0.0f;
}

/* The section at this height of the page, or -1. */
static int channel_section_at(float page_y)
{
    for (unsigned int i = 0; i < channel_section_count; ++i) {
        float top = channel_section_top(i);
        /* the title sits above its baseline */
        if (i > 0 && page_y < top - 22.0f) return (int)i - 1;
        if (i + 1 == channel_section_count && page_y < top + channel_section_height(i)) return (int)i;
    }
    return -1;
}

/* After scrolling by touch, move the selection onto a card on screen. */
static void channel_keep_focus_visible(void)
{
    float top = channel_section_top(channel_focus_sec);
    float bottom = top + channel_section_height(channel_focus_sec) - 22.0f;
    if (top < channel_scroll + CHANNEL_TOP_BAR_H - 40.0f ||
        bottom > channel_scroll + CHANNEL_VIEW_BOTTOM + 40.0f) {
        float middle = channel_scroll + (CHANNEL_TOP_BAR_H + CHANNEL_VIEW_BOTTOM) * 0.5f;
        int section = channel_section_at(middle);
        if (section >= 0 && (unsigned int)section != channel_focus_sec) {
            channel_focus_sec = (unsigned int)section;
            channel_focus_col = 0;
        }
    }

    const ChannelSection *sec = &channel_sections[channel_focus_sec];
    if (sec->type == CH_SEC_HEADER) return;
    float step = channel_card_step(sec);
    float x = channel_row_x[channel_focus_sec];
    while (channel_focus_col + 1 < sec->count &&
           CHANNEL_ROW_X + (float)channel_focus_col * step - x < -40.0f) ++channel_focus_col;
    while (channel_focus_col > 0 &&
           CHANNEL_ROW_X + (float)channel_focus_col * step + channel_card_width(sec) - x > 1000.0f) {
        --channel_focus_col;
    }
}

static float glide(float from, float to)
{
    return fabsf(to - from) < 1.5f ? to : from + (to - from) * 0.3f;
}

static float clamp_scroll(float value, float limit, float *velocity)
{
    if (value > 0.0f && value < limit) return value;
    *velocity = 0.0f;
    return value <= 0.0f ? 0.0f : limit;
}

/* Runs once per frame on the channel page, after gesture_update(). */
static void update_channel_scroll(unsigned int pressed, const SceTouchData *touch_back)
{
    static unsigned int last_frame;
    static int tracking, last_x, last_y, row;
    int manual = 0;

    if (last_frame + 1 != anim_tick || pressed) {
        scroll_vel = channel_row_vel = 0.0f;
        tracking = 0;
        previous_back_touch_y = -1;
    }
    last_frame = anim_tick;
    if (channel_section_count == 0) return;
    if (row >= (int)channel_section_count) row = 0;

    if (s_gesture.down && s_gesture.frame == anim_tick) {
        if (!tracking) {
            /* the finger stops a page that is still moving */
            scroll_vel = channel_row_vel = 0.0f;
        }
        if (s_gesture.axis) {
            if (tracking != s_gesture.axis) {
                tracking = s_gesture.axis;
                last_x = s_gesture.x;
                last_y = s_gesture.y;
                int touched = channel_section_at((float)s_gesture.y0 + channel_scroll);
                row = touched > 0 ? touched : 0;
            }
            float dx = (float)(last_x - s_gesture.x);
            float dy = (float)(last_y - s_gesture.y);
            last_x = s_gesture.x;
            last_y = s_gesture.y;
            if (tracking == 1) {
                channel_scroll += dy;
                scroll_vel = scroll_vel * 0.4f + dy * 0.6f;
            } else {
                channel_row_x[row] += dx;
                channel_row_vel = channel_row_vel * 0.4f + dx * 0.6f;
            }
            manual = 1;
        }
    } else {
        tracking = 0;
        if (fabsf(scroll_vel) > 0.5f) {
            channel_scroll += scroll_vel;
            scroll_vel *= 0.95f;
            manual = 1;
        } else {
            scroll_vel = 0.0f;
        }
        if (fabsf(channel_row_vel) > 0.5f) {
            channel_row_x[row] += channel_row_vel;
            channel_row_vel *= 0.95f;
            manual = 1;
        } else {
            channel_row_vel = 0.0f;
        }
    }

    if (touch_back && touch_back->reportNum > 0) {
        int back_y = touch_back->report[0].y;
        if (previous_back_touch_y >= 0 && back_y != previous_back_touch_y) {
            channel_scroll += (float)(back_y - previous_back_touch_y);
            scroll_vel = 0.0f;
            manual = 1;
        }
        previous_back_touch_y = back_y;
    } else {
        previous_back_touch_y = -1;
    }

    channel_scroll = clamp_scroll(channel_scroll, channel_scroll_limit(), &scroll_vel);
    channel_row_x[row] = clamp_scroll(channel_row_x[row], channel_row_limit(&channel_sections[row]),
                                      &channel_row_vel);

    if (manual) {
        channel_follow = 0;
        channel_keep_focus_visible();
        if (fabsf(scroll_vel) > 3.0f || fabsf(channel_row_vel) > 3.0f) {
            thumb_nav_cooldown = THUMB_PAUSE_FRAMES;
        }
    } else if (channel_follow) {
        const ChannelSection *sec = &channel_sections[channel_focus_sec];
        float limit = channel_scroll_limit();
        float to_y = channel_focus_sec == 0 ? 0.0f : channel_section_top(channel_focus_sec) - 78.0f;
        if (to_y > limit) to_y = limit;
        float to_x = channel_row_x[channel_focus_sec];
        if (sec->type != CH_SEC_HEADER) {
            float left = (float)channel_focus_col * channel_card_step(sec);
            float right = left + channel_card_width(sec) + 2.0f * CHANNEL_ROW_X - 960.0f;
            if (to_x < right) to_x = right;
            if (to_x > left) to_x = left;
        }
        channel_scroll = glide(channel_scroll, to_y);
        channel_row_x[channel_focus_sec] = glide(channel_row_x[channel_focus_sec], to_x);
        if (channel_scroll == to_y && channel_row_x[channel_focus_sec] == to_x) channel_follow = 0;
    }
}

static void update_list_popup(unsigned int pressed, const SceTouchData *touch)
{
    static int last_y, tracking;
    unsigned int count = list_count();
    int x = 0, y = 0;
    Gesture gesture = gesture_update(touch, &x, &y);

    if (pressed & SCE_CTRL_CIRCLE) {
        list_popup = LIST_NONE;
        audio_play_cancel();
        return;
    }
    if (pressed & SCE_CTRL_CROSS) {
        choose_list_option(list_focus);
        return;
    }
    if (pressed & (SCE_CTRL_UP | SCE_CTRL_DOWN)) {
        list_focus = (list_focus + ((pressed & SCE_CTRL_UP) ? count - 1 : 1)) % count;
        list_scroll_to_focus();
        audio_play_nav();
    }

    if (s_gesture.down && s_gesture.axis == 1) {
        if (tracking) {
            list_scroll += (float)(last_y - s_gesture.y);
            if (list_scroll > list_scroll_limit()) list_scroll = list_scroll_limit();
            if (list_scroll < 0.0f) list_scroll = 0.0f;
        }
        tracking = 1;
        last_y = s_gesture.y;
    } else {
        tracking = 0;
    }

    if (gesture == GESTURE_TAP) {
        if (x < LIST_POPUP_X || x > LIST_POPUP_X + LIST_POPUP_W ||
            y < LIST_POPUP_Y || y > LIST_POPUP_Y + LIST_POPUP_H) {
            list_popup = LIST_NONE;
            audio_play_cancel();
        } else if (y >= LIST_Y && y < LIST_Y + LIST_ROWS_SHOWN * LIST_ROW_H) {
            unsigned int option = (unsigned int)((y - LIST_Y + list_scroll) / LIST_ROW_H);
            if (option < count) choose_list_option(option);
        }
    }
}

static void open_account_from_settings(void)
{
    account_view = 1;
    touch_wait_release = 1;
    status_message = i18n_str(STR_SET_CAT_ACCOUNT);
}

static void change_setting(Setting setting)
{
    switch (setting) {
    case SETTING_LANGUAGE:
        open_list_popup(LIST_LANGUAGE);
        return;
    case SETTING_REGION:
        open_list_popup(LIST_REGION);
        return;
    case SETTING_QUALITY:
        youtube_cycle_quality();
        status_message = i18n_str(STR_STATUS_QUALITY_UPD);
        break;
    case SETTING_AUTOPLAY:
        youtube_toggle_autoplay();
        status_message = i18n_str(youtube_autoplay() ? STR_STATUS_AUTOPLAY_ON : STR_STATUS_AUTOPLAY_OFF);
        break;
    case SETTING_CLOCK:
        youtube_toggle_clock();
        break;
    case SETTING_LEFT_HANDED:
        youtube_toggle_left_handed();
        break;
    case SETTING_LEFT_KEYBOARD:
        youtube_toggle_left_keyboard();
        break;
    case SETTING_REAR_TOUCH:
        youtube_toggle_rear_touch();
        break;
    }
    youtube_save_config();
    audio_play_select();
}

static void settings_confirm(void)
{
    if (settings_group == SETTINGS_ACCOUNT) {
        audio_play_select();
        open_account_from_settings();
    } else if (!settings_in_group) {
        settings_in_group = 1;
        selected_setting = 0;
        audio_play_select();
    } else {
        change_setting(settings_groups[settings_group].settings[selected_setting]);
    }
}

/* Returns the buttons that are still to be handled. */
static unsigned int settings_buttons(unsigned int pressed)
{
    unsigned int count = settings_in_group ? settings_groups[settings_group].count : SETTINGS_GROUPS;
    unsigned int *selected = settings_in_group ? &selected_setting : &settings_group;
    if (pressed & SCE_CTRL_UP) {
        *selected = (*selected + count - 1) % count;
    } else if (pressed & SCE_CTRL_DOWN) {
        *selected = (*selected + 1) % count;
    } else if (pressed & SCE_CTRL_LEFT) {
        if (settings_in_group) settings_in_group = 0;
        else enter_sidebar();
    } else if ((pressed & SCE_CTRL_RIGHT) && !settings_in_group &&
               settings_groups[settings_group].count) {
        settings_in_group = 1;
        selected_setting = 0;
    } else {
        return pressed;
    }
    audio_play_nav();
    return pressed;
}

static void settings_tap(int x, int y)
{
    int row = y >= (int)SETTINGS_TOP ? (y - (int)SETTINGS_TOP) / (int)SETTINGS_PITCH : -1;
    if (row < 0) return;
    if (x < (int)((SETTINGS_LEFT_X + SETTINGS_LEFT_W + SETTINGS_RIGHT_X) * 0.5f)) {
        if (row >= SETTINGS_GROUPS) return;
        settings_group = (unsigned int)row;
        settings_in_group = 0;
        selected_setting = 0;
        if (settings_group == SETTINGS_ACCOUNT) settings_confirm();
        else audio_play_nav();
    } else if ((unsigned int)row < settings_groups[settings_group].count) {
        settings_in_group = 1;
        selected_setting = (unsigned int)row;
        change_setting(settings_groups[settings_group].settings[row]);
    }
}

static int in_rect(const PlayerRect *r, float x, float y)
{
    return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

static void search_press_key(unsigned int row, unsigned int column)
{
    const SearchKey key = search_key(row, column);
    search_section = SEARCH_SECTION_KEYBOARD;
    keyboard_row = row;
    keyboard_column = column;
    switch (key.kind) {
    case SEARCH_KEY_TEXT:
    case SEARCH_KEY_SPACE:
        keyboard_append(key.text);
        search_shift = 0;
        break;
    case SEARCH_KEY_SHIFT:
        search_shift = !search_shift;
        break;
    case SEARCH_KEY_BACKSPACE:
        keyboard_backspace();
        break;
    case SEARCH_KEY_PAGE:
        search_symbols_mode = !search_symbols_mode;
        search_shift = 0;
        break;
    case SEARCH_KEY_ALPHABET:
        search_latin_keys = !search_latin_keys;
        search_symbols_mode = 0;
        break;
    case SEARCH_KEY_GO:
        if (keyboard_text[0] != 0) keyboard_confirm();
        break;
    }
}

static void search_choose_item(unsigned int i)
{
    if (i >= search_list_count()) return;
    audio_play_select();
    snprintf(keyboard_text, sizeof(keyboard_text), "%s", search_list_item(i));
    keyboard_confirm();
}

static void search_open_card(int row, unsigned int i)
{
    const YoutubeVideo *video = search_row_video(row, i, NULL);
    if (!video) return;
    audio_play_select();
    keyboard_active = 0;
    open_player_for_video(video);
    status_message = i18n_str(STR_CONSULTING_STREAMS);
}

static int search_focus_row(void)
{
    return search_section == SEARCH_SECTION_CAROUSEL ? SEARCH_ROW_RECOMMENDED
         : search_section == SEARCH_SECTION_WATCH_AGAIN ? SEARCH_ROW_WATCH_AGAIN : -1;
}

/* Selects a card and scrolls it into view, with a bit of its neighbour. */
static void search_select_card(int row, unsigned int i)
{
    SearchScroll *s = &search_rows[row];
    float left = (float)i * SEARCH_CARD_PITCH;
    float right = left + SEARCH_CARD_W + 2.0f * SEARCH_MARGIN + 36.0f - 960.0f;
    if (row == SEARCH_ROW_WATCH_AGAIN) search_watch_selected = i;
    else search_carousel_selected = i;
    search_section = row == SEARCH_ROW_WATCH_AGAIN ? SEARCH_SECTION_WATCH_AGAIN : SEARCH_SECTION_CAROUSEL;
    s->velocity = 0.0f;
    s->target = s->pos;
    if (s->target > left - 36.0f) s->target = left - 36.0f;
    if (s->target < right) s->target = right;
    s->target = clamp_scroll(s->target, search_row_limit(row), &s->velocity);
    search_page.velocity = 0.0f;
    search_page.target = row == SEARCH_ROW_WATCH_AGAIN ? search_page_limit() : 0.0f;
}

/* The card of a row that is on screen closest to `x`. */
static void search_enter_row(int row, float x)
{
    unsigned int count = search_row_count(row);
    float at = (x - SEARCH_MARGIN - SEARCH_CARD_W * 0.5f + search_rows[row].pos) / SEARCH_CARD_PITCH + 0.5f;
    unsigned int i = at > 0.0f ? (unsigned int)at : 0;
    search_select_card(row, i < count ? i : count - 1);
}

/* The first row below `row` that has videos in it. */
static void search_enter_row_below(int row, float x)
{
    while (++row < SEARCH_ROWS) {
        if (search_row_count(row) > 0) {
            search_enter_row(row, x);
            return;
        }
    }
}

static void search_enter_keys(unsigned int row, float x)
{
    float best = 1.0e9f;
    search_section = SEARCH_SECTION_KEYBOARD;
    keyboard_row = row;
    for (unsigned int column = 0; column < search_key_columns(row); ++column) {
        const PlayerRect r = search_key(row, column).rect;
        float distance = fabsf(r.x + r.w * 0.5f - x);
        if (distance < best) {
            best = distance;
            keyboard_column = column;
        }
    }
    search_page.velocity = search_page.target = 0.0f;
}

static void search_enter_list(unsigned int i)
{
    unsigned int count = search_list_count();
    if (count == 0) return;
    search_section = SEARCH_SECTION_HISTORY;
    search_history_selected = i < count ? i : count - 1;
    search_page.velocity = search_page.target = 0.0f;
}

static void search_move(int dx, int dy)
{
    /* on which side of the keyboard the searches are */
    const int to_list = youtube_left_keyboard() ? 1 : -1;
    const int row = search_focus_row();

    if (row >= 0) {
        unsigned int selected = row == SEARCH_ROW_WATCH_AGAIN ? search_watch_selected : search_carousel_selected;
        unsigned int count = search_row_count(row);
        const PlayerRect r = search_card_rect(row, selected);
        float x = r.x + r.w * 0.5f;
        if (dx < 0 && selected > 0) search_select_card(row, selected - 1);
        else if (dx > 0 && selected + 1 < count) search_select_card(row, selected + 1);
        else if (dy > 0) search_enter_row_below(row, x);
        else if (dy < 0 && row > 0 && search_row_count(row - 1) > 0) search_enter_row(row - 1, x);
        else if (dy < 0) {
            int above_list = x >= search_list_x() && x < search_list_x() + SEARCH_LIST_W;
            if (above_list && search_list_count() > 0) search_enter_list(SEARCH_LIST_MAX);
            else search_enter_keys(SEARCH_BUTTON_ROW, x);
        }
    } else if (search_section == SEARCH_SECTION_HISTORY) {
        const float x = search_list_x() + SEARCH_LIST_W * 0.5f;
        if (dx == -to_list) search_enter_keys(search_history_selected, x);
        else if (dy < 0 && search_history_selected > 0) search_enter_list(search_history_selected - 1);
        else if (dy > 0 && search_history_selected + 1 < search_list_count()) {
            search_enter_list(search_history_selected + 1);
        } else if (dy > 0) {
            search_enter_row_below(-1, x);
        }
    } else {
        const PlayerRect r = search_key(keyboard_row, keyboard_column).rect;
        const float x = r.x + r.w * 0.5f;
        int column = (int)keyboard_column + dx;
        search_page.velocity = search_page.target = 0.0f;
        if (dx && column >= 0 && column < (int)search_key_columns(keyboard_row)) keyboard_column = (unsigned int)column;
        else if (dx == to_list) search_enter_list(keyboard_row);
        else if (dy < 0 && keyboard_row > 0) search_enter_keys(keyboard_row - 1, x);
        else if (dy > 0 && keyboard_row < SEARCH_BUTTON_ROW) search_enter_keys(keyboard_row + 1, x);
        else if (dy > 0) search_enter_row_below(-1, x);
    }
}

static void search_scroll_step(SearchScroll *s, float limit, int held)
{
    if (held) return;
    if (fabsf(s->velocity) > 0.5f) {
        s->pos = s->target = clamp_scroll(s->pos + s->velocity, limit, &s->velocity);
        s->velocity *= 0.94f;
    } else {
        s->velocity = 0.0f;
        if (s->target > limit) s->target = limit;
        s->pos = glide(s->pos, s->target);
    }
    if (s->pos != s->target || s->velocity != 0.0f) thumb_nav_cooldown = THUMB_PAUSE_FRAMES;
}

/* After scrolling by touch: the selected card has to be on screen, or else the
 * next press of a button would jump back to it. */
static void search_keep_card_visible(int row)
{
    unsigned int *selected = row == SEARCH_ROW_WATCH_AGAIN ? &search_watch_selected : &search_carousel_selected;
    float first = search_rows[row].pos / SEARCH_CARD_PITCH;
    unsigned int low = (unsigned int)(first + 0.9f), high = low + 3;
    unsigned int count = search_row_count(row);
    if (*selected < low) *selected = low;
    if (*selected > high) *selected = high;
    if (count > 0 && *selected >= count) *selected = count - 1;
}

/* Keys react to the finger going down, for quick typing. Everything else waits
 * until it lifts, because it may start to drag a row or the page. */
static SearchScroll *search_touch(const SceTouchData *touch)
{
    static struct {
        int down, x0, y0, x, y, row;
        int erasing;    /* frames for which backspace has been held */
        SearchScroll *drag;
        unsigned int frame;
    } t;
    const int lost = t.frame + 1 != anim_tick;
    t.frame = anim_tick;
    if (lost) t.down = 0;

    if (touch && touch->reportNum > 0) {
        int x = touch->report[0].x / 2, y = touch->report[0].y / 2;
        if (keyboard_touch_latched) {
            if (t.erasing && ++t.erasing > 30 && t.erasing % 5 == 0) keyboard_backspace();
            return NULL;
        }
        if (!t.down) {
            t.down = 1;
            t.x0 = t.x = x;
            t.y0 = t.y = y;
            t.drag = NULL;
            t.row = -1;
            for (int row = 0; row < SEARCH_ROWS; ++row) {
                float top = search_card_rect(row, 0).y;
                if ((float)y >= top - 30.0f && (float)y < top + SEARCH_CARD_H + SEARCH_CARD_TEXT_H &&
                    (float)y < SEARCH_BOTTOM) t.row = row;
            }
            /* touching something that still moves only stops it */
            if (search_page.velocity != 0.0f) t.drag = &search_page;
            else if (t.row >= 0 && search_rows[t.row].velocity != 0.0f) t.drag = &search_rows[t.row];
            if (t.drag) t.drag->velocity = 0.0f;
            else {
                for (unsigned int row = 0; row < SEARCH_KEY_ROWS; ++row) {
                    for (unsigned int column = 0; column < search_key_columns(row); ++column) {
                        const SearchKey key = search_key(row, column);
                        PlayerRect r = key.rect;
                        r.w += SEARCH_KEY_GAP;      /* none between keys for the finger */
                        r.h += SEARCH_KEY_PITCH_Y - SEARCH_KEY_H;
                        if (!in_rect(&r, (float)x, (float)y)) continue;
                        keyboard_touch_latched = 1;
                        t.down = 0;
                        t.erasing = key.kind == SEARCH_KEY_BACKSPACE;
                        audio_play_nav();
                        search_press_key(row, column);
                        return NULL;
                    }
                }
            }
        }
        int dx = x - t.x0, dy = y - t.y0;
        if (!t.drag && (abs(dx) > TOUCH_SLOP || abs(dy) > TOUCH_SLOP)) {
            if (abs(dy) >= abs(dx)) t.drag = &search_page;
            else if (t.row >= 0) t.drag = &search_rows[t.row];
        }
        if (t.drag) {
            float step = (float)(t.drag == &search_page ? t.y - y : t.x - x);
            float limit = t.drag == &search_page ? search_page_limit() : search_row_limit(t.row);
            t.drag->velocity = t.drag->velocity * 0.4f + step * 0.6f;
            t.drag->pos = t.drag->target = clamp_scroll(t.drag->pos + step, limit, &t.drag->velocity);
            thumb_nav_cooldown = THUMB_PAUSE_FRAMES;
        }
        t.x = x;
        t.y = y;
        return t.drag;
    }

    keyboard_touch_latched = 0;
    if (!t.down) return NULL;
    t.down = 0;
    if (t.drag) return NULL;
    if (abs(t.x - t.x0) > TOUCH_SLOP || abs(t.y - t.y0) > TOUCH_SLOP) return NULL;
    for (unsigned int i = 0; i < search_list_count(); ++i) {
        const PlayerRect r = search_list_rect(i);
        if (!in_rect(&r, (float)t.x0, (float)t.y0)) continue;
        search_choose_item(i);
        return NULL;
    }
    if (t.row < 0) return NULL;
    for (unsigned int i = 0; i < search_row_count(t.row); ++i) {
        PlayerRect r = search_card_rect(t.row, i);
        r.h += SEARCH_CARD_TEXT_H;
        if (!in_rect(&r, (float)t.x0, (float)t.y0)) continue;
        search_select_card(t.row, i);
        search_open_card(t.row, i);
        return NULL;
    }
    return NULL;
}

static void update_search_view(unsigned int pressed, const SceTouchData *touch)
{
    /* Actualizar sugerencias automaticas de Piped */
    if (keyboard_text[0] == 0) {
        live_suggestions_count = 0;
        suggestions_last_fetched[0] = 0;
        suggestions_query[0] = 0;
    } else if (strcmp(keyboard_text, suggestions_last_fetched) != 0 && suggestions_worker_state == 0) {
        strncpy(suggestions_query, keyboard_text, sizeof(suggestions_query) - 1);
        suggestions_query[sizeof(suggestions_query) - 1] = 0;
        suggestions_worker_state = 1;
    }
    /* the list can have become shorter */
    if (search_section == SEARCH_SECTION_HISTORY) {
        if (search_list_count() == 0) search_section = SEARCH_SECTION_KEYBOARD;
        else if (search_history_selected >= search_list_count()) search_history_selected = search_list_count() - 1;
    }

    if (pressed & SCE_CTRL_CIRCLE) {
        audio_play_cancel();
        keyboard_active = 0;
        status_message = i18n_str(STR_SEARCH_CANCELLED);
        return;
    }
    if (pressed & SCE_CTRL_START) {
        if (keyboard_text[0] != 0) {
            audio_play_select();
            keyboard_confirm();
        }
        return;
    }
    if (pressed & SCE_CTRL_SQUARE) {
        keyboard_backspace();
        audio_play_nav();
    } else if (pressed & (SCE_CTRL_LEFT | SCE_CTRL_RIGHT | SCE_CTRL_UP | SCE_CTRL_DOWN)) {
        audio_play_nav();
        if (pressed & SCE_CTRL_LEFT) search_move(-1, 0);
        else if (pressed & SCE_CTRL_RIGHT) search_move(1, 0);
        else search_move(0, pressed & SCE_CTRL_UP ? -1 : 1);
    } else if (pressed & SCE_CTRL_CROSS) {
        if (search_section == SEARCH_SECTION_KEYBOARD) {
            audio_play_select();
            search_press_key(keyboard_row, keyboard_column);
        } else if (search_section == SEARCH_SECTION_HISTORY) {
            search_choose_item(search_history_selected);
        } else {
            search_open_card(search_focus_row(), search_section == SEARCH_SECTION_WATCH_AGAIN
                                                     ? search_watch_selected : search_carousel_selected);
        }
        if (!keyboard_active) return;
    }

    const SearchScroll *held = search_touch(touch);
    if (!keyboard_active) {
        /* lifting the finger from the search key is not a tap on the results */
        if (touch && touch->reportNum > 0) touch_wait_release = 1;
        return;
    }
    search_scroll_step(&search_page, search_page_limit(), held == &search_page);
    for (int row = 0; row < SEARCH_ROWS; ++row) {
        SearchScroll *s = &search_rows[row];
        search_scroll_step(s, search_row_limit(row), held == s);
        if (held == s || s->velocity != 0.0f) search_keep_card_visible(row);
    }
}

void home_update(unsigned int pressed, const SceTouchData *touch, const SceTouchData *touch_back)
{
    text_update();
    ++anim_tick;
    thumb_decoded_this_frame = 0;
    if (!youtube_rear_touch()) touch_back = NULL;
    if (touch_wait_release) {
        if (!touch || touch->reportNum == 0) {
            touch_wait_release = 0;
            previous_touch_x = -1;
            previous_touch_y = -1;
            shorts_touch_start_x = -1;
            shorts_touch_start_y = -1;
            shorts_swipe_handled = 0;
            keyboard_touch_latched = 0;
        } else {
            touch = NULL;
        }
    }
    int back_touch_enabled = !((channel_shorts_active || (active_view == 1 && !search_results_active)) && shorts_phone_mode);
    if (pressed != 0) {
        thumb_nav_cooldown = THUMB_PAUSE_FRAMES;
    } else if (thumb_nav_cooldown > 0) {
        thumb_nav_cooldown--;
    }
    update_startup_loading();
    update_search_loading();
    update_subs_loading();
    update_account_states();
    update_history_loading();
    update_channel_loading();
    update_player();
    track_resume_position();
    update_autoplay();
    update_related_thumbnails();
    video_player_update();
    if (list_popup) {
        update_list_popup(pressed, touch);
        return;
    }
    if (player_active || channel_shorts_active || (active_view == 1 && !search_results_active)) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_OLED_OFF);
    }
    if (player_overlay_timer > 0) player_overlay_timer--;

    if (keyboard_active) {
        if (keyboard_target == 0) {
            update_search_view(pressed, touch);
            return;
        }

        if (pressed & SCE_CTRL_LEFT) {
            keyboard_column = keyboard_column == 0 ? 9 : keyboard_column - 1;
        } else if (pressed & SCE_CTRL_RIGHT) {
            keyboard_column = (keyboard_column + 1) % 10;
        } else if (pressed & SCE_CTRL_UP) {
            keyboard_row = keyboard_row == 0 ? 4 : keyboard_row - 1;
        } else if (pressed & SCE_CTRL_DOWN) {
            keyboard_row = (keyboard_row + 1) % 5;
        } else if (pressed & SCE_CTRL_CROSS) {
            keyboard_press();
        } else if (pressed & SCE_CTRL_CIRCLE) {
            audio_play_cancel();
            keyboard_active = 0;
            status_message = i18n_str(STR_SEARCH_CANCELLED);
        }

        if (touch && touch->reportNum == 0) {
            keyboard_touch_latched = 0;
        } else if (touch && touch->reportNum > 0 &&
                   !keyboard_touch_latched) {
            int x = touch->report[0].x / 2;
            int y = touch->report[0].y / 2;
            int start;
            keyboard_touch_latched = 1;
            if (y >= 325 && y < 464) {
                keyboard_row = (unsigned int)((y - 325) / 36);
                start = keyboard_row == 0 ? 105 : 70;
                if (x < start) {
                    return;
                }

                keyboard_column = (unsigned int)((x - start) /
                    (keyboard_row == 0 ? 75 : 82));
                if (keyboard_row < 4) {
                    unsigned int row_length =
                        (unsigned int)strlen(keyboard_rows[keyboard_row]);
                    if (keyboard_column < row_length) {
                        keyboard_press();
                    }
                }
            } else if (y >= 470 && y < 530) {
                if (x < 220) {
                    keyboard_row = 4; keyboard_column = 0; keyboard_press();
                } else if (x < 410) {
                    keyboard_row = 4; keyboard_column = 1; keyboard_press();
                } else if (x < 600) {
                    keyboard_row = 4; keyboard_column = 2; keyboard_press();
                } else if (x < 790) {
                    keyboard_row = 4; keyboard_column = 3; keyboard_press();
                } else {
                    keyboard_active = 0;
                }
            }
        }
        return;
    }

    if (account_view) {
        if (oauth_worker_state == 3) {
            oauth_worker_state = 0;
            account_view = 0;
            status_message = i18n_str(STR_LINKED_OK);
            clear_thumbnails(online_thumbnails);
            online_video_count = 0;
            drop_subs_feed();
            start_startup_request();
            if (active_view == 3) {
                start_subs_request();
            }
            return;
        }

        if (pressed & SCE_CTRL_CIRCLE) {
            stop_oauth_worker();
            oauth_worker_state = 0;
            account_view = 0;
            audio_play_cancel();
            return;
        }

        if (pressed & SCE_CTRL_CROSS) {
            audio_play_select();
            if (youtube_is_logged_in()) {
                youtube_logout();
                drop_subs_feed();
                status_message = i18n_str(STR_SIGNED_OUT);
            } else if (oauth_worker_state != 1 && oauth_worker_state != 2) {
                start_oauth_flow();
            }
            return;
        }

        if (touch && touch->reportNum > 0 && previous_touch_x < 0) {
            int tx = touch->report[0].x / 2;
            int ty = touch->report[0].y / 2;
            if (youtube_is_logged_in()) {
                if (in_account_button(&account_sign_out_button, tx, ty)) {
                    audio_play_select();
                    youtube_logout();
                    drop_subs_feed();
                    status_message = i18n_str(STR_SIGNED_OUT);
                    touch_wait_release = 1;
                } else if (in_account_button(&account_back_button, tx, ty)) {
                    stop_oauth_worker();
                    oauth_worker_state = 0;
                    account_view = 0;
                    audio_play_cancel();
                    touch_wait_release = 1;
                }
            } else if (oauth_worker_state != 1 && oauth_worker_state != 2 &&
                       in_account_button(&account_sign_in_button, tx, ty)) {
                audio_play_select();
                start_oauth_flow();
                touch_wait_release = 1;
            }
            previous_touch_x = tx;
            previous_touch_y = ty;
        } else if (!touch || touch->reportNum == 0) {
            previous_touch_x = -1;
            previous_touch_y = -1;
        }
        return;
    }

    if (pressed & SCE_CTRL_SELECT) {
        if ((channel_shorts_active || (active_view == 1 && !search_results_active && !sidebar_active)) && shorts_phone_mode) {
            shorts_phone_clockwise = !shorts_phone_clockwise;
            s_phone_ui_dirty = 1;
            audio_play_nav();
            status_message = i18n_str(STR_ROTATED);
            return;
        }
        log_event("search_open_source=select");
        open_search_dialog();
        return;
    }

    if (player_active) {
        /* Si ocurrio un error al cargar el video/directo, permitir Reintentar o Volver */
        if (player_error_msg[0] != '\0' || video_player_get_status() == VPLAYER_ERROR) {
            player_show_settings = 0;
            player_show_desc = 0;
            if (pressed & SCE_CTRL_CIRCLE) {
                video_player_close();
                player_active = 0;
                player_error_msg[0] = '\0';
                status_message = i18n_str(STR_PLAYER_STOPPED);
                audio_play_cancel();
                return;
            }
            if (pressed & SCE_CTRL_CROSS) {
                audio_play_select();
                player_switch_quality(player_quality);
                return;
            }
            if (touch && touch->reportNum > 0 && previous_touch_x < 0) {
                int tx = touch->report[0].x / 2;
                int ty = touch->report[0].y / 2;
                if (ty >= 235 && ty <= 280) {
                    if (tx >= 222 && tx <= 472) {
                        audio_play_select();
                        player_switch_quality(player_quality);
                    } else if (tx >= 488 && tx <= 738) {
                        video_player_close();
                        player_active = 0;
                        player_error_msg[0] = '\0';
                        status_message = i18n_str(STR_PLAYER_STOPPED);
                        audio_play_cancel();
                    }
                }
            }
            return;
        }

        int tap_x = 0, tap_y = 0;
        Gesture gesture = GESTURE_NONE;
        if (!player_show_channel_card) {
            gesture = gesture_update(touch, &tap_x, &tap_y);
        }
        if (autoplay_left > 0 && !player_panel_open()) {
            int on_card = gesture == GESTURE_TAP && tap_x >= AUTOPLAY_X && tap_x < AUTOPLAY_X + AUTOPLAY_W &&
                          tap_y >= AUTOPLAY_Y && tap_y < AUTOPLAY_Y + AUTOPLAY_H;
            if ((pressed & SCE_CTRL_CROSS) || on_card) {
                audio_play_select();
                autoplay_start_now();
                return;
            }
            if (pressed || gesture != GESTURE_NONE) autoplay_left = 0;
            if ((pressed & SCE_CTRL_CIRCLE) || gesture == GESTURE_TAP) {
                audio_play_cancel();
                return;
            }
        }
        if (player_show_settings && gesture == GESTURE_TAP) {
            pressed |= player_panel_tap(tap_x, tap_y);
        } else if (player_show_desc && gesture == GESTURE_TAP) {
            pressed |= SCE_CTRL_CIRCLE;
        } else if (player_show_comments) {
            if (gesture == GESTURE_TAP &&
                (tap_x < 140 || tap_x > 820 || tap_y < 46 || tap_y > 356)) {
                pressed |= SCE_CTRL_CIRCLE;
            } else if (gesture == GESTURE_DRAG_UP) {
                pressed |= SCE_CTRL_DOWN;
            } else if (gesture == GESTURE_DRAG_DOWN) {
                pressed |= SCE_CTRL_UP;
            }
        }

        /* Descartar overlay de configuracion si esta abierto */
        if (player_show_settings) {
            if (player_show_quality_list) {
                if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_LEFT)) {
                    player_show_quality_list = 0;
                    player_overlay_timer = 240;
                    audio_play_cancel();
                    return;
                }
                if (pressed & SCE_CTRL_UP) {
                    if (player_quality_opt_count > 0) {
                        player_quality_cursor = (player_quality_cursor - 1 + player_quality_opt_count) % player_quality_opt_count;
                        audio_play_nav();
                    }
                    player_overlay_timer = 240;
                    return;
                }
                if (pressed & SCE_CTRL_DOWN) {
                    if (player_quality_opt_count > 0) {
                        player_quality_cursor = (player_quality_cursor + 1) % player_quality_opt_count;
                        audio_play_nav();
                    }
                    player_overlay_timer = 240;
                    return;
                }
                if (pressed & SCE_CTRL_CROSS) {
                    if (player_quality_opt_count > 0 &&
                        player_quality_cursor >= 0 &&
                        player_quality_cursor < player_quality_opt_count) {
                        HttpQualityOption sel = player_quality_opts[player_quality_cursor];
                        player_show_quality_list = 0;
                        player_show_settings = 0;
                        player_switch_quality_ex(sel.height, sel.fps);
                        audio_play_select();
                    }
                    player_overlay_timer = 240;
                    return;
                }
                return;
            }

            if (player_show_audio_list) {
                if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_LEFT)) {
                    player_show_audio_list = 0;
                    player_overlay_timer = 240;
                    audio_play_cancel();
                    return;
                }
                if (pressed & SCE_CTRL_UP) {
                    if (player_audio_opt_count > 0) {
                        player_audio_cursor = (player_audio_cursor - 1 + player_audio_opt_count) % player_audio_opt_count;
                        if (player_audio_cursor < player_audio_scroll) {
                            player_audio_scroll = player_audio_cursor;
                        } else if (player_audio_cursor >= player_audio_scroll + 7) {
                            player_audio_scroll = player_audio_cursor - 6;
                        }
                        audio_play_nav();
                    }
                    player_overlay_timer = 240;
                    return;
                }
                if (pressed & SCE_CTRL_DOWN) {
                    if (player_audio_opt_count > 0) {
                        player_audio_cursor = (player_audio_cursor + 1) % player_audio_opt_count;
                        if (player_audio_cursor < player_audio_scroll) {
                            player_audio_scroll = player_audio_cursor;
                        } else if (player_audio_cursor >= player_audio_scroll + 7) {
                            player_audio_scroll = player_audio_cursor - 6;
                        }
                        audio_play_nav();
                    }
                    player_overlay_timer = 240;
                    return;
                }
                if (pressed & SCE_CTRL_CROSS) {
                    if (player_audio_opt_count > 0 &&
                        player_audio_cursor >= 0 &&
                        player_audio_cursor < player_audio_opt_count) {
                        HttpAudioTrackOption sel = player_audio_opts[player_audio_cursor];
                        char act_id[64] = {0};
                        http_get_active_audio_track(act_id, sizeof(act_id), NULL, 0);
                        player_show_audio_list = 0;
                        player_show_settings = 0;
                        if (strcmp(act_id, sel.id) != 0) {
                            player_switch_audio_track(sel.id);
                        }
                        audio_play_select();
                    }
                    player_overlay_timer = 240;
                    return;
                }
                return;
            }

            if (player_show_sub_list) {
                int total_sub_items = player_sub_track_count + 1; /* 0 = Desactivados, 1..N = pistas */
                if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_LEFT)) {
                    player_show_sub_list = 0;
                    player_overlay_timer = 240;
                    audio_play_cancel();
                    return;
                }
                if (pressed & SCE_CTRL_UP) {
                    if (total_sub_items > 1) {
                        player_sub_cursor = (player_sub_cursor - 1 + total_sub_items) % total_sub_items;
                        if (player_sub_cursor < player_sub_scroll) {
                            player_sub_scroll = player_sub_cursor;
                        } else if (player_sub_cursor >= player_sub_scroll + 7) {
                            player_sub_scroll = player_sub_cursor - 6;
                        }
                        audio_play_nav();
                    }
                    player_overlay_timer = 240;
                    return;
                }
                if (pressed & SCE_CTRL_DOWN) {
                    if (total_sub_items > 1) {
                        player_sub_cursor = (player_sub_cursor + 1) % total_sub_items;
                        if (player_sub_cursor < player_sub_scroll) {
                            player_sub_scroll = player_sub_cursor;
                        } else if (player_sub_cursor >= player_sub_scroll + 7) {
                            player_sub_scroll = player_sub_cursor - 6;
                        }
                        audio_play_nav();
                    }
                    player_overlay_timer = 240;
                    return;
                }
                if (pressed & SCE_CTRL_CROSS) {
                    int chosen = player_sub_cursor - 1; /* -1 = Desactivados */
                    player_show_sub_list = 0;
                    player_show_settings = 0;
                    start_subtitle_load(chosen);
                    audio_play_select();
                    player_overlay_timer = 240;
                    return;
                }
                return;
            }

            if (pressed & SCE_CTRL_CIRCLE) {
                player_show_settings = 0;
                player_show_quality_list = 0;
                player_show_audio_list = 0;
                player_show_sub_list = 0;
                player_overlay_timer = 240;
                audio_play_cancel();
                return;
            }
            if (pressed & SCE_CTRL_UP) {
                player_settings_selected = (player_settings_selected + 3) % 4;
                audio_play_nav();
                player_overlay_timer = 240;
                return;
            }
            if (pressed & SCE_CTRL_DOWN) {
                player_settings_selected = (player_settings_selected + 1) % 4;
                audio_play_nav();
                player_overlay_timer = 240;
                return;
            }
            if (player_settings_selected == 0) {
                /* Abrir lista real de calidades disponibles del video */
                if (pressed & (SCE_CTRL_CROSS | SCE_CTRL_RIGHT)) {
                    refresh_player_quality_list();
                    player_show_quality_list = 1;
                    audio_play_select();
                    player_overlay_timer = 240;
                    return;
                }
            } else if (player_settings_selected == 1) {
                /* Abrir lista de pistas de audio / idiomas disponibles */
                if (pressed & (SCE_CTRL_CROSS | SCE_CTRL_RIGHT)) {
                    refresh_player_audio_list();
                    player_show_audio_list = 1;
                    audio_play_select();
                    player_overlay_timer = 240;
                    return;
                }
            } else if (player_settings_selected == 2) {
                /* Abrir lista de subtitulos disponibles */
                if (pressed & (SCE_CTRL_CROSS | SCE_CTRL_RIGHT)) {
                    refresh_player_sub_list();
                    player_show_sub_list = 1;
                    audio_play_select();
                    player_overlay_timer = 240;
                    return;
                }
            } else if (player_settings_selected == 3) {
                /* Tiempo de reproduccion */
                if (pressed & SCE_CTRL_LEFT) {
                    video_player_seek(-30);
                    audio_play_nav();
                    player_overlay_timer = 240;
                    return;
                } else if (pressed & SCE_CTRL_RIGHT) {
                    video_player_seek(30);
                    audio_play_nav();
                    player_overlay_timer = 240;
                    return;
                } else if (pressed & SCE_CTRL_CROSS) {
                    video_player_seek_to(0);
                    audio_play_select();
                    player_overlay_timer = 240;
                    return;
                }
            }
            return;
        }

        /* Descartar overlay de descripcion con Circulo o Cruz si esta abierto */
        if (player_show_desc) {
            if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_CROSS)) {
                player_show_desc = 0;
                player_overlay_timer = 240;
                audio_play_cancel();
                return;
            }
            return;
        }

        /* Navegar y descartar overlay de comentarios en el reproductor de video */
        if (player_show_comments) {
            if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_CROSS | SCE_CTRL_SQUARE)) {
                player_show_comments = 0;
                player_overlay_timer = 240;
                audio_play_cancel();
                return;
            }
            if ((pressed & SCE_CTRL_DOWN) && shorts_comment_scroll + 1 < shorts_comment_count) {
                shorts_comment_scroll++;
                audio_play_nav();
            } else if ((pressed & SCE_CTRL_UP) && shorts_comment_scroll > 0) {
                shorts_comment_scroll--;
                audio_play_nav();
            }
            player_overlay_timer = 240;
            return;
        }

        /* Tarjeta emergente de canal sobre el video (estilo YouTube TV: Suscribirse / Ir al canal) */
        if (player_show_channel_card) {
            if (pressed & SCE_CTRL_CIRCLE) {
                player_show_channel_card = 0;
                player_overlay_timer = 240;
                audio_play_cancel();
                return;
            }
            if (pressed & (SCE_CTRL_UP | SCE_CTRL_DOWN)) {
                player_channel_card_btn = !player_channel_card_btn;
                audio_play_nav();
                return;
            }
            if (pressed & SCE_CTRL_CROSS) {
                audio_play_select();
                if (player_channel_card_btn == 0) {
                    toggle_player_subscription();
                } else {
                    YoutubeChannelBrief go_brief = player_channel_brief;
                    char go_name[96];
                    snprintf(go_name, sizeof(go_name), "%s",
                             go_brief.name[0] ? go_brief.name : player_video_author);
                    flush_watch_progress();
                    video_player_close();
                    player_active = 0;
                    player_show_channel_card = 0;
                    player_error_msg[0] = '\0';
                    open_channel_view(go_brief.channel_id, go_name,
                                      go_brief.handle, go_brief.subscribers);
                    touch_wait_release = 1;
                }
                return;
            }
            if (touch && touch->reportNum > 0 && previous_touch_x < 0) {
                int tx = touch->report[0].x / 2;
                int ty = touch->report[0].y / 2;
                if (tx < 600) {
                    player_show_channel_card = 0;
                    player_overlay_timer = 240;
                    audio_play_cancel();
                    touch_wait_release = 1;
                } else if (tx >= 624 && tx <= 920 && ty >= 262 && ty <= 314) {
                    player_channel_card_btn = 0;
                    audio_play_select();
                    toggle_player_subscription();
                    touch_wait_release = 1;
                } else if (tx >= 624 && tx <= 920 && ty >= 320 && ty <= 372) {
                    player_channel_card_btn = 1;
                    audio_play_select();
                    YoutubeChannelBrief go_brief = player_channel_brief;
                    char go_name[96];
                    snprintf(go_name, sizeof(go_name), "%s",
                             go_brief.name[0] ? go_brief.name : player_video_author);
                    flush_watch_progress();
                    video_player_close();
                    player_active = 0;
                    player_show_channel_card = 0;
                    player_error_msg[0] = '\0';
                    open_channel_view(go_brief.channel_id, go_name,
                                      go_brief.handle, go_brief.subscribers);
                    touch_wait_release = 1;
                }
                previous_touch_x = tx;
                previous_touch_y = ty;
            } else if (!touch || touch->reportNum == 0) {
                previous_touch_x = -1;
                previous_touch_y = -1;
            }
            return;
        }

        /* Salir del reproductor con Circulo */
        if (pressed & SCE_CTRL_CIRCLE) {
            flush_watch_progress();
            clear_player_subtitles();
            video_player_close();
            player_active = 0;
            player_error_msg[0] = '\0';
            status_message = i18n_str(STR_PLAYER_STOPPED);
            audio_play_cancel();
            return;
        }

        /* Toggle OSD manual con Cuadrado */
        if (pressed & SCE_CTRL_SQUARE) {
            if (player_overlay_timer > 0) player_overlay_timer = 0;
            else player_overlay_timer = 240;
            return;
        }

        /* Seek rapido con L / R Triggers */
        if (pressed & SCE_CTRL_LTRIGGER) {
            video_player_seek(-10);
            player_overlay_timer = 240;
        } else if (pressed & SCE_CTRL_RTRIGGER) {
            video_player_seek(10);
            player_overlay_timer = 240;
        }

        /* Si el overlay esta apagado, cualquier boton direccional o Cruz lo despierta primero */
        if (player_overlay_timer == 0 && (pressed & (SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT | SCE_CTRL_CROSS))) {
            player_overlay_timer = 240;
            return;
        }

        /* Navegacion por secciones */
        if (player_focus_section == PLAYER_FOCUS_SEEKBAR) {
            if (pressed & SCE_CTRL_LEFT) {
                video_player_seek(-10);
                audio_play_nav();
                player_overlay_timer = 240;
            } else if (pressed & SCE_CTRL_RIGHT) {
                video_player_seek(10);
                audio_play_nav();
                player_overlay_timer = 240;
            } else if (pressed & SCE_CTRL_DOWN) {
                player_focus_section = PLAYER_FOCUS_CONTROLS;
                audio_play_nav();
                player_overlay_timer = 240;
            } else if (pressed & SCE_CTRL_UP) {
                player_overlay_timer = 0;
            } else if (pressed & SCE_CTRL_CROSS) {
                video_player_toggle_pause();
                audio_play_select();
                player_overlay_timer = 240;
            }
        } else if (player_focus_section == PLAYER_FOCUS_CONTROLS) {
            PlayerRect r[PLAYER_BTN_COUNT];
            player_layout(r);
            if (pressed & (SCE_CTRL_LEFT | SCE_CTRL_RIGHT)) {
                int step = (pressed & SCE_CTRL_LEFT) ? -1 : 1;
                int next = player_focus_btn + step;
                int toward_list = youtube_left_handed() ? 1 : -1;
                if (next >= 0 && next < PLAYER_BTN_COUNT &&
                    (step != toward_list || r[next].y == r[player_focus_btn].y)) {
                    player_focus_btn = next;
                    audio_play_nav();
                } else if (step == toward_list && player_related_count > 0) {
                    player_focus_section = PLAYER_FOCUS_CAROUSEL;
                    player_list_show_focus();
                    audio_play_nav();
                }
                player_overlay_timer = 240;
            } else if (pressed & (SCE_CTRL_UP | SCE_CTRL_DOWN)) {
                int up = (pressed & SCE_CTRL_UP) != 0;
                int next = player_button_in_next_row(r, player_focus_btn, up ? -1 : 1);
                if (next >= 0) player_focus_btn = next;
                else if (up) player_focus_section = PLAYER_FOCUS_SEEKBAR;
                audio_play_nav();
                player_overlay_timer = 240;
            } else if (pressed & SCE_CTRL_CROSS) {
                audio_play_select();
                player_overlay_timer = 240;
                player_activate(player_focus_btn);
            }
        } else if (player_focus_section == PLAYER_FOCUS_CAROUSEL) {
            if (pressed & SCE_CTRL_UP) {
                if (player_carousel_idx > 0) {
                    player_carousel_idx--;
                    player_list_show_focus();
                    audio_play_nav();
                }
                player_overlay_timer = 240;
            } else if (pressed & SCE_CTRL_DOWN) {
                if (player_carousel_idx + 1 < player_related_count) {
                    player_carousel_idx++;
                    player_list_show_focus();
                    audio_play_nav();
                }
                player_overlay_timer = 240;
            } else if (pressed & (youtube_left_handed() ? SCE_CTRL_LEFT : SCE_CTRL_RIGHT)) {
                player_focus_section = PLAYER_FOCUS_CONTROLS;
                audio_play_nav();
                player_overlay_timer = 240;
            } else if (pressed & SCE_CTRL_CROSS) {
                if (player_carousel_idx < player_related_count) {
                    audio_play_select();
                    YoutubeVideo selected = player_related_videos[player_carousel_idx];
                    open_player_for_video(&selected);
                }
            }
        }

        /* Touch: a tap on hidden controls only shows them */
        if (!touch || touch->reportNum == 0) previous_touch_x = -1;
        {
            static int drag_y, dragging_list;
            if (s_gesture.down && player_overlay_visible()) {
                player_overlay_timer = 240;
                if (s_gesture.axis == 1 && s_gesture.x0 >= PLIST_LEFT && s_gesture.x0 < PLIST_LEFT + PLIST_W) {
                    if (dragging_list) {
                        player_list_target += (float)(drag_y - s_gesture.y);
                        if (player_list_target > player_list_limit()) player_list_target = player_list_limit();
                        if (player_list_target < 0.0f) player_list_target = 0.0f;
                        player_carousel_scroll = player_list_target;
                    }
                    dragging_list = 1;
                    drag_y = s_gesture.y;
                }
            } else {
                dragging_list = 0;
            }
        }
        if (player_scrub_update()) return;
        if (gesture == GESTURE_TAP) {
            if (!player_overlay_visible()) {
                player_overlay_timer = 240;
                return;
            }
            PlayerRect r[PLAYER_BTN_COUNT];
            float bar_y = player_layout(r);
            player_overlay_timer = 240;
            if (tap_x >= PLIST_LEFT && tap_x < PLIST_LEFT + PLIST_W) {
                int c = (int)((tap_y - 10 + player_carousel_scroll) / PLIST_PITCH);
                if (c >= 0 && c < (int)player_related_count) {
                    YoutubeVideo selected = player_related_videos[c];
                    audio_play_select();
                    open_player_for_video(&selected);
                }
                return;
            }
            for (int i = 0; i < PLAYER_BTN_COUNT; ++i) {
                if (tap_x >= r[i].x - PCTL_GAP / 2 && tap_x <= r[i].x + r[i].w + PCTL_GAP / 2 &&
                    tap_y >= r[i].y - 6 && tap_y <= r[i].y + r[i].h + 6) {
                    player_focus_section = PLAYER_FOCUS_CONTROLS;
                    player_focus_btn = i;
                    audio_play_select();
                    player_activate(i);
                    return;
                }
            }
            player_overlay_timer = 0; /* tap on the video hides the controls */
        }
        return;
    }

    /* =========================================================================
     * VISTA COMPLETA DE CANAL (Estilo YouTube TV: Banner, En vivo, Videos, Publicaciones, Shorts)
     * ========================================================================= */
    if (channel_view_active && !channel_shorts_active) {
        if (channel_post_modal_idx >= 0) {
            if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_CROSS)) {
                channel_post_modal_idx = -1;
                audio_play_cancel();
                return;
            }
            if (touch && touch->reportNum > 0 && previous_touch_x < 0) {
                channel_post_modal_idx = -1;
                audio_play_cancel();
                touch_wait_release = 1;
            } else if (!touch || touch->reportNum == 0) {
                previous_touch_x = -1;
                previous_touch_y = -1;
            }
            return;
        }

        if (channel_desc_modal) {
            if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_CROSS | SCE_CTRL_SQUARE)) {
                channel_desc_modal = 0;
                audio_play_cancel();
                return;
            }
            if (touch && touch->reportNum > 0 && previous_touch_x < 0) {
                channel_desc_modal = 0;
                audio_play_cancel();
                touch_wait_release = 1;
            } else if (!touch || touch->reportNum == 0) {
                previous_touch_x = -1;
                previous_touch_y = -1;
            }
            return;
        }

        if (pressed & SCE_CTRL_CIRCLE) {
            audio_play_cancel();
            close_channel_view();
            return;
        }

        if (channel_section_count > 0) {
            if (channel_focus_sec >= channel_section_count) {
                channel_focus_sec = channel_section_count - 1;
            }
            ChannelSection *cur = &channel_sections[channel_focus_sec];

            if (pressed & (SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT)) {
                channel_follow = 1;
            }
            if (pressed & SCE_CTRL_UP) {
                if (channel_focus_sec > 0) {
                    channel_focus_sec--;
                    ChannelSection *ns = &channel_sections[channel_focus_sec];
                    if (channel_focus_col >= ns->count) {
                        channel_focus_col = ns->count > 0 ? (ns->count - 1) : 0;
                    }
                    audio_play_nav();
                }
            } else if (pressed & SCE_CTRL_DOWN) {
                if (channel_focus_sec + 1 < channel_section_count) {
                    channel_focus_sec++;
                    ChannelSection *ns = &channel_sections[channel_focus_sec];
                    if (channel_focus_col >= ns->count) {
                        channel_focus_col = ns->count > 0 ? (ns->count - 1) : 0;
                    }
                    audio_play_nav();
                }
            } else if (pressed & SCE_CTRL_LEFT) {
                if (channel_focus_col > 0) {
                    channel_focus_col--;
                    audio_play_nav();
                }
            } else if (pressed & SCE_CTRL_RIGHT) {
                if (channel_focus_col + 1 < cur->count) {
                    channel_focus_col++;
                    audio_play_nav();
                }
            } else if ((pressed & SCE_CTRL_SQUARE) && cur->type == CH_SEC_HEADER &&
                       channel_page.description[0] != '\0') {
                channel_desc_modal = 1;
                audio_play_select();
            } else if (pressed & SCE_CTRL_CROSS) {
                audio_play_select();
                if (cur->type == CH_SEC_HEADER) {
                    if (channel_focus_col == 0) {
                        if (channel_page.live_count > 0) {
                            open_player_for_video(&channel_page.live_videos[0]);
                        } else if (channel_page.video_count > 0) {
                            open_player_for_video(&channel_page.videos[0]);
                        } else if (channel_page.shorts_count > 0) {
                            open_channel_short_at(0);
                        } else {
                            status_message = i18n_str(STR_NO_VIDEOS);
                        }
                    } else {
                        toggle_channel_page_subscription();
                    }
                } else if (cur->type == CH_SEC_LIVE) {
                    unsigned int idx = cur->start_idx + channel_focus_col;
                    if (idx < channel_page.live_count) {
                        open_player_for_video(&channel_page.live_videos[idx]);
                    }
                } else if (cur->type == CH_SEC_VIDEOS_TOP || cur->type == CH_SEC_MORE_VIDEOS) {
                    unsigned int idx = cur->start_idx + channel_focus_col;
                    if (idx < channel_page.video_count) {
                        open_player_for_video(&channel_page.videos[idx]);
                    }
                } else if (cur->type == CH_SEC_POSTS) {
                    unsigned int idx = cur->start_idx + channel_focus_col;
                    if (idx < channel_page.post_count) {
                        channel_post_modal_idx = (int)idx;
                    }
                } else if (cur->type == CH_SEC_SHORTS) {
                    unsigned int idx = cur->start_idx + channel_focus_col;
                    if (idx < channel_page.shorts_count) {
                        open_channel_short_at(idx);
                    }
                }
            }
        }

        /* Soporte tactil en Vista de Canal */
        {
            int tx = 0, ty = 0;
            Gesture gesture = gesture_update(touch, &tx, &ty);
            update_channel_scroll(pressed, touch_back);
            if (gesture == GESTURE_TAP) {
                float page_y = (float)ty + channel_scroll;
                int section = ty > CHANNEL_TOP_BAR_H && ty < CHANNEL_VIEW_BOTTOM
                    ? channel_section_at(page_y) : -1;
                if (tx >= 36 && tx <= 290 && ty <= 58) {
                    audio_play_select();
                    open_search_dialog();
                    touch_wait_release = 1;
                } else if (section == 0) {
                    /* Botones dentro de la tarjeta flotante del canal */
                    if (page_y >= 308 && page_y <= 362 && tx >= 50 && tx <= 228) {
                        channel_focus_sec = 0;
                        channel_focus_col = 0;
                        audio_play_select();
                        if (channel_page.live_count > 0) open_player_for_video(&channel_page.live_videos[0]);
                        else if (channel_page.video_count > 0) open_player_for_video(&channel_page.videos[0]);
                        else if (channel_page.shorts_count > 0) open_channel_short_at(0);
                        touch_wait_release = 1;
                    } else if (page_y >= 308 && page_y <= 362 && tx >= 232 && tx <= 380) {
                        channel_focus_sec = 0;
                        channel_focus_col = 1;
                        audio_play_select();
                        toggle_channel_page_subscription();
                        touch_wait_release = 1;
                    } else if (page_y >= 232 && page_y <= 304 && tx >= 40 && tx <= 495 &&
                               channel_page.description[0] != '\0') {
                        channel_desc_modal = 1;
                        audio_play_select();
                        touch_wait_release = 1;
                    }
                } else if (section > 0) {
                    ChannelSection *cur = &channel_sections[section];
                    float row_x = (float)tx - CHANNEL_ROW_X + channel_row_x[section];
                    unsigned int target = row_x > 0.0f
                        ? (unsigned int)(row_x / channel_card_step(cur)) : 0;
                    if (target >= cur->count) {
                        /* beside the last card */
                    } else if (channel_focus_sec == (unsigned int)section && channel_focus_col == target) {
                        audio_play_select();
                        if (cur->type == CH_SEC_LIVE) open_player_for_video(&channel_page.live_videos[cur->start_idx + target]);
                        else if (cur->type == CH_SEC_VIDEOS_TOP || cur->type == CH_SEC_MORE_VIDEOS) open_player_for_video(&channel_page.videos[cur->start_idx + target]);
                        else if (cur->type == CH_SEC_POSTS) channel_post_modal_idx = (int)(cur->start_idx + target);
                        else if (cur->type == CH_SEC_SHORTS) open_channel_short_at(cur->start_idx + target);
                        touch_wait_release = 1;
                    } else {
                        channel_focus_sec = (unsigned int)section;
                        channel_focus_col = target;
                        audio_play_nav();
                    }
                }
            }
        }
        return;
    }

    /* =========================================================================
     * MODO SHORTS VERTICAL (Feed general o Shorts exclusivos del Canal actual)
     * ========================================================================= */
    if (channel_shorts_active || (active_view == 1 && !search_results_active && !sidebar_active)) {
        /* Tarjeta emergente de canal en Shorts */
        if (player_show_channel_card) {
            if (pressed & SCE_CTRL_CIRCLE) {
                player_show_channel_card = 0;
                audio_play_cancel();
                return;
            }
            if (pressed & (SCE_CTRL_UP | SCE_CTRL_DOWN)) {
                player_channel_card_btn = !player_channel_card_btn;
                audio_play_nav();
                return;
            }
            if (pressed & SCE_CTRL_CROSS) {
                audio_play_select();
                if (player_channel_card_btn == 0) {
                    toggle_player_subscription();
                } else {
                    YoutubeChannelBrief go_brief = player_channel_brief;
                    char go_name[96];
                    snprintf(go_name, sizeof(go_name), "%s",
                             go_brief.name[0] ? go_brief.name : player_video_author);
                    flush_watch_progress();
                    video_player_close();
                    channel_shorts_active = 0;
                    shorts_playing_index = -1;
                    shorts_show_comments = 0;
                    shorts_phone_mode = 0;
                    player_show_channel_card = 0;
                    open_channel_view(go_brief.channel_id, go_name,
                                      go_brief.handle, go_brief.subscribers);
                    touch_wait_release = 1;
                }
                return;
            }
            if (touch && touch->reportNum > 0 && previous_touch_x < 0) {
                int tx = touch->report[0].x / 2;
                int ty = touch->report[0].y / 2;
                if (tx < 600) {
                    player_show_channel_card = 0;
                    audio_play_cancel();
                    touch_wait_release = 1;
                } else if (tx >= 624 && tx <= 920 && ty >= 262 && ty <= 314) {
                    player_channel_card_btn = 0;
                    audio_play_select();
                    toggle_player_subscription();
                    touch_wait_release = 1;
                } else if (tx >= 624 && tx <= 920 && ty >= 320 && ty <= 372) {
                    player_channel_card_btn = 1;
                    audio_play_select();
                    YoutubeChannelBrief go_brief = player_channel_brief;
                    char go_name[96];
                    snprintf(go_name, sizeof(go_name), "%s",
                             go_brief.name[0] ? go_brief.name : player_video_author);
                    flush_watch_progress();
                    video_player_close();
                    channel_shorts_active = 0;
                    shorts_playing_index = -1;
                    shorts_show_comments = 0;
                    shorts_phone_mode = 0;
                    player_show_channel_card = 0;
                    open_channel_view(go_brief.channel_id, go_name,
                                      go_brief.handle, go_brief.subscribers);
                    touch_wait_release = 1;
                }
                previous_touch_x = tx;
                previous_touch_y = ty;
            } else if (!touch || touch->reportNum == 0) {
                previous_touch_x = -1;
                previous_touch_y = -1;
            }
            return;
        }
        /* Combinacion L + R o boton START: Alternar Modo Telefono Vertical (90 grados) */
        SceCtrlData pad_now;
        memset(&pad_now, 0, sizeof(pad_now));
        sceCtrlPeekBufferPositive(0, &pad_now, 1);
        int lr_combo = ((pressed & (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER)) != 0) &&
                       ((pad_now.buttons & (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER)) ==
                        (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER));
        if ((pressed & SCE_CTRL_START) || lr_combo) {
            shorts_phone_mode = !shorts_phone_mode;
            s_phone_ui_dirty = 1;
            audio_play_select();
            status_message = shorts_phone_mode
                ? i18n_str(STR_PHONE_HINT)
                : i18n_str(STR_STANDARD_VIEW);
            return;
        }

        /* Cuando el Short termina de reproducirse, repetir desde el principio usando el buffer ya descargado */
        if (video_player_get_status() == VPLAYER_COMPLETED) {
            video_player_restart_from_buffer();
        }

        if (shorts_show_comments) {
            if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_CROSS | SCE_CTRL_SQUARE)) {
                shorts_show_comments = 0;
                s_phone_ui_dirty = 1;
                audio_play_cancel();
            } else if (pressed & (SCE_CTRL_UP | SCE_CTRL_LEFT)) {
                if (shorts_comment_scroll > 0) {
                    shorts_comment_scroll--;
                    s_phone_ui_dirty = 1;
                    audio_play_nav();
                }
            } else if (pressed & (SCE_CTRL_DOWN | SCE_CTRL_RIGHT)) {
                if (shorts_comment_scroll + 3 < shorts_comment_count) {
                    shorts_comment_scroll++;
                    s_phone_ui_dirty = 1;
                    audio_play_nav();
                }
            }

            if (touch && touch->reportNum > 0 && previous_touch_x < 0) {
                int tx = touch->report[0].x / 2;
                int ty = touch->report[0].y / 2;
                if (shorts_phone_mode || tx < 625 || (tx >= 890 && ty <= 70)) {
                    shorts_show_comments = 0;
                    s_phone_ui_dirty = 1;
                    audio_play_cancel();
                }
                previous_touch_x = tx;
                previous_touch_y = ty;
            } else if (!touch || touch->reportNum == 0) {
                previous_touch_x = -1;
                previous_touch_y = -1;
            }
            return;
        }

        /* Si esta en Modo Telefono Vertical, mapear la cruceta segun como se sujeta la PS Vita */
        unsigned int btn_next_short = SCE_CTRL_DOWN;
        unsigned int btn_prev_short = SCE_CTRL_UP;
        unsigned int btn_nav_left   = SCE_CTRL_LEFT;
        unsigned int btn_nav_right  = SCE_CTRL_RIGHT;
        if (shorts_phone_mode) {
            if (shorts_phone_clockwise) {
                /* Rotado 90° horario (cruceta arriba al sujetar como telefono):
                 * Fisico IZQUIERDA = Abajo en telefono (Siguiente Short)
                 * Fisico DERECHA   = Arriba en telefono (Short anterior) */
                btn_next_short = SCE_CTRL_DOWN | SCE_CTRL_LEFT;
                btn_prev_short = SCE_CTRL_UP;
                btn_nav_left   = 0;
                btn_nav_right  = SCE_CTRL_RIGHT;
            } else {
                btn_next_short = SCE_CTRL_DOWN | SCE_CTRL_RIGHT;
                btn_prev_short = SCE_CTRL_UP;
                btn_nav_left   = SCE_CTRL_LEFT;
                btn_nav_right  = 0;
            }
        }

        /* Siguiente Short */
        if (pressed & btn_next_short) {
            if (active_shorts_count() > 0) {
                audio_play_nav();
                advance_to_next_short();
            }
            return;
        }

        /* Short anterior */
        if (pressed & btn_prev_short) {
            if (active_shorts_count() > 0 && shorts_index > 0) {
                audio_play_nav();
                start_short_playback(shorts_index - 1);
                status_message = channel_shorts_active ? i18n_str(STR_PREV_CH_SHORT) : i18n_str(STR_PREV_SHORT);
            }
            return;
        }

        /* Navegar entre Barra Lateral, Suscribirse, Play, Like, Dislike, Comentarios */
        if (btn_nav_left && (pressed & btn_nav_left)) {
            audio_play_nav();
            if (shorts_focus_btn == SHORTS_BTN_SUBSCRIBE) {
                if (!shorts_phone_mode && !channel_shorts_active) {
                    sidebar_active = 1;
                    selected_sidebar = 1;
                } else {
                    shorts_focus_btn = SHORTS_BTN_SHARE;
                }
            } else if (shorts_focus_btn == SHORTS_BTN_PLAY) {
                shorts_focus_btn = SHORTS_BTN_SUBSCRIBE;
            } else if (shorts_focus_btn > SHORTS_BTN_PLAY) {
                shorts_focus_btn--;
            }
            s_phone_ui_dirty = 1;
            return;
        }

        if (btn_nav_right && (pressed & btn_nav_right)) {
            audio_play_nav();
            if (shorts_focus_btn == SHORTS_BTN_SUBSCRIBE) {
                shorts_focus_btn = SHORTS_BTN_PLAY;
            } else if (shorts_focus_btn < SHORTS_BTN_COUNT - 1) {
                shorts_focus_btn++;
            } else {
                shorts_focus_btn = SHORTS_BTN_SUBSCRIBE;
            }
            s_phone_ui_dirty = 1;
            return;
        }

        /* Atajos rapidos en Shorts: CUADRADO = Comentarios, L = Like, R = Suscribirse */
        if (pressed & SCE_CTRL_SQUARE) {
            audio_play_select();
            shorts_show_comments = !shorts_show_comments;
            shorts_comment_scroll = 0;
            s_phone_ui_dirty = 1;
            if (shorts_show_comments && shorts_comment_count == 0 && shorts_meta_state != 1) {
                start_shorts_meta_request(player_video_id);
            }
            return;
        }
        if (pressed & SCE_CTRL_LTRIGGER) {
            audio_play_select();
            player_like_state = (player_like_state == 1) ? 0 : 1;
            youtube_set_video_rating(player_video_id, player_like_state);
            s_phone_ui_dirty = 1;
            status_message = (player_like_state == 1) ? i18n_str(STR_LIKED_SHORT) : i18n_str(STR_LIKE_REMOVED);
            return;
        }
        if (pressed & SCE_CTRL_RTRIGGER) {
            audio_play_select();
            toggle_player_subscription();
            s_phone_ui_dirty = 1;
            return;
        }

        /* Boton X: Ejecutar accion del boton enfocado en el Short */
        if (pressed & SCE_CTRL_CROSS) {
            audio_play_select();
            if (player_error_msg[0] != '\0') {
                start_short_playback(shorts_index);
                return;
            }
            if (shorts_phone_mode && video_player_get_status() == VPLAYER_PAUSED) {
                video_player_play();
                s_phone_ui_dirty = 1;
                return;
            }
            switch (shorts_focus_btn) {
                case SHORTS_BTN_PLAY:
                    video_player_toggle_pause();
                    break;
                case SHORTS_BTN_SUBSCRIBE:
                    toggle_player_subscription();
                    break;
                case SHORTS_BTN_LIKE:
                    player_like_state = (player_like_state == 1) ? 0 : 1;
                    youtube_set_video_rating(player_video_id, player_like_state);
                    status_message = (player_like_state == 1) ? i18n_str(STR_LIKED_SHORT) : i18n_str(STR_LIKE_REMOVED);
                    break;
                case SHORTS_BTN_DISLIKE:
                    if (shorts_phone_mode) {   /* "Save" there */
                        toggle_player_saved();
                        break;
                    }
                    player_like_state = (player_like_state == -1) ? 0 : -1;
                    youtube_set_video_rating(player_video_id, player_like_state);
                    status_message = (player_like_state == -1) ? i18n_str(STR_DISLIKED_SHORT) : i18n_str(STR_DISLIKE_REMOVED);
                    break;
                case SHORTS_BTN_COMMENTS:
                    shorts_show_comments = !shorts_show_comments;
                    shorts_comment_scroll = 0;
                    if (shorts_show_comments && shorts_comment_count == 0 && shorts_meta_state != 1) {
                        start_shorts_meta_request(player_video_id);
                    }
                    break;
                case SHORTS_BTN_SHARE:
                    shorts_phone_mode = !shorts_phone_mode;
                    status_message = shorts_phone_mode
                        ? i18n_str(STR_PHONE_ON)
                        : i18n_str(STR_STANDARD_VIEW);
                    break;
                default:
                    break;
            }
            s_phone_ui_dirty = 1;
            return;
        }

        if (pressed & SCE_CTRL_CIRCLE) {
            audio_play_cancel();
            if (shorts_phone_mode) {
                shorts_phone_mode = 0;
                s_phone_ui_dirty = 1;
                status_message = i18n_str(STR_STANDARD_VIEW);
            } else if (channel_shorts_active) {
                close_channel_shorts();
            } else {
                sidebar_active = 1;
                selected_sidebar = 1;
            }
            return;
        }

        /* Soporte Touch y Deslizamiento en Modo Telefono Vertical vs Modo Estandar */
        if (touch && touch->reportNum > 0) {
            int tx = touch->report[0].x / 2;
            int ty = touch->report[0].y / 2;

            if (shorts_phone_mode) {
                /* Coordenadas en el espacio del telefono (px: 0..544 ancho, py: 0..960 alto) */
                int px = shorts_phone_clockwise ? ty : (544 - ty);
                int py = shorts_phone_clockwise ? (960 - tx) : tx;

                if (shorts_touch_start_y < 0) {
                    shorts_touch_start_x = px;
                    shorts_touch_start_y = py;
                    shorts_swipe_handled = 0;

                    if (py >= 16 && py <= 64 && px >= 320 && px <= 385) {
                        /* Icono Bocina/Mute en Modo Telefono */
                        shorts_muted = !shorts_muted;
                        video_player_set_volume(shorts_muted ? 0 : player_volume);
                        s_phone_ui_dirty = 1;
                        shorts_swipe_handled = 1;
                    } else if (py >= 16 && py <= 64 && px >= 395 && px <= 460) {
                        /* Icono Lupa (Buscar) en Modo Telefono */
                        shorts_phone_mode = 0;
                        open_search_dialog();
                        touch_wait_release = 1;
                        shorts_swipe_handled = 1;
                    } else if (py >= 16 && py <= 64 && px >= 470 && px <= 540) {
                        /* Icono Menu (...) -> Salir de Modo Telefono */
                        shorts_phone_mode = 0;
                        s_phone_ui_dirty = 1;
                        touch_wait_release = 1;
                        shorts_swipe_handled = 1;
                    } else if (py >= 72 && py <= 122 && px >= 16 && px <= 245) {
                        /* Pill "Suscripciones" arriba */
                        shorts_phone_mode = 0;
                        switch_to_sidebar_view(3);
                        touch_wait_release = 1;
                        shorts_swipe_handled = 1;
                    } else if (px >= 445 && px <= 540 && py >= 400 && py <= 488) {
                        /* Boton Corazon (Like) */
                        audio_play_select();
                        shorts_focus_btn = SHORTS_BTN_LIKE;
                        player_like_state = (player_like_state == 1) ? 0 : 1;
                        youtube_set_video_rating(player_video_id, player_like_state);
                        s_phone_ui_dirty = 1;
                        shorts_swipe_handled = 1;
                    } else if (px >= 445 && px <= 540 && py >= 492 && py <= 580) {
                        /* Boton Comentarios */
                        audio_play_select();
                        shorts_focus_btn = SHORTS_BTN_COMMENTS;
                        shorts_show_comments = !shorts_show_comments;
                        shorts_comment_scroll = 0;
                        if (shorts_show_comments && shorts_comment_count == 0 && shorts_meta_state != 1) {
                            start_shorts_meta_request(player_video_id);
                        }
                        s_phone_ui_dirty = 1;
                        shorts_swipe_handled = 1;
                    } else if (px >= 445 && px <= 540 && py >= 584 && py <= 672) {
                        /* "Save", in the place of the dislike button */
                        audio_play_select();
                        shorts_focus_btn = SHORTS_BTN_DISLIKE;
                        toggle_player_saved();
                        s_phone_ui_dirty = 1;
                        shorts_swipe_handled = 1;
                    } else if (py >= 760 && py <= 838 && px >= 20 && px <= 380) {
                        /* Boton Suscribirse blanco abajo */
                        audio_play_select();
                        shorts_focus_btn = SHORTS_BTN_SUBSCRIBE;
                        toggle_player_subscription();
                        s_phone_ui_dirty = 1;
                        shorts_swipe_handled = 1;
                    } else if (py >= 890 && px <= 140) {
                        /* Barra inferior: Home */
                        shorts_phone_mode = 0;
                        switch_to_sidebar_view(0);
                        touch_wait_release = 1;
                        shorts_swipe_handled = 1;
                    } else if (py >= 890 && px >= 400) {
                        /* Barra inferior: Perfil */
                        shorts_phone_mode = 0;
                        account_view = 1;
                        touch_wait_release = 1;
                        shorts_swipe_handled = 1;
                    }
                } else if (!shorts_swipe_handled) {
                    int dpy = py - shorts_touch_start_y;
                    if (dpy < -50) {
                        shorts_swipe_handled = 1;
                        if (active_shorts_count() > 0) {
                            audio_play_nav();
                            advance_to_next_short();
                        }
                    } else if (dpy > 50) {
                        shorts_swipe_handled = 1;
                        if (active_shorts_count() > 0 && shorts_index > 0) {
                            audio_play_nav();
                            start_short_playback(shorts_index - 1);
                        }
                    }
                }
                previous_touch_x = tx;
                previous_touch_y = ty;
                return;
            }

            if (shorts_touch_start_y < 0) {
                shorts_touch_start_x = tx;
                shorts_touch_start_y = ty;
                shorts_swipe_handled = 0;

                /* Verificar toques directos en botones */
                int sb_hit = (tx < 74) ? sidebar_hit_index(ty) : -1;
                if (tx < 52 && ty < 54) {
                    audio_play_select();
                    account_view = 1;
                    sidebar_active = 0;
                    touch_wait_release = 1;
                    shorts_swipe_handled = 1;
                } else if (sb_hit >= 0) {
                    vt_log(VT_LOG_DEBUG, "[Touch] shorts sidebar tap x=%d y=%d -> %d", tx, ty, sb_hit);
                    audio_play_select();
                    switch_to_sidebar_view((unsigned int)sb_hit);
                    touch_wait_release = 1;
                    shorts_swipe_handled = 1;
                } else if (tx >= 584 && tx <= 628 && ty >= 14 && ty <= 56) {
                    /* Boton Expandir [↗] arriba a la derecha del Short -> Modo Telefono Vertical */
                    audio_play_select();
                    shorts_phone_mode = 1;
                    s_phone_ui_dirty = 1;
                    status_message = i18n_str(STR_PHONE_HINT);
                    shorts_swipe_handled = 1;
                } else if (tx >= 60 && tx <= 200 && ty >= 395 && ty <= 442) {
                    /* Tocar icono o nombre del canal en Shorts -> abrir tarjeta de canal */
                    audio_play_select();
                    player_show_channel_card = 1;
                    player_channel_card_btn = 0;
                    touch_wait_release = 1;
                    shorts_swipe_handled = 1;
                } else if (tx >= 202 && tx <= s_short_sub_pill_end && ty >= 395 && ty <= 442) {
                    /* Boton Suscribirse (abajo a la izquierda) */
                    audio_play_select();
                    shorts_focus_btn = SHORTS_BTN_SUBSCRIBE;
                    toggle_player_subscription();
                    shorts_swipe_handled = 1;
                } else if (tx >= 624 && tx <= 690 && ty >= 195 && ty <= 260) {
                    /* Boton Like */
                    audio_play_select();
                    shorts_focus_btn = SHORTS_BTN_LIKE;
                    player_like_state = (player_like_state == 1) ? 0 : 1;
                    youtube_set_video_rating(player_video_id, player_like_state);
                    shorts_swipe_handled = 1;
                } else if (tx >= 624 && tx <= 690 && ty >= 264 && ty <= 329) {
                    /* Boton Dislike */
                    audio_play_select();
                    shorts_focus_btn = SHORTS_BTN_DISLIKE;
                    player_like_state = (player_like_state == -1) ? 0 : -1;
                    youtube_set_video_rating(player_video_id, player_like_state);
                    shorts_swipe_handled = 1;
                } else if (tx >= 624 && tx <= 690 && ty >= 333 && ty <= 398) {
                    /* Boton Comentarios */
                    audio_play_select();
                    shorts_focus_btn = SHORTS_BTN_COMMENTS;
                    shorts_show_comments = !shorts_show_comments;
                    shorts_comment_scroll = 0;
                    if (shorts_show_comments && shorts_comment_count == 0 && shorts_meta_state != 1) {
                        start_shorts_meta_request(player_video_id);
                    }
                    shorts_swipe_handled = 1;
                } else if (tx >= 624 && tx <= 690 && ty >= 402 && ty <= 466) {
                    /* Boton Compartir / Pantalla completa */
                    audio_play_select();
                    shorts_focus_btn = SHORTS_BTN_SHARE;
                    if (shorts_index < active_shorts_count()) {
                        YoutubeVideo cur_v = active_shorts_list()[shorts_index];
                        if (channel_shorts_active) close_channel_shorts();
                        open_player_for_video(&cur_v);
                    }
                    shorts_swipe_handled = 1;
                } else if (tx >= 880 && tx <= 948 && ty >= 245 && ty <= 310) {
                    /* Boton flecha abajo (Siguiente Short) a la derecha */
                    if (active_shorts_count() > 0) {
                        audio_play_nav();
                        advance_to_next_short();
                    }
                    shorts_swipe_handled = 1;
                } else if (tx >= 384 && tx <= 426 && ty >= 16 && ty <= 56) {
                    /* Boton Volumen/Mute arriba a la izquierda del Short */
                    shorts_muted = !shorts_muted;
                    video_player_set_volume(shorts_muted ? 0 : player_volume);
                    shorts_swipe_handled = 1;
                }
            } else if (!shorts_swipe_handled) {
                int dy = ty - shorts_touch_start_y;
                if (dy < -36) {
                    /* Deslizamiento de abajo hacia arriba -> Siguiente Short */
                    shorts_swipe_handled = 1;
                    if (active_shorts_count() > 0) {
                        audio_play_nav();
                        advance_to_next_short();
                    }
                } else if (dy > 36) {
                    /* Deslizamiento de arriba hacia abajo -> Short anterior */
                    shorts_swipe_handled = 1;
                    if (active_shorts_count() > 0 && shorts_index > 0) {
                        audio_play_nav();
                        start_short_playback(shorts_index - 1);
                        status_message = channel_shorts_active ? i18n_str(STR_PREV_CH_SHORT) : i18n_str(STR_PREV_SHORT);
                    }
                }
            }
            previous_touch_x = tx;
            previous_touch_y = ty;
        } else {
            /* Si solto el toque en el centro del video sin deslizar -> Play/Pause */
            if (shorts_touch_start_y >= 0 && !shorts_swipe_handled) {
                if (shorts_phone_mode) {
                    if (shorts_touch_start_x >= 30 && shorts_touch_start_x <= 420 &&
                        shorts_touch_start_y >= 140 && shorts_touch_start_y <= 740) {
                        video_player_toggle_pause();
                        s_phone_ui_dirty = 1;
                    }
                } else if (shorts_touch_start_x >= 340 && shorts_touch_start_x <= 630 &&
                           shorts_touch_start_y >= 10 && shorts_touch_start_y <= 526) {
                    video_player_toggle_pause();
                }
            }
            shorts_touch_start_x = -1;
            shorts_touch_start_y = -1;
            shorts_swipe_handled = 0;
            previous_touch_x = -1;
            previous_touch_y = -1;
        }

        /* Panel tactil trasero para deslizar Shorts (deshabilitado en Modo Telefono / Pantalla Completa) */
        if (!shorts_phone_mode && touch_back && touch_back->reportNum > 0) {
            int back_y = touch_back->report[0].y;
            if (previous_back_touch_y >= 0) {
                int delta_back_y = back_y - previous_back_touch_y;
                if (delta_back_y < -80 && active_shorts_count() > 0) {
                    advance_to_next_short();
                    audio_play_nav();
                    previous_back_touch_y = back_y;
                } else if (delta_back_y > 80 && active_shorts_count() > 0 && shorts_index > 0) {
                    start_short_playback(shorts_index - 1);
                    audio_play_nav();
                    previous_back_touch_y = back_y;
                }
            } else {
                previous_back_touch_y = back_y;
            }
        } else {
            previous_back_touch_y = -1;
        }
        return;
    }

    if (sidebar_active && selected_sidebar == SIDEBAR_SEARCH) {
        if (pressed & SCE_CTRL_LEFT) {
            audio_play_nav();
            selected_sidebar = SIDEBAR_ACCOUNT;
        } else if (pressed & SCE_CTRL_DOWN) {
            audio_play_nav();
            sidebar_active = 0;
        } else if (pressed & SCE_CTRL_CROSS) {
            audio_play_select();
            open_search_dialog();
            return;
        }
    } else if (sidebar_active) {
        if (pressed & SCE_CTRL_UP) {
            audio_play_nav();
            selected_sidebar = sidebar_neighbour(selected_sidebar, -1);
        } else if (pressed & SCE_CTRL_DOWN) {
            audio_play_nav();
            selected_sidebar = sidebar_neighbour(selected_sidebar, 1);
        } else if (pressed & SCE_CTRL_RIGHT) {
            audio_play_nav();
            if (selected_sidebar == SIDEBAR_ACCOUNT && has_search_bar()) selected_sidebar = SIDEBAR_SEARCH;
            else sidebar_active = 0;
        } else if (pressed & SCE_CTRL_CROSS) {
            audio_play_select();
            if (selected_sidebar == SIDEBAR_ACCOUNT) {
                /* the picture stays selected for when the window is closed */
                account_view = 1;
                account_status = youtube_is_logged_in()
                    ? "Sesion guardada en esta consola"
                    : "Inicia sesion o registrate";
                return;
            }
            switch_to_sidebar_view(selected_sidebar);
            /* this press is used up: it must not also act inside the new view */
            pressed &= ~SCE_CTRL_CROSS;
        }
    } else {
        if (active_view == 5) {
            pressed = settings_buttons(pressed);
        } else {
            unsigned int row_cols = shelf_focused()
                ? (home_shorts_count < HOME_SHORTS_SHELF_COLS ? home_shorts_count : HOME_SHORTS_SHELF_COLS)
                : grid_columns();
            if (row_cols == 0) row_cols = 1;

            if (pressed & (SCE_CTRL_UP | SCE_CTRL_DOWN)) {
                unsigned int total_active = grid_total();
                unsigned int rows = grid_rows();
                unsigned int row = focus_row();
                audio_play_nav();
                if (pressed & SCE_CTRL_UP) {
                    if (shelf_focused()) set_focus_row(0);
                    else if (row == 1 && shelf_exists()) set_focus_shelf();
                    else if (row > 0) set_focus_row(row - 1);
                    else {
                        sidebar_active = 1;
                        selected_sidebar = SIDEBAR_SEARCH;
                    }
                } else if (shelf_focused()) {
                    if (rows > 1) set_focus_row(1);
                } else if (row == 0 && shelf_exists()) {
                    set_focus_shelf();
                } else if (row + 1 < rows) {
                    set_focus_row(row + 1);
                    /* Precarga anticipada en Inicio cuando faltan 2 filas para llegar al final */
                    if (active_view == 0 && !search_results_active &&
                        content_offset + (CARD_ROWS + 1) * CARD_COLUMNS >= online_video_count) {
                        start_home_more_request();
                    }
                } else if (active_view == 0 && !search_results_active && total_active > 0) {
                    /* Llego a la ultima fila de Inicio: cargar mas videos sin regresar arriba */
                    home_more_auto_scroll_pending = 1;
                    start_home_more_request();
                    status_message = i18n_str(STR_LOADING_MORE);
                }
                if (shelf_focused()) {
                    unsigned int cols = home_shorts_count < HOME_SHORTS_SHELF_COLS
                        ? home_shorts_count : HOME_SHORTS_SHELF_COLS;
                    if (selected_column >= cols) selected_column = cols - 1;
                } else {
                    if (selected_column >= grid_columns()) selected_column = grid_columns() - 1;
                    if (total_active && content_offset + selected_column >= total_active) selected_column = 0;
                }
            }

            if ((pressed & (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER)) && channel_list_shown()) {
                audio_play_nav();
                jump_to_letter(pressed & SCE_CTRL_RTRIGGER ? 1 : -1);
            }

            if (pressed & SCE_CTRL_LEFT) {
                audio_play_nav();
                if (selected_column == 0) {
                    enter_sidebar();
                } else {
                    --selected_column;
                }
            } else if (pressed & SCE_CTRL_RIGHT) {
                audio_play_nav();
                selected_column = (selected_column + 1) % row_cols;
            }
        }
    }

    if ((pressed & SCE_CTRL_SQUARE) && !sidebar_active && active_view == 4 && !search_results_active) {
        history_clear();
        clear_thumbnails(history_thumbnails);
        memset(history_thumb_ids, 0, sizeof(history_thumb_ids));
        audio_play_cancel();
        content_offset = 0;
        selected_row = 0;
        selected_column = 0;
        status_message = i18n_str(STR_HIST_CLEARED);
    }

    if ((pressed & SCE_CTRL_CROSS) && !sidebar_active) {
        if (active_view == 5) {
            settings_confirm();
        } else if (has_home_shorts_shelf() && selected_row == 1) {
            open_home_short_at(selected_column);
        } else if (active_view == 4 && !search_results_active) {
            unsigned int count = history_count();
            unsigned int video_index = content_offset +
                selected_row * grid_columns() + selected_column;
            if (video_index < count) {
                const YoutubeVideo *hvid = history_get(video_index);
                if (hvid) {
                    audio_play_select();
                    open_player_for_video(hvid);
                    status_message = i18n_str(STR_CONSULTING_STREAMS);
                }
            } else {
                audio_play_cancel();
                status_message = i18n_str(STR_NO_VIDEO_AVAILABLE);
            }
        } else if (active_view == 3 && !search_results_active) {
            if (!youtube_has_subscriptions()) {
                account_view = 1;
                audio_play_select();
                status_message = i18n_str(STR_NEED_LOGIN);
            } else {
                unsigned int video_index = content_offset +
                    selected_row * grid_columns() + selected_column;
                if (video_index < subs_video_count) {
                    audio_play_select();
                    open_player_for_video(&subs_videos[video_index]);
                    status_message = i18n_str(STR_CONSULTING_STREAMS);
                } else {
                    audio_play_cancel();
                    status_message = i18n_str(STR_NO_VIDEO_AVAILABLE);
                }
            }
        } else {
            YoutubeVideo *videos = search_results_active
                ? search_videos : online_videos;
            unsigned int count = search_results_active
                ? search_video_count : online_video_count;
            unsigned int video_index = content_offset +
                selected_row * grid_columns() + selected_column;
            if (video_index < count) {
                audio_play_select();
                if (videos[video_index].is_channel == YT_ITEM_CHANNEL) {
                    open_channel_view(videos[video_index].id, videos[video_index].title,
                                      videos[video_index].channel, videos[video_index].published);
                } else {
                    open_player_for_video(&videos[video_index]);
                    if (player_active) status_message = i18n_str(STR_CONSULTING_STREAMS);
                }
            } else {
                audio_play_cancel();
                status_message = i18n_str(STR_NO_VIDEO_AVAILABLE);
            }
        }
    }

    if (pressed & SCE_CTRL_CIRCLE) {
        audio_play_cancel();
        if (search_results_active && search_kind == LIST_OF_SEARCH) {
            cancel_search_worker();
            search_results_active = 0;
            search_label[0] = 0;
            /* a search from the channels leads to a page not loaded yet */
            if (active_view == 3) switch_to_sidebar_view(3);
            status_message = i18n_str(STR_SEARCH_CLOSED);
        } else if (!sidebar_active && active_view == 5 && settings_in_group) {
            settings_in_group = 0;
        } else if (!sidebar_active && search_results_active && leave_playlist()) {
            /* the playlists are shown again */
        } else if (!sidebar_active) {
            sidebar_active = 1;
            selected_sidebar = sidebar_current();
        } else if (sidebar_current() != 0) {
            switch_to_sidebar_view(0);
        } else {
            sidebar_active = 0;
            status_message = i18n_str(STR_SELECT_VIDEO_HINT);
        }
    }

    {
        int x = 0, y = 0;
        Gesture gesture = gesture_update(touch, &x, &y);
        if (gesture == GESTURE_SWIPE_LEFT) {
            enter_sidebar();
        } else if (gesture == GESTURE_SWIPE_RIGHT) {
            sidebar_active = 0;
        } else if (gesture == GESTURE_TAP) {
            int has_header_search = has_search_bar();
            int sb_hit = (x < 74) ? sidebar_hit_index(y) : -1;
            vt_log(VT_LOG_DEBUG, "[Touch] home tap x=%d y=%d view=%u sb=%d", x, y, active_view, sb_hit);

            if (x < 48 && y < 54) {
                audio_play_select();
                account_view = 1;
                account_status = youtube_is_logged_in()
                    ? "Sesion guardada en esta consola"
                    : "Inicia sesion o registrate";
                sidebar_active = 0;
                touch_wait_release = 1;
            } else if (has_header_search &&
                       ((x >= 48 && x <= 300 && y < 54) ||
                        (x >= 74 && x <= 300 && y < 70))) {
                audio_play_select();
                log_event("search_open_source=touch x=%d y=%d", x, y);
                open_search_dialog();
                touch_wait_release = 1;
            } else if (sb_hit >= 0) {
                audio_play_select();
                switch_to_sidebar_view((unsigned int)sb_hit);
                touch_wait_release = 1;
            } else if (x >= 74 && y >= 82 && y < 516) {
                sidebar_active = 0;
                if (active_view == 5) {
                    settings_tap(x, y);
                } else if (shelf_exists() && y >= (int)shelf_top() &&
                           y < (int)(shelf_top() + SHELF_BLOCK_H)) {
                    unsigned int max_cols = home_shorts_count < HOME_SHORTS_SHELF_COLS
                        ? home_shorts_count : HOME_SHORTS_SHELF_COLS;
                    unsigned int tapped_col = (unsigned int)((x - 74) / (int)SHELF_PITCH_X);
                    if (tapped_col >= max_cols) tapped_col = max_cols - 1;
                    if (shelf_focused() && selected_column == tapped_col) {
                        open_home_short_at(tapped_col);
                        touch_wait_release = 1;
                    } else {
                        set_focus_shelf();
                        selected_column = tapped_col;
                        audio_play_nav();
                    }
                } else {
                    unsigned int tapped_col = (unsigned int)((x - 74) / (int)grid_pitch_x());
                    unsigned int tapped_row = 0;
                    while (tapped_row + 1 < grid_rows() && y >= (int)grid_row_y(tapped_row + 1) - 4) {
                        ++tapped_row;
                    }
                    if (tapped_col >= grid_columns()) tapped_col = grid_columns() - 1;
                    if (!shelf_focused() && selected_column == tapped_col && focus_row() == tapped_row) {
                        /* Segundo toque sobre la misma tarjeta abre el video */
                        unsigned int video_index = tapped_row * grid_columns() + tapped_col;
                        if (active_view == 4 && !search_results_active) {
                            const YoutubeVideo *hv = history_get(video_index);
                            if (hv) { open_player_for_video(hv); touch_wait_release = 1; }
                        } else if (active_view == 3 && !search_results_active) {
                            if (video_index < subs_video_count) { open_player_for_video(&subs_videos[video_index]); touch_wait_release = 1; }
                        } else {
                            YoutubeVideo *videos = search_results_active ? search_videos : online_videos;
                            unsigned int count = search_results_active ? search_video_count : online_video_count;
                            if (video_index < count) {
                                if (videos[video_index].is_channel == YT_ITEM_CHANNEL) {
                                    open_channel_view(videos[video_index].id, videos[video_index].title,
                                                      videos[video_index].channel, videos[video_index].published);
                                } else {
                                    open_player_for_video(&videos[video_index]);
                                }
                                touch_wait_release = 1;
                            }
                        }
                    } else {
                        if (tapped_row * grid_columns() + tapped_col < grid_total()) {
                            selected_column = tapped_col;
                            set_focus_row(tapped_row);
                            audio_play_nav();
                        }
                    }
                }
            }
        }

    }

    if (active_view != 5) {
        update_grid_scroll(touch_back);
    }
}

static unsigned int s_spinner_tick = 0;

/* Animacion circular giratoria estilo YouTube para carga inicial y espera de buffer */
static void draw_loading_spinner(float cx, float cy, float radius, float stroke, const char *label)
{
    vita2d_draw_fill_circle(cx, cy, radius + 12.0f, RGBA8(10, 10, 14, 175));

    if (stroke < 4.0f) stroke = 4.0f;
    draw_circle_outline(cx, cy, radius - stroke * 0.4f, stroke * 0.8f, RGBA8(255, 255, 255, 42));

    /* the turning arc grows wider and brighter towards its head */
    const unsigned int arc_steps = 40;
    const float head_angle = (float)s_spinner_tick * 0.14f;
    vita2d_color_vertex *strip = new_strip((arc_steps + 1) * 2);
    if (strip) {
        for (unsigned int i = 0; i <= arc_steps; i++) {
            float t = (float)i / (float)arc_steps;
            float a = head_angle - (1.0f - t) * 4.55f;
            float half = stroke * 0.5f * (0.72f + 0.35f * t);
            unsigned int color = RGBA8(255, 255, 255, (unsigned char)(45.0f + 210.0f * t * t));
            set_vertex(&strip[i * 2], cx + cosf(a) * (radius - half), cy + sinf(a) * (radius - half), color);
            set_vertex(&strip[i * 2 + 1], cx + cosf(a) * (radius + half), cy + sinf(a) * (radius + half), color);
        }
        vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, strip, (arc_steps + 1) * 2);
    }
    vita2d_draw_fill_circle(cx + cosf(head_angle) * radius, cy + sinf(head_angle) * radius,
                            stroke * 0.535f, RGBA8(255, 255, 255, 255));

    if (label && label[0]) {
        float lw = (float)text_width(0.54f, label);
        float pw = lw + 28.0f;
        float px = cx - pw * 0.5f;
        float py = cy + radius + 20.0f;
        draw_rounded_rectangle(px, py, pw, 28.0f, 14.0f, RGBA8(10, 10, 14, 190));
        draw_text(cx - lw * 0.5f, py + 19.5f, RGBA8(245, 245, 250, 255), 0.54f, label);
    }
}

/* Dibuja texto con salto de linea por palabras hasta max_lines; retorna lineas dibujadas */
static int draw_wrapped_lines(float x, float y, float line_h, float max_w, float scale,
                              unsigned int color, const char *text, int max_lines, int add_more_hint)
{
    if (!text || !text[0] || max_lines <= 0) return 0;
    const char *p = text;
    int drawn = 0;

    while (*p && drawn < max_lines) {
        while (*p == ' ' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;

        char line[160];
        size_t len = 0;
        const char *last_space = NULL;
        size_t last_space_len = 0;
        const char *q = p;

        while (*q && *q != '\n' && *q != '\r' && len < sizeof(line) - 8) {
            unsigned char ch = (unsigned char)*q;
            size_t clen = 1;
            if ((ch & 0xE0) == 0xC0) clen = 2;
            else if ((ch & 0xF0) == 0xE0) clen = 3;
            else if ((ch & 0xF8) == 0xF0) clen = 4;

            if (len + clen >= sizeof(line) - 8) break;
            memcpy(line + len, q, clen);
            line[len + clen] = '\0';

            float w = (float)text_width(scale, line);
            if (w > max_w && len > 0) {
                line[len] = '\0';
                break;
            }
            len += clen;
            if (*q == ' ') {
                last_space = q;
                last_space_len = len - 1;
            }
            q += clen;
        }

        if (*q && *q != '\n' && *q != '\r' && last_space && last_space_len > 0 && drawn + 1 < max_lines) {
            line[last_space_len] = '\0';
            p = last_space + 1;
        } else {
            p = q;
        }

        while (*p == ' ') p++;
        if (drawn + 1 == max_lines && *p != '\0') {
            const char *suf = add_more_hint ? i18n_str(STR_MORE_WORD) : "...";
            size_t slen = strlen(suf);
            while (len > 4) {
                if (len + slen < sizeof(line)) {
                    strcpy(line + len, suf);
                    float w = (float)text_width(scale, line);
                    if (w <= max_w) break;
                }
                len--;
                while (len > 0 && ((unsigned char)line[len] & 0xC0) == 0x80) len--;
                line[len] = '\0';
            }
        }

        draw_text(x, y + (float)drawn * line_h, color, scale, line);
        drawn++;
    }
    return drawn;
}

/* Tarjeta emergente de canal sobre el video (estilo YouTube TV: avatar grande, nombre, @handle, subs, Suscribirse, Ir al canal) */
static void draw_channel_popup_card(void)
{
    const float cx = 602.0f;
    const float cy = 18.0f;
    const float cw = 340.0f;
    const float ch = 508.0f;
    const float mid_x = cx + cw * 0.5f;

    /* Fondo oscuro sutil en el borde derecho + tarjeta redondeada */
    draw_rounded_rectangle(cx, cy, cw, ch, 16.0f, RGBA8(22, 22, 24, 248));
    draw_rounded_outline(cx, cy, cw, ch, 16.0f, 1.5f, RGBA8(52, 52, 58, 210));

    const char *ch_name = player_channel_brief.name[0]
        ? player_channel_brief.name
        : (player_video_author[0] ? player_video_author : i18n_str(STR_YT_CHANNEL));

    /* Avatar circular grande centrado */
    const float av_r = 58.0f;
    const float av_cy = cy + 96.0f;
    if (player_author_avatar_tex) {
        float tw = (float)vita2d_texture_get_width(player_author_avatar_tex);
        float th = (float)vita2d_texture_get_height(player_author_avatar_tex);
        if (tw > 0.0f && th > 0.0f) {
            vita2d_draw_texture_scale(player_author_avatar_tex, mid_x - av_r, av_cy - av_r,
                                      (av_r * 2.0f) / tw, (av_r * 2.0f) / th);
            draw_rounded_corner_mask(mid_x - av_r, av_cy - av_r, av_r * 2.0f, av_r * 2.0f, av_r,
                                     RGBA8(22, 22, 24, 248));
        }
    } else {
        vita2d_draw_fill_circle(mid_x, av_cy, av_r, RGBA8(55, 105, 195, 255));
        char init[5];
        first_letter(ch_name, "C", init);
        float iw = (float)text_width(1.8f, init);
        draw_text(mid_x - iw * 0.5f, av_cy + 18.0f, RGBA8(255, 255, 255, 255), 1.8f, init);
    }

    /* Nombre del canal centrado */
    char short_nm[36];
    shorten_title(ch_name, short_nm, sizeof(short_nm));
    float nm_w = (float)text_width(0.88f, short_nm);
    draw_text(mid_x - nm_w * 0.5f, cy + 188.0f, RGBA8(255, 255, 255, 255), 0.88f, short_nm);

    /* Etiqueta (@handle) + suscriptores */
    char handle_disp[64];
    if (player_channel_brief.handle[0]) {
        snprintf(handle_disp, sizeof(handle_disp), "%s", player_channel_brief.handle);
    } else {
        char tmp_h[32];
        shorten_title(ch_name, tmp_h, 24);
        for (int i = 0; tmp_h[i]; i++) {
            if (tmp_h[i] == ' ') tmp_h[i] = '_';
        }
        snprintf(handle_disp, sizeof(handle_disp), "@%s", tmp_h);
    }

    char sub_line[128];
    if (player_channel_brief.subscribers[0]) {
        snprintf(sub_line, sizeof(sub_line), "%s  *  %s", handle_disp, player_channel_brief.subscribers);
    } else {
        snprintf(sub_line, sizeof(sub_line), "%s", handle_disp);
    }
    char short_sub[48];
    shorten_title(sub_line, short_sub, sizeof(short_sub));
    float sw = (float)text_width(0.54f, short_sub);
    draw_text(mid_x - sw * 0.5f, cy + 216.0f, RGBA8(165, 168, 178, 255), 0.54f, short_sub);

    /* Boton 0: Suscribirse / Suscrito */
    float bx = cx + 24.0f;
    float bw = cw - 48.0f;
    float bh = 46.0f;
    float b0_y = cy + 248.0f;
    int foc0 = (player_channel_card_btn == 0);
    draw_rounded_rectangle(bx, b0_y, bw, bh, 10.0f,
                           foc0 ? RGBA8(242, 242, 245, 255) : RGBA8(46, 46, 50, 255));
    draw_text(bx + 18.0f, b0_y + 29.0f,
              foc0 ? RGBA8(15, 15, 15, 255) : RGBA8(240, 240, 245, 255),
              0.66f, player_is_subscribed ? i18n_str(STR_PLAYER_SUBSCRIBED) : i18n_str(STR_PLAYER_SUBSCRIBE));

    /* Boton 1: Ir al canal */
    float b1_y = b0_y + 58.0f;
    int foc1 = (player_channel_card_btn == 1);
    draw_rounded_rectangle(bx, b1_y, bw, bh, 10.0f,
                           foc1 ? RGBA8(242, 242, 245, 255) : RGBA8(46, 46, 50, 255));
    draw_text(bx + 18.0f, b1_y + 29.0f,
              foc1 ? RGBA8(15, 15, 15, 255) : RGBA8(240, 240, 245, 255),
              0.66f, i18n_str(STR_PLAYER_GO_CHANNEL));

    /* Pie informativo dentro de la tarjeta */
    draw_text_with_buttons(bx + 16.0f, cy + ch - 20.0f, RGBA8(145, 148, 158, 255), 0.48f,
                           i18n_str(STR_SELECT_CLOSE));
}

/* Shorten a title until it is no wider than its card. */
static void fit_title(const char *source, char *target, unsigned int target_size,
                      float scale, float max_width)
{
    shorten_title(source, target, target_size);
    while (target_size > 8 && (float)text_width(scale, target) > max_width) {
        unsigned int length = (unsigned int)strlen(target);
        if (length < target_size) target_size = length + 1;
        shorten_title(source, target, --target_size);
    }
}

static void draw_channel_video_card(const YoutubeVideo *v, vita2d_texture *tex,
                                    float x, float y, float w, float h, int focused)
{
    if (!v) return;
    if (focused) {
        draw_rounded_outline(x - 3.0f, y - 3.0f, w + 6.0f, h + 6.0f, 11.0f, 3.0f, RGBA8(255, 255, 255, 255));
    }
    if (tex) {
        float tw = (float)vita2d_texture_get_width(tex);
        float th = (float)vita2d_texture_get_height(tex);
        vita2d_draw_texture_scale(tex, x, y,
                                  tw > 0.0f ? w / tw : 1.0f,
                                  th > 0.0f ? h / th : 1.0f);
    } else {
        draw_rounded_rectangle(x, y, w, h, 8.0f, RGBA8(32, 32, 36, 255));
        vita2d_draw_fill_circle(x + w * 0.5f, y + h * 0.5f, 18.0f, RGBA8(48, 48, 54, 255));
        draw_ui_icon(UI_ICON_PLAY, x + w * 0.5f + 1.0f, y + h * 0.5f, 16.0f, RGBA8(135, 135, 145, 255));
    }
    draw_rounded_corner_mask(x, y, w, h, 8.0f, RGBA8(15, 15, 15, 255));

    if (v->is_live) {
        float bw = 78.0f, bh = 20.0f;
        float bx = x + w - bw - 6.0f, by = y + h - bh - 6.0f;
        draw_rounded_rectangle(bx, by, bw, bh, 4.0f, RGBA8(220, 10, 35, 255));
        draw_ui_icon(UI_ICON_DIRECTO, bx + 12.0f, by + 10.0f, 14.0f, RGBA8(255, 255, 255, 255));
        draw_text(bx + 22.0f, by + 14.5f, RGBA8(255, 255, 255, 255), 0.52f, i18n_str(STR_PLAYER_LIVE_BADGE));
    } else if (v->duration > 0 && v->duration < 86400) {
        char dur[16] = {0};
        format_duration(v->duration, dur, sizeof(dur));
        float dw = (float)text_width(0.44f, dur);
        float bw = dw + 10.0f;
        draw_rounded_rectangle(x + w - bw - 6.0f, y + h - 22.0f, bw, 16.0f, 3.5f, RGBA8(0, 0, 0, 225));
        draw_text(x + w - bw - 1.0f, y + h - 10.0f, RGBA8(255, 255, 255, 255), 0.44f, dur);
    }

    char short_t[64];
    fit_title(v->title[0] ? v->title : "Video", short_t, sizeof(short_t), 0.60f, w);
    draw_text(x, y + h + 20.0f, RGBA8(255, 255, 255, 255), 0.60f, short_t);

    char sub_meta[64];
    if (v->is_live) {
        char vs[24];
        format_views(v->views, vs, sizeof(vs));
        snprintf(sub_meta, sizeof(sub_meta), "%s  *  %s", i18n_str(STR_LIVE_STREAMING), vs);
    } else if (v->views > 0 && v->published[0]) {
        char vs[24];
        format_views(v->views, vs, sizeof(vs));
        snprintf(sub_meta, sizeof(sub_meta), "%s %s  *  %s", vs, i18n_str(STR_PLAYER_VIEWS), v->published);
    } else if (v->published[0]) {
        snprintf(sub_meta, sizeof(sub_meta), "%s", v->published);
    } else if (v->views > 0) {
        char vs[24];
        format_views(v->views, vs, sizeof(vs));
        snprintf(sub_meta, sizeof(sub_meta), "%s %s", vs, i18n_str(STR_PLAYER_VIEWS));
    } else {
        snprintf(sub_meta, sizeof(sub_meta), "%s", channel_page.name[0] ? channel_page.name : "YouTube");
    }
    draw_text(x, y + h + 38.0f, RGBA8(155, 158, 168, 255), 0.48f, sub_meta);
}

static void draw_channel_post_card(const YoutubeChannelPost *p, vita2d_texture *tex,
                                   float x, float y, float w, float h, int focused)
{
    if (!p) return;
    unsigned int card_bg = RGBA8(28, 28, 32, 255);
    draw_rounded_rectangle(x, y, w, h, 12.0f, card_bg);

    if (tex) {
        float img_h = 178.0f;
        float tw = (float)vita2d_texture_get_width(tex);
        float th = (float)vita2d_texture_get_height(tex);
        vita2d_draw_texture_scale(tex, x, y,
                                  tw > 0.0f ? w / tw : 1.0f,
                                  th > 0.0f ? img_h / th : 1.0f);
        draw_rounded_corner_mask(x, y, w, img_h, 12.0f, RGBA8(15, 15, 15, 255));
        /* Cubrir borde inferior redondeado para que la transicion al bloque de texto sea limpia */
        vita2d_draw_rectangle(x, y + img_h - 10.0f, w, 12.0f, card_bg);
        if (p->image_count > 1) {
            char badge[16];
            snprintf(badge, sizeof(badge), "1/%d", p->image_count);
            draw_rounded_rectangle(x + w - 44.0f, y + 8.0f, 36.0f, 18.0f, 5.0f, RGBA8(12, 12, 16, 220));
            draw_text(x + w - 36.0f, y + 21.0f, RGBA8(255, 255, 255, 255), 0.44f, badge);
        }
    } else {
        /* Publicacion solo texto: cabecera oscura con texto amplio */
        draw_wrapped_lines(x + 14.0f, y + 32.0f, 22.0f, w - 28.0f, 0.58f,
                           RGBA8(235, 238, 245, 255), p->text[0] ? p->text : i18n_str(STR_COMMUNITY_POST), 7, 0);
    }

    if (tex) {
        draw_wrapped_lines(x + 12.0f, y + 198.0f, 18.0f, w - 24.0f, 0.50f,
                           focused ? RGBA8(255, 255, 255, 255) : RGBA8(205, 208, 215, 255),
                           p->text[0] ? p->text : i18n_str(STR_POST), 2, 0);
    }
    /* Pie de tarjeta: fecha + likes + comentarios (estilo captura Publicaciones) */
    float fy = y + h - 16.0f;
    char pub_s[24];
    shorten_title(p->published[0] ? p->published : i18n_str(STR_RECENT), pub_s, 18);
    draw_text(x + 12.0f, fy, RGBA8(150, 152, 162, 255), 0.44f, pub_s);

    float cur_x = x + 124.0f;
    draw_ui_icon(UI_ICON_CORAZON_LINEAS, cur_x, fy - 5.0f, 12.0f, RGBA8(165, 168, 178, 255));
    draw_text(cur_x + 10.0f, fy, RGBA8(165, 168, 178, 255), 0.44f, p->likes[0] ? p->likes : "0");

    if (p->comments[0]) {
        float cm_x = x + 188.0f;
        draw_ui_icon(UI_ICON_COMENTARIO_LINEAS, cm_x, fy - 5.0f, 12.0f, RGBA8(165, 168, 178, 255));
        draw_text(cm_x + 10.0f, fy, RGBA8(165, 168, 178, 255), 0.44f, p->comments);
    }

    if (focused) {
        draw_rounded_outline(x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, 13.0f, 3.0f, RGBA8(255, 255, 255, 255));
    }
}

static void draw_channel_short_card(const YoutubeVideo *v, vita2d_texture *tex,
                                    float x, float y, float w, float h, int focused)
{
    if (!v) return;
    if (focused) {
        draw_rounded_outline(x - 3.0f, y - 3.0f, w + 6.0f, h + 6.0f, 12.0f, 3.0f, RGBA8(255, 255, 255, 255));
    }
    if (tex) {
        float tw = (float)vita2d_texture_get_width(tex);
        float th = (float)vita2d_texture_get_height(tex);
        if (tw > 0.0f && th > 0.0f) {
            /* Recortar franja central 9:16 sin deformar ni dejar barras laterales */
            float target_aspect = w / h;
            float tex_aspect = tw / th;
            if (tex_aspect > target_aspect) {
                float crop_w = th * target_aspect;
                if (crop_w > tw) crop_w = tw;
                float crop_x = (tw - crop_w) * 0.5f;
                vita2d_draw_texture_part_scale(tex, x, y, crop_x, 0.0f, crop_w, th,
                                               w / crop_w, h / th);
            } else {
                float crop_h = tw / target_aspect;
                if (crop_h > th) crop_h = th;
                float crop_y = (th - crop_h) * 0.5f;
                vita2d_draw_texture_part_scale(tex, x, y, 0.0f, crop_y, tw, crop_h,
                                               w / tw, h / crop_h);
            }
        }
    } else {
        draw_rounded_rectangle(x, y, w, h, 10.0f, RGBA8(32, 32, 36, 255));
        draw_ui_icon(UI_ICON_SHORTS, x + w * 0.5f, y + h * 0.5f, 26.0f, RGBA8(120, 120, 130, 255));
    }
    draw_rounded_corner_mask(x, y, w, h, 10.0f, RGBA8(15, 15, 15, 255));

    char st[40];
    fit_title(v->title[0] ? v->title : "Short", st, sizeof(st), 0.52f, w - 4.0f);
    draw_text(x + 2.0f, y + h + 18.0f, RGBA8(245, 245, 250, 255), 0.52f, st);
    if (v->views > 0) {
        char vs[24];
        format_views(v->views, vs, sizeof(vs));
        char vl[40];
        snprintf(vl, sizeof(vl), "%s %s", vs, i18n_str(STR_PLAYER_VIEWS));
        draw_text(x + 2.0f, y + h + 34.0f, RGBA8(150, 152, 162, 255), 0.44f, vl);
    }
}

static void draw_channel_section_block(unsigned int sec_idx, float start_y, int is_focused_sec)
{
    if (sec_idx >= channel_section_count) return;
    const ChannelSection *sec = &channel_sections[sec_idx];

    const char *title = i18n_str(STR_CH_VIDEOS);
    if (sec->type == CH_SEC_LIVE) title = i18n_str(STR_CH_LIVE);
    else if (sec->type == CH_SEC_VIDEOS_TOP) title = i18n_str(STR_CH_VIDEOS);
    else if (sec->type == CH_SEC_POSTS) title = i18n_str(STR_CH_POSTS);
    else if (sec->type == CH_SEC_SHORTS) title = i18n_str(STR_CH_SHORTS);
    else if (sec->type == CH_SEC_MORE_VIDEOS) title = channel_section_titled(sec) ? i18n_str(STR_CH_MORE_VIDEOS) : "";

    float card_y = start_y;
    if (title[0] != '\0') {
        if (sec->type == CH_SEC_SHORTS) {
            vita2d_draw_rectangle(42.0f, start_y - 12.0f, 8.0f, 10.0f, RGBA8(255, 255, 255, 255));
            draw_ui_icon(UI_ICON_SHORTS, 46.0f, start_y - 7.0f, 18.0f, RGBA8(255, 0, 0, 255));
            draw_text(62.0f, start_y, RGBA8(245, 245, 250, 255), 0.72f, title);
        } else if (sec->type == CH_SEC_LIVE) {
            draw_ui_icon(UI_ICON_DIRECTO, 46.0f, start_y - 7.0f, 17.0f, RGBA8(235, 35, 50, 255));
            draw_text(62.0f, start_y, RGBA8(245, 245, 250, 255), 0.72f, title);
        } else {
            draw_text(36.0f, start_y, RGBA8(245, 245, 250, 255), 0.72f, title);
        }
        card_y = start_y + 14.0f;
    }

    float step = channel_card_step(sec);
    float width = channel_card_width(sec);
    float row_x = CHANNEL_ROW_X - floorf(channel_row_x[sec_idx] + 0.5f);
    for (unsigned int k = 0; k < sec->count; k++) {
        unsigned int idx = sec->start_idx + k;
        float cx = row_x + (float)k * step;
        if (cx >= 960.0f) break;
        if (cx + width <= 0.0f) continue;
        int foc = is_focused_sec && k == channel_focus_col;
        if (sec->type == CH_SEC_LIVE) {
            draw_channel_video_card(&channel_page.live_videos[idx], channel_live_thumbs[idx],
                                    cx, card_y, width, 154.0f, foc);
        } else if (sec->type == CH_SEC_POSTS) {
            draw_channel_post_card(&channel_page.posts[idx], channel_post_thumbs[idx],
                                   cx, card_y, width, 276.0f, foc);
        } else if (sec->type == CH_SEC_SHORTS) {
            draw_channel_short_card(&channel_page.shorts[idx], channel_short_thumbs[idx],
                                    cx, card_y, width, 244.0f, foc);
        } else {
            draw_channel_video_card(&channel_page.videos[idx], channel_video_thumbs[idx],
                                    cx, card_y, width, 154.0f, foc);
        }
    }
}

static void draw_channel_view(void)
{
    vita2d_draw_rectangle(0, 0, 960, 544, RGBA8(15, 15, 15, 255));

    const char *ch_name = channel_page.name[0]
        ? channel_page.name
        : (channel_req_name[0] ? channel_req_name : i18n_str(STR_YT_CHANNEL));

    /* whole pixels keep text sharp and the strips below without gaps */
    const float oy = -floorf(channel_scroll + 0.5f);

    if (oy > -CHANNEL_ROWS_TOP) {
        /* 1. Banner superior a pantalla completa (y=0..396) estilo YouTube TV */
        if (channel_banner_tex) {
            float bw = (float)vita2d_texture_get_width(channel_banner_tex);
            float bh = (float)vita2d_texture_get_height(channel_banner_tex);
            if (bw > 0.0f && bh > 0.0f) {
                vita2d_draw_texture_scale(channel_banner_tex, 0.0f, oy, 960.0f / bw, 396.0f / bh);
            }
        } else {
            /* Degradado azul oscuro elegante mientras carga o si el canal no tiene banner */
            draw_vertical_gradient(0.0f, oy, 960.0f, 396.0f, RGBA8(14, 38, 110, 255), RGBA8(20, 16, 30, 255));
        }
        /* Difuminado suave inferior hacia el fondo negro #0f0f0f */
        for (int i = 0; i < 4; ++i) {
            float f0 = (float)i / 4.0f, f1 = (float)(i + 1) / 4.0f;
            draw_vertical_gradient(0.0f, oy + 316.0f + 84.0f * f0, 960.0f, 21.0f,
                                   RGBA8(15, 15, 15, (unsigned char)(255.0f * f0 * f0)),
                                   RGBA8(15, 15, 15, (unsigned char)(255.0f * f1 * f1)));
        }

        /* Tarjeta flotante oscura a la izquierda (igual a las capturas de YouTube TV) */
        const float hx = 36.0f;
        const float hy = oy + 152.0f;
        const float hw = 472.0f;
        const float hh = 224.0f;
        draw_rounded_rectangle(hx, hy, hw, hh, 8.0f, RGBA8(18, 18, 20, 246));

        /* Avatar circular del canal dentro de la tarjeta */
        vita2d_texture *av_tex = channel_avatar_tex ? channel_avatar_tex : player_author_avatar_tex;
        float av_x = hx + 20.0f, av_y = hy + 18.0f, av_d = 44.0f;
        if (av_tex) {
            float tw = (float)vita2d_texture_get_width(av_tex);
            float th = (float)vita2d_texture_get_height(av_tex);
            if (tw > 0.0f && th > 0.0f) {
                vita2d_draw_texture_scale(av_tex, av_x, av_y, av_d / tw, av_d / th);
                draw_rounded_corner_mask(av_x, av_y, av_d, av_d, av_d * 0.5f, RGBA8(18, 18, 20, 246));
            }
        } else {
            vita2d_draw_fill_circle(av_x + 22.0f, av_y + 22.0f, 22.0f, RGBA8(55, 105, 195, 255));
            char ci[5];
            first_letter(ch_name, "C", ci);
            draw_text(av_x + 15.0f, av_y + 29.0f, RGBA8(255, 255, 255, 255), 0.80f, ci);
        }

        char sh_nm[34];
        shorten_title(ch_name, sh_nm, sizeof(sh_nm));
        draw_text(av_x + 56.0f, av_y + 20.0f, RGBA8(255, 255, 255, 255), 0.84f, sh_nm);

        char hline[128];
        if (channel_page.handle[0] && channel_page.subscribers[0]) {
            snprintf(hline, sizeof(hline), "%s  *  %s", channel_page.handle, channel_page.subscribers);
        } else if (channel_page.handle[0]) {
            snprintf(hline, sizeof(hline), "%s", channel_page.handle);
        } else if (channel_page.subscribers[0]) {
            snprintf(hline, sizeof(hline), "%s", channel_page.subscribers);
        } else {
            snprintf(hline, sizeof(hline), i18n_str(STR_OFFICIAL_CHANNEL));
        }
        char sh_hl[48];
        shorten_title(hline, sh_hl, sizeof(sh_hl));
        draw_text(av_x + 56.0f, av_y + 40.0f, RGBA8(165, 168, 178, 255), 0.50f, sh_hl);

        /* Descripcion del canal (hasta 3 lineas + ...mas) */
        const char *desc_txt = channel_page.description[0]
            ? channel_page.description
            : (channel_worker_state == 1 ? i18n_str(STR_CH_FETCHING) : i18n_str(STR_CH_NO_DESC));
        draw_wrapped_lines(hx + 20.0f, hy + 90.0f, 20.0f, hw - 40.0f, 0.54f,
                           RGBA8(225, 228, 235, 255), desc_txt, 3, 1);

        /* Botones de accion: [Mirar en vivo / Reproducir] y [Suscribirse] */
        float btn_y = hy + hh - 56.0f;
        float b0_x = hx + 20.0f, b0_w = 172.0f, btn_h = 38.0f;
        int foc0 = (channel_focus_sec == 0 && channel_focus_col == 0);
        draw_rounded_rectangle(b0_x, btn_y, b0_w, btn_h, 19.0f,
                               foc0 ? RGBA8(245, 245, 248, 255) : RGBA8(46, 46, 50, 255));
        unsigned int b0_fg = foc0 ? RGBA8(15, 15, 15, 255) : RGBA8(240, 240, 245, 255);
        if (channel_page.live_count > 0) {
            draw_ui_icon(UI_ICON_DIRECTO, b0_x + 24.0f, btn_y + 19.0f, 16.0f, b0_fg);
            draw_text(b0_x + 40.0f, btn_y + 24.5f, b0_fg, 0.56f, i18n_str(STR_CH_LIVE));
        } else {
            draw_ui_icon(UI_ICON_PLAY, b0_x + 26.0f, btn_y + 19.0f, 14.0f, b0_fg);
            draw_text(b0_x + 42.0f, btn_y + 24.5f, b0_fg, 0.56f, i18n_str(STR_PLAYER_PLAY));
        }

        float b1_x = b0_x + b0_w + 14.0f, b1_w = 148.0f;
        int foc1 = (channel_focus_sec == 0 && channel_focus_col == 1);
        draw_rounded_rectangle(b1_x, btn_y, b1_w, btn_h, 19.0f,
                               foc1 ? RGBA8(245, 245, 248, 255) : RGBA8(46, 46, 50, 255));
        unsigned int b1_fg = foc1 ? RGBA8(15, 15, 15, 255) : RGBA8(240, 240, 245, 255);
        const char *csub = channel_is_subscribed ? i18n_str(STR_PLAYER_SUBSCRIBED) : i18n_str(STR_PLAYER_SUBSCRIBE);
        float csub_w = (float)text_width(0.54f, csub);
        draw_text(b1_x + (b1_w - csub_w) * 0.5f, btn_y + 24.5f, b1_fg, 0.54f, csub);

        if (channel_section_count > 1) {
            /* the rows follow below */
        } else if (channel_worker_state == 1) {
            draw_loading_spinner(735.0f, 256.0f, 24.0f, 5.5f, i18n_str(STR_CH_LOADING));
        } else if (channel_worker_state == -1) {
            draw_text(36.0f, 445.0f, RGBA8(245, 110, 110, 255), 0.68f,
                      i18n_str(STR_CH_FAILED));
        }
    }

    for (unsigned int i = 1; i < channel_section_count; ++i) {
        float top = channel_section_top(i) + oy;
        if (top - 22.0f >= CHANNEL_VIEW_BOTTOM) break;
        if (top + channel_section_height(i) <= CHANNEL_TOP_BAR_H) continue;
        draw_channel_section_block(i, top, i == channel_focus_sec);
    }

    /* Top bar: search, and the channel once its card has scrolled away */
    float bar = (channel_scroll - 120.0f) / 60.0f;
    if (bar > 1.0f) bar = 1.0f;
    if (bar > 0.0f) {
        vita2d_draw_rectangle(0, 0, 960, CHANNEL_TOP_BAR_H, RGBA8(15, 15, 15, (int)(bar * 255.0f)));
    }
    draw_rounded_rectangle(46.0f, 9.0f, 232.0f, 34.0f, 17.0f, RGBA8(42, 42, 46, 225));
    draw_ui_icon(UI_ICON_BUSCAR, 66.0f, 26.0f, 14.0f, RGBA8(225, 225, 230, 255));
    draw_text(82.0f, 32.0f, RGBA8(225, 225, 230, 255), 0.64f, i18n_str(STR_SEARCH_PLACEHOLDER));
    if (bar >= 1.0f) {
        char top_ch[32];
        shorten_title(ch_name, top_ch, sizeof(top_ch));
        float tcw = (float)text_width(0.58f, top_ch);
        draw_text(924.0f - tcw, 34.0f, RGBA8(230, 232, 240, 255), 0.58f, top_ch);
        vita2d_texture *av_tex = channel_avatar_tex ? channel_avatar_tex : player_author_avatar_tex;
        if (av_tex) {
            float tw = (float)vita2d_texture_get_width(av_tex);
            float th = (float)vita2d_texture_get_height(av_tex);
            float ax = 924.0f - tcw - 32.0f;
            if (tw > 0.0f && th > 0.0f && ax > 300.0f) {
                vita2d_draw_texture_scale(av_tex, ax, 16.0f, 24.0f / tw, 24.0f / th);
                draw_rounded_corner_mask(ax, 16.0f, 24.0f, 24.0f, 12.0f, RGBA8(15, 15, 15, 255));
            }
        }
    }

    /* Barra inferior de controles (cubriendo la base limpiamente) */
    vita2d_draw_rectangle(0, CHANNEL_VIEW_BOTTOM, 960, 30, RGBA8(15, 15, 15, 255));
    draw_text_with_buttons(36.0f, 534.0f, RGBA8(140, 142, 152, 255), 0.48f,
                           i18n_str(STR_CH_FOOTER_HINT));

    /* Modal lector completo de Publicacion de Comunidad */
    if (channel_post_modal_idx >= 0 && (unsigned int)channel_post_modal_idx < channel_page.post_count) {
        const YoutubeChannelPost *p = &channel_page.posts[channel_post_modal_idx];
        vita2d_texture *ptex = channel_post_thumbs[channel_post_modal_idx];
        vita2d_draw_rectangle(0, 0, 960, 544, RGBA8(0, 0, 0, 175));
        float mx = 74.0f, my = 48.0f, mw = 812.0f, mh = 446.0f;
        draw_rounded_rectangle(mx, my, mw, mh, 14.0f, RGBA8(22, 22, 26, 252));
        draw_rounded_outline(mx, my, mw, mh, 14.0f, 2.0f, RGBA8(68, 68, 78, 255));

        draw_text(mx + 22.0f, my + 34.0f, RGBA8(255, 255, 255, 255), 0.72f, ch_name);
        draw_text(mx + 22.0f, my + 54.0f, RGBA8(155, 158, 168, 255), 0.48f,
                  p->published[0] ? p->published : i18n_str(STR_POST));

        float text_x = mx + 22.0f;
        float text_w = mw - 44.0f;
        if (ptex) {
            float iw = 340.0f, ih = 320.0f;
            float tw = (float)vita2d_texture_get_width(ptex);
            float th = (float)vita2d_texture_get_height(ptex);
            vita2d_draw_texture_scale(ptex, mx + 22.0f, my + 72.0f,
                                      tw > 0.0f ? iw / tw : 1.0f,
                                      th > 0.0f ? ih / th : 1.0f);
            draw_rounded_corner_mask(mx + 22.0f, my + 72.0f, iw, ih, 10.0f, RGBA8(22, 22, 26, 252));
            text_x = mx + 382.0f;
            text_w = mw - 404.0f;
        }
        draw_wrapped_lines(text_x, my + 90.0f, 22.0f, text_w, 0.56f,
                           RGBA8(240, 242, 248, 255), p->text[0] ? p->text : i18n_str(STR_NO_TEXT), 13, 0);

        float fy = my + mh - 20.0f;
        draw_ui_icon(UI_ICON_CORAZON_LINEAS, mx + 28.0f, fy - 5.0f, 14.0f, RGBA8(200, 204, 212, 255));
        draw_text(mx + 42.0f, fy, RGBA8(200, 204, 212, 255), 0.50f, p->likes[0] ? p->likes : "0");
        if (p->comments[0]) {
            draw_ui_icon(UI_ICON_COMENTARIO_LINEAS, mx + 122.0f, fy - 5.0f, 14.0f, RGBA8(200, 204, 212, 255));
            draw_text(mx + 136.0f, fy, RGBA8(200, 204, 212, 255), 0.50f, p->comments);
        }
        draw_hint_right(mx + mw - 16.0f, fy, RGBA8(190, 194, 204, 255), 0.52f, i18n_str(STR_CLOSE_BTN));
    }

    /* Modal de descripcion completa del canal */
    if (channel_desc_modal) {
        vita2d_draw_rectangle(0, 0, 960, 544, RGBA8(0, 0, 0, 175));
        float mx = 120.0f, my = 80.0f, mw = 720.0f, mh = 380.0f;
        draw_rounded_rectangle(mx, my, mw, mh, 14.0f, RGBA8(22, 22, 26, 252));
        draw_rounded_outline(mx, my, mw, mh, 14.0f, 2.0f, RGBA8(68, 68, 78, 255));
        draw_text(mx + 24.0f, my + 38.0f, RGBA8(255, 255, 255, 255), 0.80f, ch_name);
        draw_wrapped_lines(mx + 24.0f, my + 74.0f, 22.0f, mw - 48.0f, 0.56f,
                           RGBA8(230, 232, 240, 255), channel_page.description, 12, 0);
        draw_hint_right(mx + mw - 16.0f, my + mh - 20.0f, RGBA8(190, 194, 204, 255), 0.52f, i18n_str(STR_CLOSE_BTN));
    }
}

static void draw_player_subtitles(int show_osd, float bar_y)
{
    if (player_sub_active_idx < 0 || !player_sub_cues || player_sub_cue_count == 0) {
        return;
    }

    uint64_t cur_ms = video_player_get_current_time();

    /* Busqueda binaria del ultimo cue cuyo start_ms <= cur_ms */
    int lo = 0;
    int hi = (int)player_sub_cue_count - 1;
    int cand = -1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if ((uint64_t)player_sub_cues[mid].start_ms <= cur_ms) {
            cand = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    if (cand < 0) return;

    /* Revisar hacia atras unos pocos cues por si hay solapamiento menor */
    const YoutubeSubtitleCue *active = NULL;
    for (int i = cand; i >= 0 && i >= cand - 4; i--) {
        if ((uint64_t)player_sub_cues[i].start_ms <= cur_ms &&
            cur_ms <= (uint64_t)player_sub_cues[i].end_ms) {
            active = &player_sub_cues[i];
            break;
        }
    }
    if (!active || !active->text[0]) return;

    const float scale = 0.72f;
    const float max_w = show_osd ? 620.0f : 800.0f;
    char lines[3][192];
    int line_count = 0;

    const char *p = active->text;
    while (*p && line_count < 3) {
        while (*p == ' ') p++;
        if (!*p) break;

        char cur[192];
        cur[0] = '\0';
        size_t clen = 0;

        while (*p) {
            if (*p == '\n') {
                p++;
                break;
            }
            const char *wstart = p;
            while (*p && *p != ' ' && *p != '\n') p++;
            size_t wlen = (size_t)(p - wstart);

            char probe[192];
            size_t plen = 0;
            if (clen > 0) {
                memcpy(probe, cur, clen);
                probe[clen] = ' ';
                plen = clen + 1;
            }
            if (plen + wlen >= sizeof(probe)) {
                wlen = sizeof(probe) - 1 - plen;
            }
            if (wlen > 0) {
                memcpy(probe + plen, wstart, wlen);
                plen += wlen;
            }
            probe[plen] = '\0';

            float tw = (float)text_width(scale, probe);
            if (tw > max_w && clen > 0) {
                p = wstart;
                break;
            }
            memcpy(cur, probe, plen + 1);
            clen = plen;
            while (*p == ' ') p++;
            if (*p == '\n') {
                p++;
                break;
            }
        }

        if (clen > 0) {
            snprintf(lines[line_count], sizeof(lines[line_count]), "%s", cur);
            line_count++;
        }
    }

    if (line_count == 0) return;

    float max_line_w = 0.0f;
    float line_ws[3] = {0};
    for (int i = 0; i < line_count; i++) {
        line_ws[i] = (float)text_width(scale, lines[i]);
        if (line_ws[i] > max_line_w) max_line_w = line_ws[i];
    }

    float pad_x = 16.0f;
    float pad_y = 8.0f;
    float line_h = 24.0f;
    float box_w = max_line_w + pad_x * 2.0f;
    if (box_w > 880.0f) box_w = 880.0f;
    float box_h = (float)line_count * line_h + pad_y * 2.0f - 4.0f;
    float bottom_y = show_osd ? bar_y - 38.0f : 518.0f;
    float middle = show_osd ? PCTL_X + PCTL_W * 0.5f : 480.0f;
    float box_x = middle - box_w * 0.5f;
    float box_y = bottom_y - box_h;

    draw_rounded_rectangle(box_x, box_y, box_w, box_h, 8.0f, RGBA8(8, 8, 10, 205));
    for (int i = 0; i < line_count; i++) {
        float tx = middle - line_ws[i] * 0.5f;
        float ty = box_y + pad_y + 16.0f + (float)i * line_h;
        draw_text(tx + 1.0f, ty + 1.0f, RGBA8(0, 0, 0, 220), scale, lines[i]);
        draw_text(tx, ty, RGBA8(255, 255, 255, 255), scale, lines[i]);
    }
}

static void draw_player_screen(void)
{
    /* 1. Dibujar el video en pantalla completa (960 x 544) */
    video_player_draw(0, 0, 960, 544);

    VideoPlayerStatus st = video_player_get_status();
    uint64_t cur_sec = video_player_get_current_time() / 1000;
    unsigned int cur_m = (unsigned int)(cur_sec / 60);
    unsigned int cur_s = (unsigned int)(cur_sec % 60);

    uint64_t dur_ms = video_player_get_duration();
    unsigned int total_sec = (player_video_duration > 0) ? player_video_duration : ((dur_ms > 0) ? (unsigned int)(dur_ms / 1000) : 0);
    unsigned int total_m = total_sec / 60;
    unsigned int total_s = total_sec % 60;

    float progress = (total_sec > 0) ? ((float)cur_sec / (float)total_sec) : 0.0f;
    if (progress > 1.0f) progress = 1.0f;
    int scrubbing = player_scrub >= 0.0f;
    if (scrubbing) progress = player_scrub;

    int has_error = (player_error_msg[0] != '\0' || st == VPLAYER_ERROR);
    int is_rebuffering = (!has_error && video_player_is_rebuffering());
    const char *notice_txt = video_player_get_notice();

    /* pausing does not keep the controls up, so a still can be captured */
    int show_osd = has_error || player_overlay_visible();
    float middle = show_osd && !has_error ? PCTL_X + PCTL_W * 0.5f : 480.0f;
    PlayerRect r[PLAYER_BTN_COUNT];
    float bar_y = player_layout(r);

    /* Animacion circular de carga o rebuffering centrada sobre el video */
    if (!has_error) {
        float spin_y = show_osd ? 185.0f : 262.0f;
        if (player_state == 1) {
            char q_msg[96];
            snprintf(q_msg, sizeof(q_msg), "%s %s...", i18n_str(STR_PLAYER_LOADING_STREAM), youtube_quality_label());
            draw_loading_spinner(middle, spin_y, 26.0f, 6.0f, q_msg);
        } else if (st == VPLAYER_BUFFERING) {
            char buf_info[96];
            snprintf(buf_info, sizeof(buf_info), "%s (%u KB)",
                     i18n_str(STR_PLAYER_LOADING_BUFFER),
                     video_player_get_buffered_bytes() / 1024);
            draw_loading_spinner(middle, spin_y, 26.0f, 6.0f, buf_info);
        } else if (st == VPLAYER_PLAYING && !video_player_has_frame()) {
            draw_loading_spinner(middle, spin_y, 26.0f, 6.0f, i18n_str(STR_PLAYER_STARTING));
        } else if (is_rebuffering) {
            draw_loading_spinner(middle, spin_y, 26.0f, 6.0f, i18n_str(STR_PLAYER_LOADING_BUFFER));
        }

        if (notice_txt && notice_txt[0]) {
            float nw = (float)text_width(0.56f, notice_txt) + 36.0f;
            float nx = middle - nw * 0.5f;
            draw_rounded_rectangle(nx, 76.0f, nw, 34.0f, 17.0f, RGBA8(20, 20, 22, 230));
            draw_rounded_outline(nx, 76.0f, nw, 34.0f, 17.0f, 1.5f, RGBA8(90, 90, 100, 255));
            draw_text(nx + 18.0f, 99.0f, RGBA8(245, 245, 250, 255), 0.56f, notice_txt);
        }
    }

    if (!has_error && !player_show_channel_card && !player_show_desc && !player_show_comments) {
        draw_player_subtitles(show_osd, bar_y);
    }

    if (player_show_channel_card && !has_error) {
        draw_channel_popup_card();
        return;
    }

    if (!show_osd) return;

    /* 2. Light shading (30 %) behind the title and the controls */
    draw_vertical_gradient(0.0f, 0.0f, 960.0f, 90.0f, RGBA8(5, 5, 5, 77), RGBA8(5, 5, 5, 0));

    if (!has_error) {
        float left = youtube_left_handed() ? 0.0f : PLIST_W;
        int shade = (int)bar_y - 34;
        draw_vertical_gradient(left, (float)(shade - 80), 960.0f - PLIST_W, 80.0f,
                               RGBA8(10, 10, 10, 0), RGBA8(10, 10, 10, 77));
        vita2d_draw_rectangle(left, shade, 960 - PLIST_W, 544 - shade, RGBA8(10, 10, 10, 77));
        vita2d_draw_rectangle(PLIST_LEFT, 0, PLIST_W, 544, RGBA8(10, 10, 10, 77));
    }

    /* 3. Metadatos del Video (Esquina Superior Izquierda) */
    char osd_title[160];
    text_fit(0.85f, player_video_title[0] ? player_video_title : i18n_str(STR_PLAYING_VIDEO),
             has_error ? 892.0f : PCTL_W, osd_title, sizeof(osd_title));
    float title_x = has_error ? 34.0f : PCTL_X;
    draw_text(title_x, 38.0f, RGBA8(255, 255, 255, 255), 0.85f, osd_title);

    char views_str[32];
    format_views(player_video_views, views_str, sizeof(views_str));
    char meta_str[160];
    if (player_video_is_live) {
        snprintf(meta_str, sizeof(meta_str), "%s  *  %s %s  *  %s",
                 player_video_author[0] ? player_video_author : "VitaTube", views_str,
                 i18n_str(STR_PLAYER_VIEWERS), i18n_str(STR_PLAYER_LIVE_WORD));
    } else if (player_video_published[0] != '\0') {
        snprintf(meta_str, sizeof(meta_str), "%s  *  %s %s  *  %s",
                 player_video_author[0] ? player_video_author : "VitaTube",
                 views_str, i18n_str(STR_PLAYER_VIEWS), player_video_published);
    } else {
        snprintf(meta_str, sizeof(meta_str), "%s  *  %s %s",
                 player_video_author[0] ? player_video_author : "VitaTube", views_str,
                 i18n_str(STR_PLAYER_VIEWS));
    }
    draw_text(title_x, 66.0f, RGBA8(170, 170, 170, 255), 0.54f, meta_str);

    if (has_error) {
        const char *err_desc = player_error_msg[0]
            ? player_error_msg
            : (video_player_get_error()[0] ? video_player_get_error() : i18n_str(STR_ERR_PLAYBACK));
        float ex = 150.0f, ey = 120.0f, ew = 660.0f, eh = 175.0f;
        draw_rounded_rectangle(ex, ey, ew, eh, 14.0f, RGBA8(20, 20, 24, 248));
        draw_rounded_outline(ex, ey, ew, eh, 14.0f, 2.0f, RGBA8(220, 45, 55, 255));

        vita2d_draw_fill_circle(ex + 44.0f, ey + 44.0f, 18.0f, RGBA8(220, 35, 45, 255));
        vita2d_draw_rectangle(ex + 42.0f, ey + 32.0f, 4.0f, 14.0f, RGBA8(255, 255, 255, 255));
        vita2d_draw_rectangle(ex + 42.0f, ey + 49.0f, 4.0f, 4.0f, RGBA8(255, 255, 255, 255));

        draw_text(ex + 76.0f, ey + 42.0f, RGBA8(255, 255, 255, 255), 0.80f,
                  player_video_is_live ? i18n_str(STR_PLAYER_ERR_LIVE) : i18n_str(STR_PLAYER_ERR_VIDEO));
        draw_text(ex + 76.0f, ey + 74.0f, RGBA8(205, 208, 218, 255), 0.54f, err_desc);

        char retry_btn[48], back_btn[48];
        snprintf(retry_btn, sizeof(retry_btn), "[X] %s", i18n_str(STR_PLAYER_RETRY));
        snprintf(back_btn, sizeof(back_btn), "[O] %s", i18n_str(STR_PLAYER_BACK));
        draw_rounded_rectangle(222.0f, 236.0f, 250.0f, 42.0f, 10.0f, RGBA8(245, 245, 245, 255));
        draw_text_with_buttons(246.0f, 263.0f, RGBA8(15, 15, 15, 255), 0.58f, retry_btn);

        draw_rounded_rectangle(488.0f, 236.0f, 250.0f, 42.0f, 10.0f, RGBA8(42, 42, 46, 255));
        draw_text_with_buttons(554.0f, 263.0f, RGBA8(240, 240, 245, 255), 0.58f, back_btn);
        return;
    }

    /* 4. Barra de Tiempo y Progreso */
    char cur_time_str[32], total_time_str[32];
    snprintf(cur_time_str, sizeof(cur_time_str), "%u:%02u", cur_m, cur_s);
    if (player_video_is_live) {
        snprintf(total_time_str, sizeof(total_time_str), "%s", i18n_str(STR_PLAYER_LIVE_BADGE));
    } else {
        snprintf(total_time_str, sizeof(total_time_str), "%u:%02u", total_m, total_s);
    }

    draw_text(PCTL_X, bar_y - 12.0f, RGBA8(235, 235, 235, 255), 0.56f, cur_time_str);
    float total_w = text_width(0.56f, total_time_str);
    draw_text(PCTL_X + PCTL_W - total_w, bar_y - 12.0f, RGBA8(235, 235, 235, 255), 0.56f, total_time_str);

    float bar_x = PCTL_X;
    float bar_w = PCTL_W;
    int bar_focused = scrubbing || player_focus_section == PLAYER_FOCUS_SEEKBAR;
    float bar_h = bar_focused ? 12.0f : 10.0f;

    /* Pista base */
    draw_rounded_rectangle(bar_x, bar_y, bar_w, bar_h, bar_h * 0.5f, RGBA8(75, 75, 75, 200));

    /* Progreso actual y cabezal */
    float fill_w = bar_w * progress;
    float head_x = bar_x + fill_w, head_y = bar_y + bar_h * 0.5f;
    if (progress > 0.0f) {
        draw_rounded_rectangle(bar_x, bar_y, fill_w, bar_h, bar_h * 0.5f, RGBA8(255, 255, 255, 255));
    }
    vita2d_draw_fill_circle(head_x, head_y, bar_focused ? 13.0f : 9.0f, RGBA8(255, 255, 255, 255));
    if (bar_focused) {
        vita2d_draw_fill_circle(head_x, head_y, 5.0f, RGBA8(220, 20, 30, 255));
    }

    if (scrubbing) {
        /* the time under the finger, high enough not to be hidden by it */
        unsigned int at = (unsigned int)(progress * (float)total_sec);
        char at_str[32];
        if (at >= 3600) {
            snprintf(at_str, sizeof(at_str), "%u:%02u:%02u", at / 3600, at / 60 % 60, at % 60);
        } else {
            snprintf(at_str, sizeof(at_str), "%u:%02u", at / 60, at % 60);
        }
        float tw = (float)text_width(1.0f, at_str);
        float w = tw + 40.0f;
        float x = head_x - w * 0.5f;
        if (x < 8.0f) x = 8.0f;
        if (x > 952.0f - w) x = 952.0f - w;
        draw_rounded_rectangle(x, bar_y - 104.0f, w, 50.0f, 14.0f, RGBA8(15, 15, 18, 240));
        draw_text(x + 20.0f, bar_y - 68.0f, RGBA8(255, 255, 255, 255), 1.0f, at_str);
        vita2d_draw_rectangle(head_x - 1.5f, bar_y - 54.0f, 3.0f, 44.0f, RGBA8(255, 255, 255, 220));
    }

    /* 5. Control buttons */
    for (int i = 0; i < PLAYER_BTN_COUNT; ++i) {
        int focused = player_focus_section == PLAYER_FOCUS_CONTROLS && player_focus_btn == i;
        float cx = r[i].x + r[i].w * 0.5f;
        float cy = r[i].y + r[i].h * 0.5f;
        float radius = r[i].w * 0.5f;
        unsigned int back = focused ? RGBA8(255, 255, 255, 255) : RGBA8(48, 48, 48, 240);
        unsigned int front = focused ? RGBA8(15, 15, 15, 255) : RGBA8(245, 245, 245, 255);
        unsigned int liked = RGBA8(255, 60, 80, 255);

        if (i == PLAYER_BTN_AVATAR) {
            float tw = player_author_avatar_tex ? (float)vita2d_texture_get_width(player_author_avatar_tex) : 0.0f;
            float th = player_author_avatar_tex ? (float)vita2d_texture_get_height(player_author_avatar_tex) : 0.0f;
            if (tw > 0.0f && th > 0.0f) {
                vita2d_draw_texture_scale(player_author_avatar_tex, cx - radius, cy - radius,
                                          (radius * 2.0f) / tw, (radius * 2.0f) / th);
                draw_rounded_corner_mask(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f,
                                         radius, RGBA8(10, 10, 10, 77));
            } else {
                vita2d_draw_fill_circle(cx, cy, radius, RGBA8(210, 85, 20, 255));
                char initial[5];
                first_letter(player_video_author, "Y", initial);
                draw_text(cx - (float)text_width(0.9f, initial) * 0.5f, cy + 10.0f,
                          RGBA8(255, 255, 255, 255), 0.9f, initial);
            }
            if (focused) {
                draw_rounded_outline(cx - radius - 3.0f, cy - radius - 3.0f, radius * 2.0f + 6.0f,
                                     radius * 2.0f + 6.0f, radius + 3.0f, 3.0f, RGBA8(255, 255, 255, 255));
            }
            continue;
        }
        if (i == PLAYER_BTN_DESC || i == PLAYER_BTN_SUBS) {
            const char *label = i18n_str(i == PLAYER_BTN_DESC ? STR_PLAYER_DESC
                : (player_is_subscribed ? STR_PLAYER_SUBSCRIBED : STR_PLAYER_SUBSCRIBE));
            if (i == PLAYER_BTN_SUBS && player_is_subscribed && !focused) front = RGBA8(160, 160, 160, 255);
            draw_rounded_rectangle(r[i].x, cy - 25.0f, r[i].w, 50.0f, 25.0f, back);
            draw_text(cx - (float)text_width(0.62f, label) * 0.5f, cy + 8.0f, front, 0.62f, label);
            continue;
        }

        vita2d_draw_fill_circle(cx, cy, radius, back);
        switch (i) {
            case PLAYER_BTN_PREV:
                draw_ui_icon(UI_ICON_ATRAS, cx, cy, 28.0f, front);
                break;
            case PLAYER_BTN_PLAY:
                if (st == VPLAYER_PAUSED || !video_player_has_frame()) {
                    draw_ui_icon(UI_ICON_PLAY, cx + 2.0f, cy, 32.0f, front);
                } else {
                    draw_ui_icon(UI_ICON_PAUSA, cx, cy, 30.0f, front);
                }
                break;
            case PLAYER_BTN_NEXT:
                draw_ui_icon(UI_ICON_SIGUIENTE, cx, cy, 28.0f, front);
                break;
            case PLAYER_BTN_LIKE:
                draw_ui_icon(player_like_state == 1 ? UI_ICON_ME_GUSTA : UI_ICON_ME_GUSTA_LINEAS,
                             cx, cy, 30.0f, player_like_state == 1 ? liked : front);
                break;
            case PLAYER_BTN_DISLIKE:
                draw_ui_icon(player_like_state == -1 ? UI_ICON_NO_ME_GUSTA : UI_ICON_NO_ME_GUSTA_LINEAS,
                             cx, cy, 30.0f, player_like_state == -1 ? liked : front);
                break;
            case PLAYER_BTN_COMMENTS:
                draw_ui_icon((player_show_comments || focused) ? UI_ICON_COMENTARIO : UI_ICON_COMENTARIO_LINEAS,
                             cx, cy, 30.0f, front);
                break;
            case PLAYER_BTN_SAVE:
                draw_ui_icon(player_is_saved ? UI_ICON_GUARDAR : UI_ICON_GUARDAR_LINEAS,
                             cx, cy, 28.0f, player_is_saved ? liked : front);
                break;
            case PLAYER_BTN_SETTINGS:
                draw_ui_icon((player_show_settings || focused) ? UI_ICON_CONFIGURACIONES : UI_ICON_CONFIGURACIONES_LINEAS,
                             cx, cy, 30.0f, front);
                break;
            default:
                break;
        }
    }

    /* 6. Suggested videos, a column on the left */
    float rel_w = PLIST_CARD_W;
    float rel_h = PLIST_CARD_H;
    float cx = PLIST_LEFT + 16.0f;
    player_carousel_scroll += (player_list_target - player_carousel_scroll) * 0.35f;

    for (unsigned int c = 0; c < player_related_count; ++c) {
        float rel_y = 10.0f + (float)c * PLIST_PITCH - player_carousel_scroll;
        if (rel_y + rel_h < 0.0f || rel_y > 544.0f) continue;

        int is_card_focused = (player_focus_section == PLAYER_FOCUS_CAROUSEL &&
                               player_carousel_idx == c);

        if (is_card_focused) {
            draw_rounded_outline(cx - 3.0f, rel_y - 3.0f, rel_w + 6.0f, rel_h + 6.0f, 10.0f, 2.5f,
                                 RGBA8(255, 255, 255, 255));
        }

        const YoutubeVideo *v = &player_related_videos[c];
        vita2d_texture *t = (c < RELATED_MAX && related_loaded_version == related_version)
            ? related_tex[c] : NULL;
        if (!t) t = find_history_card_texture(ONLINE_VIDEO_CAPACITY, v);
        if (t) {
            float tw = (float)vita2d_texture_get_width(t);
            float th = (float)vita2d_texture_get_height(t);
            vita2d_draw_texture_scale(t, cx, rel_y,
                                      tw > 0.0f ? rel_w / tw : 1.0f,
                                      th > 0.0f ? rel_h / th : 1.0f);
        } else {
            draw_rounded_rectangle(cx, rel_y, rel_w, rel_h, 8.0f, RGBA8(32, 32, 32, 255));
            vita2d_draw_fill_circle(cx + rel_w * 0.5f, rel_y + rel_h * 0.5f, 14.0f, RGBA8(48, 48, 48, 255));
        }

        draw_rounded_corner_mask(cx, rel_y, rel_w, rel_h, 8.0f, RGBA8(10, 10, 10, 90));
        if (v->is_live) {
            float bw = 70.0f, b_h = 18.0f;
            float bx = cx + rel_w - bw - 4.0f, b_y = rel_y + rel_h - b_h - 4.0f;
            draw_rounded_rectangle(bx, b_y, bw, b_h, 3.5f, RGBA8(220, 10, 35, 255));
            draw_ui_icon(UI_ICON_DIRECTO, bx + 11.0f, b_y + 9.0f, 13.0f, RGBA8(255, 255, 255, 255));
            draw_text(bx + 20.0f, b_y + 13.0f, RGBA8(255, 255, 255, 255), 0.45f, i18n_str(STR_PLAYER_LIVE_BADGE));
        } else if (v->duration > 0 && v->duration < 86400) {
            char dur[16] = {0};
            format_duration(v->duration, dur, sizeof(dur));
            float tw = (float)text_width(0.44f, dur);
            float bw = tw + 10.0f;
            float b_h = 16.0f;
            float bx = cx + rel_w - bw - 4.0f, b_y = rel_y + rel_h - b_h - 4.0f;
            draw_rounded_rectangle(bx, b_y, bw, b_h, 3.5f, RGBA8(0, 0, 0, 220));
            draw_text(bx + 5.0f, b_y + 12.0f, RGBA8(255, 255, 255, 255), 0.44f, dur);
        }
    }

    /* Modal emergente de descripcion */
    if (player_show_desc) {
        draw_rounded_rectangle(140.0f, 100.0f, 680.0f, 220.0f, 14.0f, RGBA8(18, 18, 18, 248));
        draw_rounded_outline(140.0f, 100.0f, 680.0f, 220.0f, 14.0f, 2.0f, RGBA8(60, 60, 60, 255));
        draw_text(165.0f, 135.0f, RGBA8(255, 255, 255, 255), 0.80f, i18n_str(STR_PLAYER_VIDEO_INFO));
        char sh_title[60];
        shorten_title(player_video_title, sh_title, sizeof(sh_title));
        draw_text(165.0f, 172.0f, RGBA8(240, 240, 240, 255), 0.68f, sh_title);
        if (player_author_avatar_tex) {
            float tw = (float)vita2d_texture_get_width(player_author_avatar_tex);
            float th = (float)vita2d_texture_get_height(player_author_avatar_tex);
            if (tw > 0.0f && th > 0.0f) {
                vita2d_draw_texture_scale(player_author_avatar_tex, 165.0f, 186.0f, 28.0f / tw, 28.0f / th);
                draw_rounded_corner_mask(165.0f, 186.0f, 28.0f, 28.0f, 14.0f, RGBA8(18, 18, 18, 248));
            }
            draw_text(201.0f, 206.0f, RGBA8(220, 220, 225, 255), 0.60f,
                      player_video_author[0] ? player_video_author : i18n_str(STR_YT_CHANNEL));
        } else {
            draw_text(165.0f, 202.0f, RGBA8(180, 180, 180, 255), 0.58f, player_video_author);
        }
        draw_text(165.0f, 236.0f, RGBA8(140, 140, 140, 255), 0.54f, meta_str);
        draw_text_with_buttons(165.0f, 286.0f, RGBA8(200, 200, 200, 255), 0.50f, i18n_str(STR_PLAYER_CLOSE_HINT));
    }

    /* Modal emergente de Comentarios del video */
    if (player_show_comments) {
        float px = 140.0f, py = 46.0f, pw = 680.0f, ph = 310.0f;
        draw_rounded_rectangle(px, py, pw, ph, 14.0f, RGBA8(18, 18, 22, 250));
        draw_rounded_outline(px, py, pw, ph, 14.0f, 2.0f, RGBA8(65, 65, 75, 255));

        if (player_author_avatar_tex) {
            float tw = (float)vita2d_texture_get_width(player_author_avatar_tex);
            float th = (float)vita2d_texture_get_height(player_author_avatar_tex);
            if (tw > 0.0f && th > 0.0f) {
                vita2d_draw_texture_scale(player_author_avatar_tex, px + 18.0f, py + 12.0f, 26.0f / tw, 26.0f / th);
                draw_rounded_corner_mask(px + 18.0f, py + 12.0f, 26.0f, 26.0f, 13.0f, RGBA8(18, 18, 22, 250));
            }
        } else {
            vita2d_draw_fill_circle(px + 31.0f, py + 25.0f, 13.0f, RGBA8(210, 85, 20, 255));
        }
        char hdr_txt[128];
        snprintf(hdr_txt, sizeof(hdr_txt), "%s  *  %s",
                 i18n_str(STR_PLAYER_COMMENTS),
                 player_video_author[0] ? player_video_author : "YouTube");
        draw_text(px + 52.0f, py + 31.0f, RGBA8(255, 255, 255, 255), 0.68f, hdr_txt);
        draw_hint_right(px + pw - 14.0f, py + 31.0f, RGBA8(175, 175, 185, 255), 0.48f,
                               i18n_str(STR_SCROLL_CLOSE));
        vita2d_draw_rectangle(px + 16.0f, py + 44.0f, pw - 32.0f, 1.0f, RGBA8(55, 55, 65, 255));

        if (shorts_meta_state == 1 && shorts_comment_count == 0) {
            draw_text(px + 230.0f, py + 165.0f, RGBA8(210, 210, 220, 255), 0.62f, i18n_str(STR_PLAYER_COMMENTS_LOADING));
        } else if (shorts_comment_count == 0) {
            draw_text(px + 210.0f, py + 165.0f, RGBA8(190, 190, 200, 255), 0.58f, i18n_str(STR_PLAYER_COMMENTS_EMPTY));
        } else {
            unsigned int max_vis = 3;
            for (unsigned int i = 0; i < max_vis && (shorts_comment_scroll + i) < shorts_comment_count; i++) {
                const YoutubeComment *c = &shorts_comments[shorts_comment_scroll + i];
                float cy = py + 54.0f + (float)i * 82.0f;
                draw_rounded_rectangle(px + 16.0f, cy, pw - 32.0f, 74.0f, 10.0f, RGBA8(30, 30, 36, 255));
                vita2d_draw_fill_circle(px + 34.0f, cy + 20.0f, 10.0f, RGBA8(95, 70, 160, 255));
                char auth_line[64];
                snprintf(auth_line, sizeof(auth_line), "%s   (%s: %s)",
                         c->author[0] ? c->author : "@user", i18n_str(STR_LIKES_WORD),
                         c->likes[0] ? c->likes : "0");
                draw_text(px + 50.0f, cy + 24.0f, RGBA8(195, 205, 230, 255), 0.50f, auth_line);

                draw_wrapped_lines(px + 24.0f, cy + 46.0f, 18.0f, pw - 64.0f, 0.52f,
                                   RGBA8(245, 245, 250, 255), c->text, 2, 0);
            }
        }
    }

    /* Panel lateral flotante de Configuracion (Estilo YouTube TV - Calidad y Tiempo) */
    if (player_show_settings && player_show_quality_list) {
        int vis_cnt = player_quality_opt_count > 7 ? 7 : player_quality_opt_count;
        if (vis_cnt < 1) vis_cnt = 1;
        float row_h = 42.0f;
        float row_gap = 6.0f;
        float pan_w = 340.0f;
        float pan_h = 84.0f + (float)vis_cnt * (row_h + row_gap);
        if (pan_h > 420.0f) pan_h = 420.0f;
        float pan_x = PANEL_X(pan_w);
        float pan_y = 44.0f;

        draw_rounded_rectangle(pan_x, pan_y, pan_w, pan_h, 16.0f, RGBA8(18, 18, 20, 250));
        draw_rounded_outline(pan_x, pan_y, pan_w, pan_h, 16.0f, 2.0f, RGBA8(55, 55, 60, 255));
        draw_text(pan_x + 22.0f, pan_y + 34.0f, RGBA8(255, 255, 255, 255), 0.74f, i18n_str(STR_PSET_QUALITY_TITLE));

        unsigned int act_h = youtube_max_quality();
        unsigned int act_fps = youtube_preferred_fps();
        http_get_active_quality(&act_h, &act_fps);

        float rx = pan_x + 16.0f;
        float rw = pan_w - 32.0f;
        for (int i = 0; i < vis_cnt; i++) {
            float ry = pan_y + 48.0f + (float)i * (row_h + row_gap);
            int is_sel = (i == player_quality_cursor);
            int is_active = (player_quality_opts[i].height == act_h &&
                             ((act_fps >= 45 && player_quality_opts[i].fps >= 45) ||
                              (act_fps < 45 && player_quality_opts[i].fps < 45)));

            draw_rounded_rectangle(rx, ry, rw, row_h, 11.0f,
                                   is_sel ? RGBA8(245, 245, 245, 255) : RGBA8(32, 32, 36, 225));

            unsigned int txt_col = is_sel ? RGBA8(15, 15, 15, 255) : RGBA8(245, 245, 250, 255);
            unsigned int sub_col = is_sel ? RGBA8(75, 75, 85, 255) : RGBA8(150, 155, 165, 255);

            float text_x = rx + 16.0f;
            if (player_quality_opts[i].height >= 720) {
                draw_ui_icon(UI_ICON_HD, rx + 26.0f, ry + 21.0f, 22.0f,
                             is_sel ? RGBA8(20, 20, 24, 255) : RGBA8(220, 35, 45, 255));
                text_x = rx + 46.0f;
            }

            draw_text(text_x, ry + 27.0f, txt_col, 0.62f, player_quality_opts[i].label);

            if (is_active) {
                vita2d_draw_fill_circle(rx + rw - 64.0f, ry + row_h * 0.5f, 4.0f,
                                        is_sel ? RGBA8(220, 35, 45, 255) : RGBA8(90, 220, 130, 255));
                draw_text(rx + rw - 54.0f, ry + 25.5f, sub_col, 0.44f, i18n_str(STR_PSET_CURRENT));
            }
        }

        draw_hint_right(pan_x + pan_w - 8.0f, pan_y + pan_h - 12.0f, RGBA8(160, 160, 168, 255), 0.44f,
                               i18n_str(STR_PSET_SUBMENU_HINT));
    } else if (player_show_settings && player_show_audio_list) {
        int vis_cnt = player_audio_opt_count > 7 ? 7 : player_audio_opt_count;
        if (vis_cnt < 1) vis_cnt = 1;
        float row_h = 42.0f;
        float row_gap = 6.0f;
        float pan_w = 370.0f;
        float pan_h = 84.0f + (float)vis_cnt * (row_h + row_gap);
        if (pan_h > 420.0f) pan_h = 420.0f;
        float pan_x = PANEL_X(pan_w);
        float pan_y = 44.0f;

        draw_rounded_rectangle(pan_x, pan_y, pan_w, pan_h, 16.0f, RGBA8(18, 18, 20, 250));
        draw_rounded_outline(pan_x, pan_y, pan_w, pan_h, 16.0f, 2.0f, RGBA8(55, 55, 60, 255));
        draw_text(pan_x + 22.0f, pan_y + 34.0f, RGBA8(255, 255, 255, 255), 0.74f, i18n_str(STR_PSET_AUDIO));

        char act_id[64] = {0};
        http_get_active_audio_track(act_id, sizeof(act_id), NULL, 0);

        float rx = pan_x + 16.0f;
        float rw = pan_w - 32.0f;
        if (player_audio_opt_count == 0) {
            draw_rounded_rectangle(rx, pan_y + 48.0f, rw, row_h, 11.0f, RGBA8(32, 32, 36, 225));
            draw_text(rx + 16.0f, pan_y + 75.0f, RGBA8(190, 195, 205, 255), 0.56f,
                      i18n_str(STR_PSET_AUDIO_ONLY_DEFAULT));
        } else {
            for (int i = 0; i < vis_cnt && (player_audio_scroll + i) < player_audio_opt_count; i++) {
                int idx = player_audio_scroll + i;
                float ry = pan_y + 48.0f + (float)i * (row_h + row_gap);
                int is_sel = (idx == player_audio_cursor);
                int is_active = (strcmp(player_audio_opts[idx].id, act_id) == 0);

                draw_rounded_rectangle(rx, ry, rw, row_h, 11.0f,
                                       is_sel ? RGBA8(245, 245, 245, 255) : RGBA8(32, 32, 36, 225));
                unsigned int txt_col = is_sel ? RGBA8(15, 15, 15, 255) : RGBA8(245, 245, 250, 255);
                unsigned int sub_col = is_sel ? RGBA8(75, 75, 85, 255) : RGBA8(150, 155, 165, 255);

                char lbl_short[32];
                shorten_title(player_audio_opts[idx].label, lbl_short, sizeof(lbl_short));
                draw_text(rx + 16.0f, ry + 27.0f, txt_col, 0.58f, lbl_short);

                if (is_active) {
                    vita2d_draw_fill_circle(rx + rw - 64.0f, ry + row_h * 0.5f, 4.0f,
                                            is_sel ? RGBA8(220, 35, 45, 255) : RGBA8(90, 220, 130, 255));
                    draw_text(rx + rw - 54.0f, ry + 25.5f, sub_col, 0.44f, i18n_str(STR_PSET_CURRENT));
                }
            }
        }

        draw_hint_right(pan_x + pan_w - 8.0f, pan_y + pan_h - 12.0f, RGBA8(160, 160, 168, 255), 0.44f,
                               i18n_str(STR_PSET_SUBMENU_HINT));
    } else if (player_show_settings && player_show_sub_list) {
        int total_items = player_sub_track_count + 1;
        int vis_cnt = total_items > 7 ? 7 : total_items;
        float row_h = 42.0f;
        float row_gap = 6.0f;
        float pan_w = 370.0f;
        float pan_h = 84.0f + (float)vis_cnt * (row_h + row_gap);
        if (pan_h > 420.0f) pan_h = 420.0f;
        float pan_x = PANEL_X(pan_w);
        float pan_y = 44.0f;

        draw_rounded_rectangle(pan_x, pan_y, pan_w, pan_h, 16.0f, RGBA8(18, 18, 20, 250));
        draw_rounded_outline(pan_x, pan_y, pan_w, pan_h, 16.0f, 2.0f, RGBA8(55, 55, 60, 255));
        draw_text(pan_x + 22.0f, pan_y + 34.0f, RGBA8(255, 255, 255, 255), 0.74f, i18n_str(STR_PSET_SUBS));

        float rx = pan_x + 16.0f;
        float rw = pan_w - 32.0f;
        for (int i = 0; i < vis_cnt && (player_sub_scroll + i) < total_items; i++) {
            int idx = player_sub_scroll + i;
            float ry = pan_y + 48.0f + (float)i * (row_h + row_gap);
            int is_sel = (idx == player_sub_cursor);
            int is_active = ((idx == 0 && player_sub_active_idx < 0) ||
                             (idx > 0 && player_sub_active_idx == idx - 1));

            draw_rounded_rectangle(rx, ry, rw, row_h, 11.0f,
                                   is_sel ? RGBA8(245, 245, 245, 255) : RGBA8(32, 32, 36, 225));
            unsigned int txt_col = is_sel ? RGBA8(15, 15, 15, 255) : RGBA8(245, 245, 250, 255);
            unsigned int sub_col = is_sel ? RGBA8(75, 75, 85, 255) : RGBA8(150, 155, 165, 255);

            char lbl_short[34];
            if (idx == 0) {
                snprintf(lbl_short, sizeof(lbl_short), "%s", i18n_str(STR_PSET_SUBS_OFF));
            } else {
                shorten_title(player_sub_tracks[idx - 1].label, lbl_short, sizeof(lbl_short));
            }
            draw_text(rx + 16.0f, ry + 27.0f, txt_col, 0.58f, lbl_short);

            if (is_active) {
                vita2d_draw_fill_circle(rx + rw - 64.0f, ry + row_h * 0.5f, 4.0f,
                                        is_sel ? RGBA8(220, 35, 45, 255) : RGBA8(90, 220, 130, 255));
                draw_text(rx + rw - 54.0f, ry + 25.5f, sub_col, 0.44f, i18n_str(STR_PSET_CURRENT));
            }
        }

        draw_hint_right(pan_x + pan_w - 8.0f, pan_y + pan_h - 12.0f, RGBA8(160, 160, 168, 255), 0.44f,
                               player_sub_track_count > 0
                                   ? i18n_str(STR_PSET_SUBMENU_HINT)
                                   : i18n_str(STR_PSET_SUBS_NONE_HINT));
    } else if (player_show_settings) {
        float pan_w = 376.0f;
        float pan_h = 342.0f;
        float pan_x = PANEL_X(pan_w);
        float pan_y = 22.0f;

        /* Sombra y fondo oscuro semi-opaco */
        draw_rounded_rectangle(pan_x, pan_y, pan_w, pan_h, 16.0f, RGBA8(18, 18, 18, 250));
        draw_rounded_outline(pan_x, pan_y, pan_w, pan_h, 16.0f, 2.0f, RGBA8(55, 55, 55, 255));

        /* Titulo del panel */
        draw_text(pan_x + 22.0f, pan_y + 32.0f, RGBA8(255, 255, 255, 255), 0.74f, i18n_str(STR_SET_TITLE));

        float rw = pan_w - 36.0f;
        float rh = 56.0f;
        float rpitch = 64.0f;
        float rx = pan_x + 18.0f;

        /* Fila 0: Calidad */
        float r0_y = pan_y + 48.0f;
        int sel0 = (player_settings_selected == 0);
        draw_rounded_rectangle(rx, r0_y, rw, rh, 12.0f,
                               sel0 ? RGBA8(245, 245, 245, 255) : RGBA8(32, 32, 32, 220));
        unsigned int col0 = sel0 ? RGBA8(15, 15, 15, 255) : RGBA8(250, 250, 250, 255);
        unsigned int sub0 = sel0 ? RGBA8(80, 80, 80, 255) : RGBA8(160, 160, 160, 255);
        draw_ui_icon(UI_ICON_HD, rx + 26.0f, r0_y + 28.0f, 22.0f, col0);
        draw_text(rx + 50.0f, r0_y + 25.0f, col0, 0.60f, i18n_str(STR_PSET_QUALITY));
        unsigned int cur_h = 0, cur_fps = 30;
        char q_cur_lbl[32];
        if (http_get_active_quality(&cur_h, &cur_fps) && cur_h > 0) {
            if (cur_fps >= 45) snprintf(q_cur_lbl, sizeof(q_cur_lbl), "%up 60fps", cur_h);
            else snprintf(q_cur_lbl, sizeof(q_cur_lbl), "%up", cur_h);
        } else {
            snprintf(q_cur_lbl, sizeof(q_cur_lbl), "%s", youtube_quality_label());
        }
        char q_str[64];
        snprintf(q_str, sizeof(q_str), "%s   %s", q_cur_lbl, i18n_str(STR_PSET_LIST_HINT));
        draw_text_with_buttons(rx + 50.0f, r0_y + 45.0f, sub0, 0.45f, q_str);
        vita2d_draw_line(rx + rw - 20.0f, r0_y + 22.0f, rx + rw - 13.0f, r0_y + 28.0f, col0);
        vita2d_draw_line(rx + rw - 13.0f, r0_y + 28.0f, rx + rw - 20.0f, r0_y + 34.0f, col0);

        /* Fila 1: Pista de audio */
        float r1_y = r0_y + rpitch;
        int sel1 = (player_settings_selected == 1);
        draw_rounded_rectangle(rx, r1_y, rw, rh, 12.0f,
                               sel1 ? RGBA8(245, 245, 245, 255) : RGBA8(32, 32, 32, 220));
        unsigned int col1 = sel1 ? RGBA8(15, 15, 15, 255) : RGBA8(250, 250, 250, 255);
        unsigned int sub1 = sel1 ? RGBA8(80, 80, 80, 255) : RGBA8(160, 160, 160, 255);
        draw_ui_icon(UI_ICON_VOLUMEN, rx + 26.0f, r1_y + 28.0f, 20.0f, col1);
        draw_text(rx + 50.0f, r1_y + 25.0f, col1, 0.60f, i18n_str(STR_PSET_AUDIO));
        char aud_lbl[64] = {0};
        char aud_info[80];
        int aud_cnt = http_get_available_audio_tracks(NULL, 0);
        if (http_get_active_audio_track(NULL, 0, aud_lbl, sizeof(aud_lbl)) && aud_lbl[0]) {
            char aud_sh[26];
            shorten_title(aud_lbl, aud_sh, sizeof(aud_sh));
            if (aud_cnt > 1) {
                snprintf(aud_info, sizeof(aud_info), "%s (%d %s)", aud_sh, aud_cnt, i18n_str(STR_PSET_AUDIO_LANGS_WORD));
            } else {
                snprintf(aud_info, sizeof(aud_info), "%s", aud_sh);
            }
        } else {
            snprintf(aud_info, sizeof(aud_info), "%s", i18n_str(STR_PSET_AUDIO_DEFAULT));
        }
        draw_text(rx + 50.0f, r1_y + 45.0f, sub1, 0.45f, aud_info);
        vita2d_draw_line(rx + rw - 20.0f, r1_y + 22.0f, rx + rw - 13.0f, r1_y + 28.0f, col1);
        vita2d_draw_line(rx + rw - 13.0f, r1_y + 28.0f, rx + rw - 20.0f, r1_y + 34.0f, col1);

        /* Fila 2: Subtitulos */
        float r2_y = r1_y + rpitch;
        int sel2 = (player_settings_selected == 2);
        draw_rounded_rectangle(rx, r2_y, rw, rh, 12.0f,
                               sel2 ? RGBA8(245, 245, 245, 255) : RGBA8(32, 32, 32, 220));
        unsigned int col2 = sel2 ? RGBA8(15, 15, 15, 255) : RGBA8(250, 250, 250, 255);
        unsigned int sub2 = sel2 ? RGBA8(80, 80, 80, 255) : RGBA8(160, 160, 160, 255);
        draw_rounded_outline(rx + 14.0f, r2_y + 18.0f, 24.0f, 20.0f, 4.0f, 1.5f, col2);
        draw_text(rx + 18.5f, r2_y + 33.0f, col2, 0.44f, "CC");
        draw_text(rx + 50.0f, r2_y + 25.0f, col2, 0.60f, i18n_str(STR_PSET_SUBS));
        char sub_info[80];
        int cap_cnt = youtube_get_caption_tracks(NULL, 0);
        if (sub_worker_state == 1) {
            snprintf(sub_info, sizeof(sub_info), "%s", i18n_str(STR_PSET_SUBS_LOADING));
        } else if (player_sub_active_idx >= 0) {
            char s_sh[28];
            shorten_title(player_sub_active_label, s_sh, sizeof(s_sh));
            snprintf(sub_info, sizeof(sub_info), "%s", s_sh);
        } else if (cap_cnt > 0) {
            snprintf(sub_info, sizeof(sub_info), "%s (%d %s)", i18n_str(STR_PSET_SUBS_OFF), cap_cnt, i18n_str(STR_PSET_SUBS_AVAIL_WORD));
        } else {
            snprintf(sub_info, sizeof(sub_info), "%s", i18n_str(STR_PSET_SUBS_OFF));
        }
        draw_text(rx + 50.0f, r2_y + 45.0f, sub2, 0.45f, sub_info);
        vita2d_draw_line(rx + rw - 20.0f, r2_y + 22.0f, rx + rw - 13.0f, r2_y + 28.0f, col2);
        vita2d_draw_line(rx + rw - 13.0f, r2_y + 28.0f, rx + rw - 20.0f, r2_y + 34.0f, col2);

        /* Fila 3: Tiempo de reproduccion */
        float r3_y = r2_y + rpitch;
        int sel3 = (player_settings_selected == 3);
        draw_rounded_rectangle(rx, r3_y, rw, rh, 12.0f,
                               sel3 ? RGBA8(245, 245, 245, 255) : RGBA8(32, 32, 32, 220));
        unsigned int col3 = sel3 ? RGBA8(15, 15, 15, 255) : RGBA8(250, 250, 250, 255);
        unsigned int sub3 = sel3 ? RGBA8(80, 80, 80, 255) : RGBA8(160, 160, 160, 255);
        draw_ui_icon(UI_ICON_RELOJ_REPRODUCCION, rx + 26.0f, r3_y + 28.0f, 20.0f, col3);
        draw_text(rx + 50.0f, r3_y + 25.0f, col3, 0.60f, i18n_str(STR_PSET_TIME));
        char time_info[80];
        snprintf(time_info, sizeof(time_info), "%s / %s   (<- -30s   +30s ->)", cur_time_str, total_time_str);
        draw_text(rx + 50.0f, r3_y + 45.0f, sub3, 0.42f, time_info);
        vita2d_draw_line(rx + rw - 20.0f, r3_y + 22.0f, rx + rw - 13.0f, r3_y + 28.0f, col3);
        vita2d_draw_line(rx + rw - 13.0f, r3_y + 28.0f, rx + rw - 20.0f, r3_y + 34.0f, col3);

        /* Pie informativo */
        draw_hint_right(pan_x + pan_w - 8.0f, pan_y + pan_h - 14.0f, RGBA8(160, 160, 160, 255), 0.43f,
                               i18n_str(STR_PSET_MAIN_HINT));
    }
}

/* =========================================================================
 * Renderizador de Interfaz de Telefono Vertical Rotada 90 grados (272x480 -> 544x960)
 * ========================================================================= */
#define PHONE_TEX_W 272
#define PHONE_TEX_H 480

static inline void ptex_put(uint32_t *buf, int stride, int x, int y, uint32_t col)
{
    if ((unsigned int)x < PHONE_TEX_W && (unsigned int)y < PHONE_TEX_H) {
        buf[y * stride + x] = col;
    }
}

static void ptex_rect(uint32_t *buf, int stride, int x, int y, int w, int h, uint32_t col)
{
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w > PHONE_TEX_W) ? PHONE_TEX_W : (x + w);
    int y1 = (y + h > PHONE_TEX_H) ? PHONE_TEX_H : (y + h);
    for (int py = y0; py < y1; py++) {
        uint32_t *row = buf + py * stride;
        for (int px = x0; px < x1; px++) {
            row[px] = col;
        }
    }
}

static void ptex_rounded_rect(uint32_t *buf, int stride, int x, int y, int w, int h, int r, uint32_t col)
{
    if (r <= 0) {
        ptex_rect(buf, stride, x, y, w, h, col);
        return;
    }
    int r2 = r * r;
    for (int dy = 0; dy < h; dy++) {
        int py = y + dy;
        if ((unsigned int)py >= PHONE_TEX_H) continue;
        int cy_dist = 0;
        if (dy < r) cy_dist = r - 1 - dy;
        else if (dy >= h - r) cy_dist = dy - (h - r);
        for (int dx = 0; dx < w; dx++) {
            int px = x + dx;
            if ((unsigned int)px >= PHONE_TEX_W) continue;
            if (cy_dist > 0) {
                int cx_dist = 0;
                if (dx < r) cx_dist = r - 1 - dx;
                else if (dx >= w - r) cx_dist = dx - (w - r);
                if (cx_dist > 0 && (cx_dist * cx_dist + cy_dist * cy_dist > r2)) {
                    continue;
                }
            }
            buf[py * stride + px] = col;
        }
    }
}

static void ptex_circle(uint32_t *buf, int stride, int cx, int cy, int r, uint32_t col)
{
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r2) {
                ptex_put(buf, stride, cx + dx, cy + dy, col);
            }
        }
    }
}

static void ptex_ring(uint32_t *buf, int stride, int cx, int cy, int r_out, int r_in, uint32_t col)
{
    int ro2 = r_out * r_out;
    int ri2 = r_in * r_in;
    for (int dy = -r_out; dy <= r_out; dy++) {
        for (int dx = -r_out; dx <= r_out; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= ro2 && d2 >= ri2) {
                ptex_put(buf, stride, cx + dx, cy + dy, col);
            }
        }
    }
}

static int ptex_blit_ui_icon(uint32_t *buf, int stride, UiIconId id,
                             int cx, int cy, int max_size, uint32_t tint_col)
{
    if (id < 0 || id >= UI_ICON_COUNT || !s_ui_icons[id]) return 0;
    const uint32_t *src = (const uint32_t *)vita2d_texture_get_datap(s_ui_icons[id]);
    if (!src) return 0;
    int sstride = (int)(vita2d_texture_get_stride(s_ui_icons[id]) / 4);
    int crop_x = (int)s_ui_icon_meta[id].crop_x;
    int crop_y = (int)s_ui_icon_meta[id].crop_y;
    int cw = (int)s_ui_icon_meta[id].crop_w;
    int ch = (int)s_ui_icon_meta[id].crop_h;
    int max_dim = (cw > ch) ? cw : ch;
    if (max_dim <= 0) return 0;

    int dw = (cw * max_size + max_dim / 2) / max_dim;
    int dh = (ch * max_size + max_dim / 2) / max_dim;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    int x0 = cx - dw / 2;
    int y0 = cy - dh / 2;

    unsigned int tr = tint_col & 0xFF;
    unsigned int tg = (tint_col >> 8) & 0xFF;
    unsigned int tb = (tint_col >> 16) & 0xFF;
    unsigned int ta = (tint_col >> 24) & 0xFF;

    for (int dy = 0; dy < dh; dy++) {
        int py = y0 + dy;
        if ((unsigned int)py >= PHONE_TEX_H) continue;
        int sy = crop_y + (dy * ch) / dh;
        for (int dx = 0; dx < dw; dx++) {
            int px = x0 + dx;
            if ((unsigned int)px >= PHONE_TEX_W) continue;
            int sx = crop_x + (dx * cw) / dw;
            uint32_t sp = src[sy * sstride + sx];
            unsigned int sa = ((sp >> 24) & 0xFF) * ta / 255;
            if (sa < 24) continue;
            if (sa >= 235) {
                buf[py * stride + px] = RGBA8(tr, tg, tb, 255);
            } else {
                uint32_t dp = buf[py * stride + px];
                unsigned int dr = dp & 0xFF;
                unsigned int dg = (dp >> 8) & 0xFF;
                unsigned int db = (dp >> 16) & 0xFF;
                unsigned int da = (dp >> 24) & 0xFF;
                unsigned int inv = 255 - sa;
                unsigned int out_a = sa + (da * inv) / 255;
                unsigned int out_r = (tr * sa + dr * inv) / 255;
                unsigned int out_g = (tg * sa + dg * inv) / 255;
                unsigned int out_b = (tb * sa + db * inv) / 255;
                buf[py * stride + px] = RGBA8(out_r, out_g, out_b, out_a > 255 ? 255 : out_a);
            }
        }
    }
    return 1;
}

static const char *phone_channel(const YoutubeVideo *v)
{
    return player_video_author[0] ? player_video_author : v && v->channel[0] ? v->channel : "YouTube";
}

/* "@channel", as wide as fits; returns the width. */
#define PHONE_HANDLE_SCALE 0.66f
static int phone_handle(const YoutubeVideo *v, char *out, unsigned int size)
{
    const char *channel = phone_channel(v);
    char full[128];
    snprintf(full, sizeof(full), "%s%s", channel[0] == '@' ? "" : "@", channel);
    text_fit(PHONE_HANDLE_SCALE, full, 190.0f, out, size);
    return text_width(PHONE_HANDLE_SCALE, out);
}

/* The button next to it, in pixels of the texture (half the size). */
static int phone_subscribe_x(int handle_width)
{
    return (72 + handle_width + 14) / 2;
}

static void rebuild_phone_ui_texture(const YoutubeVideo *v)
{
    if (!s_phone_ui_tex) {
        vita2d_wait_rendering_done();
        s_phone_ui_tex = vita2d_create_empty_texture(PHONE_TEX_W, PHONE_TEX_H);
        vita2d_wait_rendering_done();
        if (!s_phone_ui_tex) return;
    }

    uint32_t *buf = (uint32_t *)vita2d_texture_get_datap(s_phone_ui_tex);
    int stride = (int)(vita2d_texture_get_stride(s_phone_ui_tex) / 4);
    memset(buf, 0, (size_t)stride * PHONE_TEX_H * sizeof(uint32_t));

    /* 1. Degradado superior oscuro + Cabecera "Shorts" (sin barra de estado de telefono) */
    for (int y = 0; y < 56; y++) {
        unsigned int a = (unsigned int)((56 - y) * 3);
        if (a > 175) a = 175;
        ptex_rect(buf, stride, 0, y, PHONE_TEX_W, 1, RGBA8(8, 8, 10, a));
    }

    /* Titulo "Shorts" arriba a la izquierda + Iconos de altavoz, lupa y menu a la derecha */

    /* Altavoz (x=182, y=22) */
    ptex_blit_ui_icon(buf, stride, shorts_muted ? UI_ICON_VOLUMEN_MUTE : UI_ICON_VOLUMEN,
                      182, 22, 13, shorts_muted ? RGBA8(255, 75, 75, 255) : RGBA8(255, 255, 255, 255));

    /* Lupa Buscar (x=216, y=22) */
    ptex_blit_ui_icon(buf, stride, UI_ICON_BUSCAR, 216, 22, 12, RGBA8(255, 255, 255, 255));

    /* 3 puntos (x=248, y=22) */
    ptex_blit_ui_icon(buf, stride, UI_ICON_TRES_PUNTOS, 248, 22, 12, RGBA8(255, 255, 255, 255));

    /* 2. Pildoras superiores: "Suscripciones" y "Transmisiones en vivo" */
    ptex_rounded_rect(buf, stride, 12, 48, 114, 20, 10, RGBA8(22, 22, 24, 165));
    ptex_blit_ui_icon(buf, stride, UI_ICON_SUSCRIPCIONES, 25, 58, 10, RGBA8(255, 255, 255, 245));

    ptex_rounded_rect(buf, stride, 134, 48, 128, 20, 10, RGBA8(22, 22, 24, 165));
    ptex_blit_ui_icon(buf, stride, UI_ICON_DIRECTO, 145, 58, 11, RGBA8(255, 255, 255, 245));

    /* 3. Degradado inferior para legibilidad del canal y titulo */
    for (int y = 375; y < 452; y++) {
        unsigned int a = (unsigned int)((y - 375) * 2 + 30);
        if (a > 195) a = 195;
        ptex_rect(buf, stride, 0, y, PHONE_TEX_W, 1, RGBA8(8, 8, 10, a));
    }

    /* 4. Columna derecha de iconos estilo Smartphone (Corazon, Comentarios, Guardar, Compartir, Remix, Avatar) */
    int rx = 246;

    /* 4.1 Corazon / Like (y=222) */
    uint32_t lk_col = (player_like_state == 1) ? RGBA8(255, 40, 65, 255) : RGBA8(255, 255, 255, 255);
    if (shorts_focus_btn == SHORTS_BTN_LIKE) {
        ptex_ring(buf, stride, rx, 222, 13, 11, RGBA8(255, 255, 255, 220));
    }
    ptex_blit_ui_icon(buf, stride, (player_like_state == 1) ? UI_ICON_CORAZON : UI_ICON_CORAZON_LINEAS,
                      rx, 222, 15, lk_col);

    /* 4.2 Comentarios (y=266) */
    if (shorts_focus_btn == SHORTS_BTN_COMMENTS) {
        ptex_ring(buf, stride, rx, 266, 13, 11, RGBA8(255, 255, 255, 220));
    }
    ptex_blit_ui_icon(buf, stride, shorts_show_comments ? UI_ICON_COMENTARIO : UI_ICON_COMENTARIO_LINEAS,
                      rx, 266, 15, RGBA8(255, 255, 255, 255));

    /* 4.3 Guardar / Bookmark (y=310) */
    if (shorts_focus_btn == SHORTS_BTN_DISLIKE) {
        ptex_ring(buf, stride, rx, 310, 13, 11, RGBA8(255, 255, 255, 220));
    }
    ptex_blit_ui_icon(buf, stride, player_is_saved ? UI_ICON_GUARDAR : UI_ICON_GUARDAR_LINEAS,
                      rx, 310, 14, RGBA8(255, 255, 255, 255));

    /* 4.4 Compartir (y=354) */
    if (shorts_focus_btn == SHORTS_BTN_SHARE) {
        ptex_ring(buf, stride, rx, 354, 13, 11, RGBA8(255, 255, 255, 220));
    }
    ptex_blit_ui_icon(buf, stride, UI_ICON_COMPARTIR_LINEAS, rx, 354, 15, RGBA8(255, 255, 255, 255));

    /* 4.5 Remix (y=396) */
    ptex_ring(buf, stride, rx, 396, 7, 5, RGBA8(255, 255, 255, 255));

    /* 4.6 Insignia cuadrada del canal abajo a la derecha (x=235, y=424, 22x22) */
    ptex_rounded_rect(buf, stride, rx - 11, 422, 22, 22, 4, RGBA8(245, 245, 245, 255));
    if (player_author_avatar_tex) {
        int aw = (int)vita2d_texture_get_width(player_author_avatar_tex);
        int ah = (int)vita2d_texture_get_height(player_author_avatar_tex);
        int astride = (int)(vita2d_texture_get_stride(player_author_avatar_tex) / 4);
        const uint32_t *abuf = (const uint32_t *)vita2d_texture_get_datap(player_author_avatar_tex);
        if (abuf && aw > 0 && ah > 0) {
            for (int dy = 0; dy < 18; dy++) {
                int sy = (dy * ah) / 18;
                for (int dx = 0; dx < 18; dx++) {
                    int sx = (dx * aw) / 18;
                    ptex_put(buf, stride, rx - 9 + dx, 424 + dy, abuf[sy * astride + sx] | 0xFF000000u);
                }
            }
        }
    } else {
        ptex_rounded_rect(buf, stride, rx - 9, 424, 18, 18, 3, RGBA8(45, 95, 175, 255));
    }

    /* 5. Bloque Inferior Izquierdo: Avatar + @canal + Pildora Blanca + Titulo */
    if (player_author_avatar_tex) {
        int aw = (int)vita2d_texture_get_width(player_author_avatar_tex);
        int ah = (int)vita2d_texture_get_height(player_author_avatar_tex);
        int astride = (int)(vita2d_texture_get_stride(player_author_avatar_tex) / 4);
        const uint32_t *abuf = (const uint32_t *)vita2d_texture_get_datap(player_author_avatar_tex);
        if (abuf && aw > 0 && ah > 0) {
            for (int dy = -9; dy <= 9; dy++) {
                for (int dx = -9; dx <= 9; dx++) {
                    if (dx * dx + dy * dy <= 81) {
                        int sx = ((dx + 9) * aw) / 19;
                        int sy = ((dy + 9) * ah) / 19;
                        ptex_put(buf, stride, 22 + dx, 408 + dy, abuf[sy * astride + sx] | 0xFF000000u);
                    }
                }
            }
        }
    } else {
        ptex_circle(buf, stride, 22, 408, 9, RGBA8(65, 115, 195, 255));
    }

    char handle[96];
    int sub_x = phone_subscribe_x(phone_handle(v, handle, sizeof(handle)));
    uint32_t sub_bg = player_is_subscribed ? RGBA8(48, 48, 54, 245) : RGBA8(250, 250, 250, 255);
    if (shorts_focus_btn == SHORTS_BTN_SUBSCRIBE) {
        ptex_rounded_rect(buf, stride, sub_x - 2, 397, 78, 22, 11, RGBA8(255, 35, 55, 255));
    }
    ptex_rounded_rect(buf, stride, sub_x, 399, 74, 18, 9, sub_bg);

    /* 6. Barra de navegacion inferior del telefono (Home, Shorts, +, Perfil) */
    ptex_rect(buf, stride, 0, 452, PHONE_TEX_W, 28, RGBA8(10, 10, 12, 252));
    /* Icono Home (x=38, y=464) */
    ptex_blit_ui_icon(buf, stride, UI_ICON_CASA_LINEAS, 38, 464, 13, RGBA8(200, 200, 205, 255));
    /* Icono Shorts activo (x=102, y=464) */
    ptex_blit_ui_icon(buf, stride, UI_ICON_SHORTS, 102, 464, 14, RGBA8(255, 255, 255, 255));
    /* Icono (+) Crear (x=168, y=464) */
    ptex_ring(buf, stride, 168, 463, 7, 5, RGBA8(235, 235, 240, 255));
    ptex_rect(buf, stride, 165, 463, 7, 1, RGBA8(235, 235, 240, 255));
    ptex_rect(buf, stride, 168, 460, 1, 7, RGBA8(235, 235, 240, 255));
    /* Icono Perfil (x=234, y=464) */
    ptex_circle(buf, stride, 234, 463, 7, RGBA8(220, 85, 20, 255));
    /* Barra gestual inferior del telefono */
    ptex_rounded_rect(buf, stride, 92, 476, 88, 2, 1, RGBA8(170, 170, 175, 220));

    /* 7. Hoja de comentarios superpuesta si esta abierta */
    if (shorts_show_comments) {
        ptex_rounded_rect(buf, stride, 6, 150, PHONE_TEX_W - 12, 296, 8, RGBA8(20, 20, 24, 248));
        ptex_rect(buf, stride, 14, 172, PHONE_TEX_W - 28, 1, RGBA8(60, 60, 70, 255));
        for (unsigned int i = 0; i < 4 && (shorts_comment_scroll + i) < shorts_comment_count; i++) {
            ptex_rounded_rect(buf, stride, 12, 180 + (int)i * 64, PHONE_TEX_W - 24, 56, 5, RGBA8(32, 32, 38, 255));
        }
    }

    s_phone_ui_dirty = 0;
}

/* Text over the video, with a shadow to stay readable. */
static void phone_text(float x, float y, float scale, const char *text)
{
    draw_text(x + 2.0f, y + 2.0f, RGBA8(0, 0, 0, 170), scale, text);
    draw_text(x, y, RGBA8(255, 255, 255, 255), scale, text);
}

static void phone_caption(float cx, float y, const char *text)
{
    float w = (float)text_width(0.52f, text), x = cx - w * 0.5f;
    if (x + w > 540.0f) x = 540.0f - w;
    phone_text(x, y, 0.52f, text);
}

static void phone_letter(float cx, float cy, float scale, const char *letter)
{
    draw_text(cx - (float)text_width(scale, letter) * 0.5f, cy + (float)text_px(scale) * 0.36f,
              RGBA8(255, 255, 255, 255), scale, letter);
}

/* All text of the upright view, on a screen of 544 x 960: twice the
 * coordinates of the texture with the shapes. */
static void draw_phone_texts(const YoutubeVideo *v)
{
    const unsigned int white = RGBA8(255, 255, 255, 255);
    const float rx = 492.0f;
    char text[160];

    phone_text(24.0f, 57.0f, 1.0f, "Shorts");
    text_fit(0.60f, i18n_str(STR_PHONE_SUBS), 174.0f, text, sizeof(text));
    draw_text(68.0f, 123.0f, white, 0.60f, text);
    text_fit(0.60f, i18n_str(STR_PHONE_LIVE), 204.0f, text, sizeof(text));
    draw_text(308.0f, 123.0f, white, 0.60f, text);
    phone_letter(468.0f, 926.0f, 0.52f, youtube_is_logged_in() ? "U" : "A");

    if (shorts_show_comments) {
        draw_text_with_buttons(32.0f, 334.0f, white, 0.66f, i18n_str(STR_PHONE_COMMENTS));
        for (unsigned int i = 0; i < 4 && shorts_comment_scroll + i < shorts_comment_count; ++i) {
            const YoutubeComment *c = &shorts_comments[shorts_comment_scroll + i];
            float y = 360.0f + (float)i * 128.0f;
            text_fit(0.58f, c->author[0] ? c->author : "@user", 472.0f, text, sizeof(text));
            draw_text(36.0f, y + 24.0f, RGBA8(180, 195, 235, 255), 0.58f, text);
            draw_wrapped_lines(36.0f, y + 49.0f, 25.0f, 472.0f, 0.60f,
                               RGBA8(245, 245, 250, 255), c->text, 3, 0);
        }
        if (shorts_comment_count == 0) {
            const char *state = i18n_str(shorts_meta_state == 1 ? STR_PLAYER_COMMENTS_LOADING
                                                                : STR_PLAYER_COMMENTS_EMPTY);
            draw_text(272.0f - (float)text_width(0.60f, state) * 0.5f, 600.0f,
                      RGBA8(200, 200, 210, 255), 0.60f, state);
        }
        return;
    }

    phone_caption(rx, 484.0f, likes_text());
    phone_caption(rx, 572.0f, comments_text());
    phone_caption(rx, 660.0f, i18n_str(STR_SAVE));
    phone_caption(rx, 748.0f, i18n_str(STR_SHARE));
    phone_caption(rx, 832.0f, "Remix");

    if (!player_author_avatar_tex) {
        const char *channel = phone_channel(v);
        char letter[5];
        first_letter(channel[0] == '@' && channel[1] ? channel + 1 : channel, "C", letter);
        phone_letter(rx, 866.0f, 0.66f, letter);
        phone_letter(44.0f, 816.0f, 0.60f, letter);
    }
    int handle_width = phone_handle(v, text, sizeof(text));
    phone_text(72.0f, 823.0f, PHONE_HANDLE_SCALE, text);
    text_fit(0.56f, i18n_str(player_is_subscribed ? STR_PLAYER_SUBSCRIBED : STR_PLAYER_SUBSCRIBE),
             138.0f, text, sizeof(text));
    draw_text((float)phone_subscribe_x(handle_width) * 2.0f + 74.0f - (float)text_width(0.56f, text) * 0.5f,
              822.0f, player_is_subscribed ? RGBA8(240, 240, 245, 255) : RGBA8(15, 15, 15, 255), 0.56f, text);

    const char *title = v && v->title[0] ? v->title : "YouTube Short";
    draw_wrapped_lines(26.0f, 864.0f, 26.0f, 430.0f, 0.64f, RGBA8(0, 0, 0, 170), title, 2, 0);
    draw_wrapped_lines(24.0f, 862.0f, 26.0f, 430.0f, 0.64f, white, title, 2, 0);
}

static void draw_shorts_phone_view(const YoutubeVideo *v, float prog)
{
    /* 1. Dibujar el video rotado 90 grados ocupando toda la pantalla 960x544 (544x960 en vertical) */
    video_player_draw_rotated(shorts_phone_clockwise);

    /* 2. Actualizar textura de la interfaz de telefono solo cuando cambia el estado */
    if (s_phone_ui_dirty || !s_phone_ui_tex) {
        rebuild_phone_ui_texture(v);
    }

    /* 3. Dibujar la capa de interfaz de telefono rotada 90 grados en 1 solo quad de GPU */
    if (s_phone_ui_tex) {
        float angle = shorts_phone_clockwise ? 1.5707963f : -1.5707963f;
        vita2d_draw_texture_scale_rotate_hotspot(
            s_phone_ui_tex,
            480.0f, 272.0f,
            2.0f, 2.0f,
            angle,
            136.0f, 240.0f
        );
        text_begin_portrait(shorts_phone_clockwise);
        draw_phone_texts(v);
        text_end_portrait();
    }

    /* 4. Dibujar la barra de progreso roja en tiempo real sobre el borde de la barra inferior (py=902) */
    float fill_len = 544.0f * prog;
    if (!shorts_phone_clockwise) {
        /* angle = -90: py=902 -> vx=902, px in [0..544] -> vy in [544..0] */
        vita2d_draw_rectangle(901.0f, 0.0f, 3.0f, 544.0f, RGBA8(80, 80, 85, 190));
        if (fill_len > 0.0f) {
            vita2d_draw_rectangle(901.0f, 544.0f - fill_len, 3.0f, fill_len, RGBA8(255, 15, 35, 255));
            vita2d_draw_fill_circle(902.5f, 544.0f - fill_len, 5.5f, RGBA8(255, 20, 40, 255));
        }
    } else {
        /* angle = +90: py=902 -> vx=960-902=58, px in [0..544] -> vy in [0..544] */
        vita2d_draw_rectangle(56.0f, 0.0f, 3.0f, 544.0f, RGBA8(80, 80, 85, 190));
        if (fill_len > 0.0f) {
            vita2d_draw_rectangle(56.0f, 0.0f, 3.0f, fill_len, RGBA8(255, 15, 35, 255));
            vita2d_draw_fill_circle(57.5f, fill_len, 5.5f, RGBA8(255, 20, 40, 255));
        }
    }

    /* 5. Indicador circular giratorio si esta cargando o esperando buffer */
    VideoPlayerStatus pst = video_player_get_status();
    if (player_error_msg[0] == '\0' && pst != VPLAYER_ERROR &&
        (player_state == 1 || pst == VPLAYER_BUFFERING || video_player_is_rebuffering())) {
        draw_loading_spinner(480.0f, 272.0f, 24.0f, 5.5f, NULL);
    }
}

/* Calcula el progreso suave [0..1] del Short usando la duracion real fija (sin saltos por buffering MPEG-TS) */
static float compute_short_progress(const YoutubeVideo *v)
{
    uint64_t cur_ms = video_player_get_current_time();
    uint64_t total_ms = 0;

    if (s_watch_session.length_sec > 0) {
        total_ms = (uint64_t)s_watch_session.length_sec * 1000ULL;
    } else if (player_video_duration > 0) {
        total_ms = (uint64_t)player_video_duration * 1000ULL;
    } else if (v && v->duration > 0 && v->duration != 45) {
        total_ms = (uint64_t)v->duration * 1000ULL;
    } else {
        uint64_t mpv_dur = video_player_get_duration();
        if (mpv_dur > 0) {
            total_ms = mpv_dur;
        } else {
            total_ms = 45000ULL;
        }
    }

    if (total_ms == 0) return 0.0f;
    float prog = (float)cur_ms / (float)total_ms;
    if (prog < 0.0f) prog = 0.0f;
    if (prog > 1.0f) prog = 1.0f;
    return prog;
}

/* Account button in the top left corner. */
static void draw_header_avatar(void)
{
    draw_account_picture(28.0f, 26.0f, 20.0f, RGBA8(15, 15, 15, 255));
    if (sidebar_active && selected_sidebar == SIDEBAR_ACCOUNT) {
        draw_rounded_outline(5.0f, 3.0f, 46.0f, 46.0f, 23.0f, 3.0f, RGBA8(255, 255, 255, 255));
    }
}

static void draw_autoplay(void)
{
    if (autoplay_left <= 0 || player_panel_open()) return;
    const float cx = AUTOPLAY_X + AUTOPLAY_W * 0.5f;
    const float bar_w = AUTOPLAY_W - 40.0f;
    char text[160];
    draw_rounded_rectangle(AUTOPLAY_X, AUTOPLAY_Y, AUTOPLAY_W, AUTOPLAY_H, 14.0f, RGBA8(20, 20, 24, 240));
    snprintf(text, sizeof(text), i18n_str(STR_NEXT_VIDEO_IN), (unsigned int)(autoplay_left + 59) / 60);
    draw_text(cx - (float)text_width(0.60f, text) * 0.5f, AUTOPLAY_Y + 30.0f, RGBA8(185, 190, 200, 255), 0.60f, text);
    text_fit(0.72f, autoplay_video.title, bar_w, text, sizeof(text));
    draw_text(cx - (float)text_width(0.72f, text) * 0.5f, AUTOPLAY_Y + 62.0f, RGBA8(255, 255, 255, 255), 0.72f, text);
    vita2d_draw_rectangle(AUTOPLAY_X + 20.0f, AUTOPLAY_Y + 78.0f, bar_w, 3.0f, RGBA8(70, 70, 78, 255));
    vita2d_draw_rectangle(AUTOPLAY_X + 20.0f, AUTOPLAY_Y + 78.0f,
                          bar_w * (1.0f - (float)autoplay_left / AUTOPLAY_FRAMES), 3.0f,
                          RGBA8(255, 20, 40, 255));
    float w = draw_text_with_buttons(2000.0f, 0.0f, 0, 0.56f, i18n_str(STR_NEXT_VIDEO_HINT));
    draw_text_with_buttons(cx - w * 0.5f, AUTOPLAY_Y + 109.0f, RGBA8(215, 215, 220, 255), 0.56f,
                           i18n_str(STR_NEXT_VIDEO_HINT));
}

static void draw_player_notice(void)
{
    if (!player_notice[0] || (int)(player_notice_until - anim_tick) <= 0) return;
    float w = (float)text_width(0.68f, player_notice) + 40.0f;
    draw_rounded_rectangle(480.0f - w * 0.5f, 24.0f, w, 44.0f, 22.0f, RGBA8(20, 20, 24, 225));
    draw_text(480.0f - w * 0.5f + 20.0f, 53.0f, RGBA8(255, 255, 255, 255), 0.68f, player_notice);
}

static void draw_shorts_view(void)
{
    unsigned int total_sh = active_shorts_count();
    YoutubeVideo *list_sh = active_shorts_list();
    vita2d_texture **thumbs_sh = active_shorts_thumbs();

    if (shorts_phone_mode && total_sh > 0) {
        unsigned int idx_p = shorts_index < total_sh ? shorts_index : 0;
        const YoutubeVideo *vp = &list_sh[idx_p];
        draw_shorts_phone_view(vp, compute_short_progress(vp));
        return;
    }

    /* 1. Barra lateral a la izquierda para poder cambiar de seccion en cualquier momento */
    draw_header_avatar();

    for (unsigned int slot = 0; slot < SIDEBAR_ITEMS; ++slot) {
        unsigned int i = sidebar_order[slot];
        float y = sidebar_slot_y(slot);
        unsigned int is_item_active = ((sidebar_active && i == selected_sidebar) ||
                                       (!sidebar_active && (channel_shorts_active ? (i == 1) : (i == sidebar_current()))));
        if (sidebar_active && i == selected_sidebar) {
            draw_rounded_rectangle(3.0f, y - 23.0f, 50.0f, 46.0f, 23.0f, RGBA8(255, 255, 255, 45));
        }
        unsigned int icon_color = is_item_active ? RGBA8(255, 255, 255, 255) : RGBA8(140, 140, 140, 180);
        draw_sidebar_icon(i, y, icon_color, (int)is_item_active);
    }

    if (total_sh == 0) {
        draw_text(380.0f, 265.0f, RGBA8(235, 238, 245, 255), 0.85f,
                  startup_worker_state == 1 ? i18n_str(STR_LOADING_SHORTS) : i18n_str(STR_FAIL_SHORTS));
        return;
    }

    unsigned int idx = shorts_index < total_sh ? shorts_index : 0;
    const YoutubeVideo *v = &list_sh[idx];
    vita2d_texture *thumb = thumbs_sh ? thumbs_sh[idx] : NULL;

    /* 2. Marco Vertical Central 9:16 del Short (x=340, y=10, w=290, h=518) */
    const float vx = 340.0f;
    const float vy = 10.0f;
    const float vw = 290.0f;
    const float vh = 518.0f;

    draw_rounded_rectangle(vx, vy, vw, vh, 14.0f, RGBA8(24, 24, 24, 255));

    VideoPlayerStatus st = video_player_get_status();
    if (video_player_has_frame() && st != VPLAYER_ERROR) {
        video_player_draw((int)vx, (int)vy, (int)vw, (int)vh);
    } else if (thumb) {
        float tw = (float)vita2d_texture_get_width(thumb);
        float th = (float)vita2d_texture_get_height(thumb);
        if (tw > 0.0f && th > 0.0f) {
            float target_aspect = vw / vh;
            float crop_w = th * target_aspect;
            if (crop_w > tw) crop_w = tw;
            float crop_x = (tw - crop_w) * 0.5f;
            vita2d_draw_texture_part_scale(thumb, vx, vy, crop_x, 0.0f, crop_w, th,
                                           vw / crop_w, vh / th);
        }
    }

    if (channel_shorts_active && channel_page.name[0]) {
        char ch_pill[64];
        snprintf(ch_pill, sizeof(ch_pill), i18n_str(STR_SHORTS_OF),
                 channel_page.name, idx + 1, total_sh);
        char sh_pill[38];
        shorten_title(ch_pill, sh_pill, sizeof(sh_pill));
        draw_rounded_rectangle(68.0f, 16.0f, 252.0f, 28.0f, 14.0f, RGBA8(28, 28, 34, 235));
        draw_text(80.0f, 35.0f, RGBA8(225, 228, 238, 255), 0.48f, sh_pill);
        draw_text_with_buttons(68.0f, 60.0f, RGBA8(150, 152, 162, 255), 0.44f, i18n_str(STR_BACK_TO_CHANNEL));
    }

    /* Redondear las 4 esquinas del marco vertical 9:16 con el color de fondo (#0f0f0f) */
    draw_rounded_corner_mask(vx, vy, vw, vh, 14.0f, RGBA8(15, 15, 15, 255));

    if (!sidebar_active && !shorts_show_comments && shorts_focus_btn == SHORTS_BTN_PLAY) {
        draw_rounded_outline(vx - 2.0f, vy - 2.0f, vw + 4.0f, vh + 4.0f, 15.0f, 2.0f,
                             RGBA8(255, 255, 255, 220));
    }

    /* 3. Controles superiores dentro del marco vertical (Play/Pausa, Volumen, Menu, Expandir) */
    float top_cy = vy + 26.0f;
    /* Play / Pausa (arriba-izquierda) */
    float play_cx = vx + 26.0f;
    vita2d_draw_fill_circle(play_cx, top_cy, 15.0f, RGBA8(20, 20, 20, 165));
    if (st == VPLAYER_PAUSED) {
        draw_ui_icon(UI_ICON_PLAY, play_cx + 1.0f, top_cy, 14.0f, RGBA8(255, 255, 255, 255));
    } else {
        draw_ui_icon(UI_ICON_PAUSA, play_cx, top_cy, 14.0f, RGBA8(255, 255, 255, 255));
    }

    /* Volumen / Mute (arriba-izquierda 2) */
    float vol_cx = vx + 62.0f;
    vita2d_draw_fill_circle(vol_cx, top_cy, 15.0f, RGBA8(20, 20, 20, 165));
    draw_ui_icon(shorts_muted ? UI_ICON_VOLUMEN_MUTE : UI_ICON_VOLUMEN,
                 vol_cx, top_cy, 16.0f,
                 shorts_muted ? RGBA8(255, 70, 70, 255) : RGBA8(255, 255, 255, 255));

    /* Menu 3 puntos (arriba-derecha 1) */
    float more_cx = vx + vw - 62.0f;
    vita2d_draw_fill_circle(more_cx, top_cy, 15.0f, RGBA8(20, 20, 20, 165));
    draw_ui_icon(UI_ICON_TRES_PUNTOS, more_cx, top_cy, 15.0f, RGBA8(255, 255, 255, 255));

    /* Expandir (arriba-derecha 2) */
    float exp_cx = vx + vw - 26.0f;
    vita2d_draw_fill_circle(exp_cx, top_cy, 15.0f, RGBA8(20, 20, 20, 165));
    vita2d_draw_line(exp_cx - 4.5f, top_cy + 4.5f, exp_cx + 4.5f, top_cy - 4.5f, RGBA8(255, 255, 255, 255));
    vita2d_draw_line(exp_cx + 1.0f, top_cy - 4.5f, exp_cx + 4.5f, top_cy - 4.5f, RGBA8(255, 255, 255, 255));
    vita2d_draw_line(exp_cx + 4.5f, top_cy - 4.5f, exp_cx + 4.5f, top_cy - 1.0f, RGBA8(255, 255, 255, 255));
    vita2d_draw_line(exp_cx - 4.5f, top_cy + 1.0f, exp_cx - 4.5f, top_cy + 4.5f, RGBA8(255, 255, 255, 255));
    vita2d_draw_line(exp_cx - 4.5f, top_cy + 4.5f, exp_cx - 1.0f, top_cy + 4.5f, RGBA8(255, 255, 255, 255));

    /* Indicador de estado de carga o error sobre el Short */
    if (player_error_msg[0] != '\0' || st == VPLAYER_ERROR) {
        draw_rounded_rectangle(vx + 16.0f, vy + 210.0f, vw - 32.0f, 92.0f, 10.0f, RGBA8(18, 18, 22, 240));
        draw_rounded_outline(vx + 16.0f, vy + 210.0f, vw - 32.0f, 92.0f, 10.0f, 1.5f, RGBA8(220, 45, 55, 255));
        draw_text(vx + 32.0f, vy + 242.0f, RGBA8(255, 255, 255, 255), 0.60f, i18n_str(STR_ERR_SHORT));
        draw_text_with_buttons(vx + 32.0f, vy + 278.0f, RGBA8(200, 205, 215, 255), 0.50f, i18n_str(STR_RETRY_NEXT));
    } else if (player_state == 1 || st == VPLAYER_BUFFERING || video_player_is_rebuffering()) {
        const char *sp_lbl = (player_state == 1 || st == VPLAYER_BUFFERING || !video_player_has_frame())
            ? i18n_str(STR_LOADING_SHORT) : i18n_str(STR_PLAYER_LOADING_BUFFER);
        draw_loading_spinner(vx + vw * 0.5f, vy + vh * 0.5f - 10.0f, 22.0f, 5.5f, sp_lbl);
    }

    /* Barra de progreso roja en el borde inferior del marco vertical (duracion real fija, sin saltos) */
    float prog = compute_short_progress(v);
    vita2d_draw_rectangle(vx + 8.0f, vy + vh - 4.0f, vw - 16.0f, 3.0f, RGBA8(90, 90, 90, 170));
    if (prog > 0.0f) {
        vita2d_draw_rectangle(vx + 8.0f, vy + vh - 4.0f, (vw - 16.0f) * prog, 3.0f, RGBA8(255, 15, 35, 255));
    }

    /* 4. Bloque Inferior Izquierdo: Avatar + @canal + Pildora Suscribirse + Titulo + Pildora Audio */
    const char *raw_ch = (player_video_author[0]) ? player_video_author : (v->channel[0] ? v->channel : "YouTube");
    char handle_str[32];
    if (raw_ch[0] == '@') {
        shorten_title(raw_ch, handle_str, 16);
    } else {
        char tmp_h[28];
        shorten_title(raw_ch, tmp_h, 14);
        /* Quitar espacios para estilo @handle */
        for (int i = 0; tmp_h[i]; i++) {
            if (tmp_h[i] == ' ') tmp_h[i] = '_';
            else tmp_h[i] = (char)tolower((unsigned char)tmp_h[i]);
        }
        snprintf(handle_str, sizeof(handle_str), "@%s", tmp_h);
    }

    float info_x = 62.0f;
    float av_cx = info_x + 14.0f;
    float av_cy = 418.0f;
    char ch_init[5];
    first_letter(raw_ch[0] == '@' && raw_ch[1] ? raw_ch + 1 : raw_ch, "C", ch_init);
    if (player_author_avatar_tex) {
        float tw = (float)vita2d_texture_get_width(player_author_avatar_tex);
        float th = (float)vita2d_texture_get_height(player_author_avatar_tex);
        if (tw > 0.0f && th > 0.0f) {
            vita2d_draw_texture_scale(player_author_avatar_tex, av_cx - 13.0f, av_cy - 13.0f,
                                      26.0f / tw, 26.0f / th);
            draw_rounded_corner_mask(av_cx - 13.0f, av_cy - 13.0f, 26.0f, 26.0f, 13.0f,
                                     RGBA8(15, 15, 15, 255));
        }
    } else {
        vita2d_draw_fill_circle(av_cx, av_cy, 13.0f, RGBA8(65, 115, 195, 255));
        draw_text(av_cx - 4.5f, av_cy + 5.0f, RGBA8(255, 255, 255, 255), 0.56f, ch_init);
    }

    draw_text(info_x + 32.0f, av_cy + 5.0f, RGBA8(255, 255, 255, 255), 0.54f, handle_str);

    /* Boton Pildora i18n_str(STR_PLAYER_SUBSCRIBE) / i18n_str(STR_PLAYER_SUBSCRIBED) */
    float sub_x = 204.0f;
    float sub_y = 403.0f;
    float sub_w = (float)text_width(0.52f, player_is_subscribed ? i18n_str(STR_PLAYER_SUBSCRIBED)
                                                               : i18n_str(STR_PLAYER_SUBSCRIBE)) + 28.0f;
    float sub_h = 28.0f;
    s_short_sub_pill_end = sub_x + sub_w;
    int sub_focused = (!sidebar_active && !shorts_show_comments && shorts_focus_btn == SHORTS_BTN_SUBSCRIBE);
    unsigned int sub_bg = player_is_subscribed ? RGBA8(45, 45, 52, 255) : RGBA8(245, 245, 245, 255);
    unsigned int sub_fg = player_is_subscribed ? RGBA8(240, 240, 245, 255) : RGBA8(15, 15, 15, 255);
    draw_rounded_rectangle(sub_x, sub_y, sub_w, sub_h, 14.0f, sub_bg);
    if (sub_focused) {
        draw_rounded_outline(sub_x - 2.0f, sub_y - 2.0f, sub_w + 4.0f, sub_h + 4.0f, 16.0f, 2.5f,
                             RGBA8(255, 35, 55, 255));
    }
    draw_text(sub_x + 14.0f,
              sub_y + 19.0f, sub_fg, 0.52f,
              player_is_subscribed ? i18n_str(STR_PLAYER_SUBSCRIBED) : i18n_str(STR_PLAYER_SUBSCRIBE));

    /* Titulo del Short en 2 lineas blancas en negrita */
    const char *full_title = v->title[0] ? v->title : "YouTube Short";
    char line1[38] = {0};
    char line2[38] = {0};
    size_t tlen = strlen(full_title);
    if (tlen <= 32) {
        snprintf(line1, sizeof(line1), "%s", full_title);
    } else {
        size_t split = 32;
        while (split > 16 && full_title[split] != ' ') split--;
        if (full_title[split] != ' ') split = 32;
        memcpy(line1, full_title, split);
        line1[split] = '\0';
        const char *rem = full_title + split;
        while (*rem == ' ') rem++;
        shorten_title(rem, line2, 34);
    }
    draw_text(info_x, 452.0f, RGBA8(255, 255, 255, 255), 0.58f, line1);
    if (line2[0]) {
        draw_text(info_x, 472.0f, RGBA8(255, 255, 255, 255), 0.58f, line2);
    }

    /* Pildora oscura inferior con icono Play y descripcion/hashtags */
    float pill_y = 486.0f;
    draw_rounded_rectangle(info_x, pill_y, 264.0f, 28.0f, 8.0f, RGBA8(32, 32, 32, 235));
    draw_ui_icon(UI_ICON_PLAY, info_x + 13.0f, pill_y + 14.0f, 11.0f, RGBA8(255, 255, 255, 255));
    char tag_line[42];
    snprintf(tag_line, sizeof(tag_line), "%s #shorts #viral", raw_ch);
    char short_tag[34];
    shorten_title(tag_line, short_tag, sizeof(short_tag));
    draw_text(info_x + 22.0f, pill_y + 19.0f, RGBA8(225, 225, 225, 255), 0.48f, short_tag);

    /* 5. Columna Vertical Derecha de Acciones (Like, Dislike, Comentarios, Compartir, Avatar) */
    const float act_cx = 656.0f;
    const float act_r  = 21.0f;

    /* 5.1 Boton Like */
    float lk_cy = 220.0f;
    int lk_foc = (!sidebar_active && !shorts_show_comments && shorts_focus_btn == SHORTS_BTN_LIKE);
    vita2d_draw_fill_circle(act_cx, lk_cy, act_r,
                            lk_foc ? RGBA8(255, 255, 255, 255) : RGBA8(38, 38, 38, 235));
    unsigned int lk_col = (player_like_state == 1)
        ? RGBA8(255, 35, 65, 255)
        : (lk_foc ? RGBA8(15, 15, 15, 255) : RGBA8(245, 245, 245, 255));
    draw_ui_icon((player_like_state == 1) ? UI_ICON_CORAZON : UI_ICON_CORAZON_LINEAS,
                 act_cx, lk_cy, 20.0f, lk_col);
    draw_text_centered(act_cx, lk_cy + 35.0f, RGBA8(235, 235, 235, 255), 0.48f, likes_text());

    /* 5.2 Boton Dislike */
    float dk_cy = 290.0f;
    int dk_foc = (!sidebar_active && !shorts_show_comments && shorts_focus_btn == SHORTS_BTN_DISLIKE);
    vita2d_draw_fill_circle(act_cx, dk_cy, act_r,
                            dk_foc ? RGBA8(255, 255, 255, 255) : RGBA8(38, 38, 38, 235));
    unsigned int dk_col = (player_like_state == -1)
        ? RGBA8(255, 65, 85, 255)
        : (dk_foc ? RGBA8(15, 15, 15, 255) : RGBA8(245, 245, 245, 255));
    draw_ui_icon((player_like_state == -1) ? UI_ICON_NO_ME_GUSTA : UI_ICON_NO_ME_GUSTA_LINEAS,
                 act_cx, dk_cy, 20.0f, dk_col);
    draw_text_centered(act_cx, dk_cy + 35.0f, RGBA8(225, 225, 225, 255), 0.44f, i18n_str(STR_DISLIKE));

    /* 5.3 Boton Comentarios */
    float cm_cy = 360.0f;
    int cm_foc = (!sidebar_active && !shorts_show_comments && shorts_focus_btn == SHORTS_BTN_COMMENTS);
    vita2d_draw_fill_circle(act_cx, cm_cy, act_r,
                            cm_foc ? RGBA8(255, 255, 255, 255) : RGBA8(38, 38, 38, 235));
    unsigned int cm_col = cm_foc ? RGBA8(15, 15, 15, 255) : RGBA8(245, 245, 245, 255);
    draw_ui_icon((shorts_show_comments || cm_foc) ? UI_ICON_COMENTARIO : UI_ICON_COMENTARIO_LINEAS,
                 act_cx, cm_cy, 20.0f, cm_col);
    draw_text_centered(act_cx, cm_cy + 35.0f, RGBA8(235, 235, 235, 255), 0.48f, comments_text());

    /* 5.4 Boton Compartir / Pantalla Completa */
    float sh_cy = 430.0f;
    int sh_foc = (!sidebar_active && !shorts_show_comments && shorts_focus_btn == SHORTS_BTN_SHARE);
    vita2d_draw_fill_circle(act_cx, sh_cy, act_r,
                            sh_foc ? RGBA8(255, 255, 255, 255) : RGBA8(38, 38, 38, 235));
    unsigned int sh_col = sh_foc ? RGBA8(15, 15, 15, 255) : RGBA8(245, 245, 245, 255);
    draw_ui_icon(UI_ICON_COMPARTIR_LINEAS, act_cx, sh_cy, 20.0f, sh_col);
    draw_text_centered(act_cx, sh_cy + 35.0f, RGBA8(225, 225, 225, 255), 0.46f, i18n_str(STR_SHARE));

    /* 5.5 Insignia cuadrada del canal abajo de la columna */
    if (player_author_avatar_tex) {
        float tw = (float)vita2d_texture_get_width(player_author_avatar_tex);
        float th = (float)vita2d_texture_get_height(player_author_avatar_tex);
        if (tw > 0.0f && th > 0.0f) {
            vita2d_draw_texture_scale(player_author_avatar_tex, act_cx - 17.0f, 478.0f, 34.0f / tw, 34.0f / th);
            draw_rounded_corner_mask(act_cx - 17.0f, 478.0f, 34.0f, 34.0f, 8.0f, RGBA8(15, 15, 15, 255));
        }
    } else {
        draw_rounded_rectangle(act_cx - 17.0f, 478.0f, 34.0f, 34.0f, 8.0f, RGBA8(45, 95, 175, 255));
        draw_text(act_cx - 5.0f, 501.0f, RGBA8(255, 255, 255, 255), 0.64f, ch_init);
    }
    draw_rounded_outline(act_cx - 17.0f, 478.0f, 34.0f, 34.0f, 8.0f, 1.5f, RGBA8(220, 220, 220, 200));

    /* 6. Boton Circular Derecho con Flecha Abajo (↓ Siguiente Short) o Panel de Comentarios */
    if (shorts_show_comments) {
        float px = 638.0f, py = 18.0f, pw = 308.0f, ph = 508.0f;
        draw_rounded_rectangle(px, py, pw, ph, 14.0f, RGBA8(22, 22, 26, 250));
        draw_rounded_outline(px, py, pw, ph, 14.0f, 1.5f, RGBA8(65, 65, 75, 255));

        draw_text(px + 18.0f, py + 32.0f, RGBA8(255, 255, 255, 255), 0.68f, i18n_str(STR_PLAYER_COMMENTS));
        draw_hint_right(px + pw - 12.0f, py + 32.0f, RGBA8(180, 180, 190, 255), 0.48f, i18n_str(STR_CLOSE_BTN));
        vita2d_draw_rectangle(px + 14.0f, py + 44.0f, pw - 28.0f, 1.0f, RGBA8(55, 55, 65, 255));

        if (shorts_meta_state == 1 && shorts_comment_count == 0) {
            draw_text(px + 55.0f, py + 240.0f, RGBA8(200, 200, 210, 255), 0.58f, i18n_str(STR_PLAYER_COMMENTS_LOADING));
        } else if (shorts_comment_count == 0) {
            const char *none = i18n_str(STR_PLAYER_COMMENTS_EMPTY);
            draw_text(px + (pw - (float)text_width(0.58f, none)) * 0.5f, py + 240.0f,
                      RGBA8(200, 200, 210, 255), 0.58f, none);
        } else {
            unsigned int max_vis = 4;
            for (unsigned int i = 0; i < max_vis && (shorts_comment_scroll + i) < shorts_comment_count; i++) {
                const YoutubeComment *c = &shorts_comments[shorts_comment_scroll + i];
                float cy = py + 60.0f + (float)i * 104.0f;

                draw_rounded_rectangle(px + 12.0f, cy, pw - 24.0f, 94.0f, 10.0f, RGBA8(32, 32, 38, 255));
                vita2d_draw_fill_circle(px + 28.0f, cy + 20.0f, 10.0f, RGBA8(120, 75, 165, 255));

                char auth_short[28];
                shorten_title(c->author[0] ? c->author : "@user", auth_short, sizeof(auth_short));
                draw_text(px + 44.0f, cy + 24.0f, RGBA8(200, 205, 220, 255), 0.50f, auth_short);

                draw_wrapped_lines(px + 20.0f, cy + 48.0f, 20.0f, pw - 56.0f, 0.52f,
                                   RGBA8(245, 245, 250, 255), c->text, 2, 0);

                char lk_badge[32];
                snprintf(lk_badge, sizeof(lk_badge), "%s: %s", i18n_str(STR_LIKES_WORD), c->likes[0] ? c->likes : "0");
                draw_text(px + 20.0f, cy + 86.0f, RGBA8(150, 155, 165, 255), 0.44f, lk_badge);
            }
        }
        draw_text_with_buttons(px + 22.0f, py + ph - 12.0f, RGBA8(150, 150, 160, 255), 0.44f,
                               i18n_str(STR_MORE_COMMENTS));
    } else {
        float nav_cx = 912.0f;
        float nav_cy = 278.0f;
        vita2d_draw_fill_circle(nav_cx, nav_cy, 22.0f, RGBA8(38, 38, 38, 235));
        /* Flecha hacia abajo (↓) */
        vita2d_draw_line(nav_cx, nav_cy - 8.0f, nav_cx, nav_cy + 8.0f, RGBA8(255, 255, 255, 255));
        vita2d_draw_line(nav_cx + 1.0f, nav_cy - 8.0f, nav_cx + 1.0f, nav_cy + 8.0f, RGBA8(255, 255, 255, 255));
        vita2d_draw_line(nav_cx - 6.0f, nav_cy + 2.0f, nav_cx, nav_cy + 8.0f, RGBA8(255, 255, 255, 255));
        vita2d_draw_line(nav_cx + 6.0f, nav_cy + 2.0f, nav_cx, nav_cy + 8.0f, RGBA8(255, 255, 255, 255));
    }

    if (player_show_channel_card) {
        draw_channel_popup_card();
    }
}

static void draw_setting_row(float x, float y, float w, int selected, int focused)
{
    draw_rounded_rectangle(x, y, w, SETTINGS_ROW_H, 8.0f,
                           selected ? RGBA8(48, 48, 48, 255) : RGBA8(28, 28, 28, 255));
    if (focused) {
        draw_rounded_outline(x - 2.0f, y - 2.0f, w + 4.0f, SETTINGS_ROW_H + 4.0f, 10.0f, 2.0f,
                             RGBA8(255, 255, 255, 255));
    }
}

static void setting_texts(Setting setting, const char **label, char *value, size_t size)
{
    const char *text = "";
    I18nStrId id = STR_SET_QUALITY;
    switch (setting) {
    case SETTING_QUALITY:
        text = youtube_quality_label();
        break;
    case SETTING_AUTOPLAY:
        id = STR_SET_AUTOPLAY;
        text = i18n_str(youtube_autoplay() ? STR_YES : STR_NO);
        break;
    case SETTING_LANGUAGE:
        *label = i18n_str(STR_SET_LANGUAGE);
        i18n_format_setting_value(value, size);
        return;
    case SETTING_REGION:
        id = STR_SET_REGION;
        text = youtube_region_setting_label();
        break;
    case SETTING_CLOCK:
        id = STR_SET_CLOCK;
        text = i18n_str(youtube_clock_24h() ? STR_SET_CLOCK_24 : STR_SET_CLOCK_12);
        break;
    case SETTING_LEFT_HANDED:
        id = STR_SET_LEFT_HANDED;
        text = i18n_str(youtube_left_handed() ? STR_YES : STR_NO);
        break;
    case SETTING_LEFT_KEYBOARD:
        id = STR_SET_LEFT_KEYBOARD;
        text = i18n_str(youtube_left_keyboard() ? STR_YES : STR_NO);
        break;
    case SETTING_REAR_TOUCH:
        id = STR_SET_REAR_TOUCH;
        text = i18n_str(youtube_rear_touch() ? STR_YES : STR_NO);
        break;
    }
    *label = i18n_str(id);
    snprintf(value, size, "%s", text);
}

static void draw_settings(void)
{
    const unsigned int white = RGBA8(255, 255, 255, 255), grey = RGBA8(185, 190, 200, 255);
    draw_text(76.0f, 74.0f, white, 0.85f, i18n_str(STR_SET_TITLE));

    for (unsigned int i = 0; i < SETTINGS_GROUPS; ++i) {
        float y = SETTINGS_TOP + (float)i * SETTINGS_PITCH;
        int selected = settings_group == i;
        draw_setting_row(SETTINGS_LEFT_X, y, SETTINGS_LEFT_W, selected,
                         selected && !settings_in_group && !sidebar_active);
        draw_text(SETTINGS_LEFT_X + 18.0f, y + 31.0f, selected ? white : grey, 0.74f,
                  i18n_str(settings_groups[i].title));
    }
    vita2d_draw_rectangle(337.0f, SETTINGS_TOP, 1.0f, 380.0f, RGBA8(48, 48, 48, 255));

    if (settings_group == SETTINGS_ACCOUNT) {
        float cx = SETTINGS_RIGHT_X + SETTINGS_RIGHT_W * 0.5f;
        char name[96], fitted[96];
        const char *state = i18n_str(youtube_is_logged_in() ? STR_SET_ACCOUNT_CONNECTED
                                                            : STR_SET_ACCOUNT_SIGNIN);
        draw_account_picture(cx, 210.0f, 60.0f, RGBA8(15, 15, 15, 255));
        if (youtube_is_logged_in()) {
            account_name(name, sizeof(name));
            text_fit(0.95f, name, SETTINGS_RIGHT_W - 40.0f, fitted, sizeof(fitted));
            draw_text(cx - (float)text_width(0.95f, fitted) * 0.5f, 312.0f, white, 0.95f, fitted);
        }
        draw_text(cx - (float)text_width(0.70f, state) * 0.5f, 344.0f, grey, 0.70f, state);
        return;
    }
    for (unsigned int i = 0; i < settings_groups[settings_group].count; ++i) {
        float y = SETTINGS_TOP + (float)i * SETTINGS_PITCH;
        int focused = settings_in_group && selected_setting == i && !sidebar_active;
        const char *label = "";
        char value[64];
        setting_texts(settings_groups[settings_group].settings[i], &label, value, sizeof(value));
        draw_setting_row(SETTINGS_RIGHT_X, y, SETTINGS_RIGHT_W, focused, focused);
        draw_text(SETTINGS_RIGHT_X + 18.0f, y + 31.0f, white, 0.74f, label);
        draw_text(SETTINGS_RIGHT_X + SETTINGS_RIGHT_W - 18.0f - (float)text_width(0.72f, value),
                  y + 31.0f, focused ? white : grey, 0.72f, value);
    }
    draw_text(SETTINGS_RIGHT_X, 497.0f, RGBA8(140, 140, 140, 255), 0.60f,
              i18n_str(STR_SET_SAVED_AUTO));
}

static void draw_clock(void)
{
    SceDateTime now;
    char text[16];
    if (sceRtcGetCurrentClockLocalTime(&now) < 0) return;
    if (youtube_clock_24h()) {
        snprintf(text, sizeof(text), "%02u:%02u", now.hour % 24u, now.minute % 60u);
    } else {
        unsigned int hour = now.hour % 12u;
        snprintf(text, sizeof(text), "%u:%02u %s", hour ? hour : 12u, now.minute % 60u,
                 now.hour < 12 ? "AM" : "PM");
    }
    draw_text(480.0f - (float)text_width(0.85f, text) * 0.5f, 35.0f,
              RGBA8(235, 235, 235, 255), 0.85f, text);
}

/* Charge of the battery in the bottom right corner; green while charging. */
static void draw_battery(void)
{
    static int percent = -1, charging;
    static unsigned int checked_at;
    if (percent < 0 || anim_tick - checked_at >= 120) {
        percent = scePowerGetBatteryLifePercent();
        charging = scePowerIsBatteryCharging();
        checked_at = anim_tick;
    }
    if (percent < 0 || percent > 100) return;       /* there is none */

    const float x = 908.0f, y = 517.0f, w = 30.0f, h = 15.0f;
    unsigned int frame = RGBA8(170, 170, 170, 255);
    unsigned int fill = charging ? RGBA8(80, 200, 110, 255)
        : percent <= 20 ? RGBA8(235, 70, 60, 255) : RGBA8(215, 215, 215, 255);
    vita2d_draw_rectangle(x, y, w, 2.0f, frame);
    vita2d_draw_rectangle(x, y + h - 2.0f, w, 2.0f, frame);
    vita2d_draw_rectangle(x, y + 2.0f, 2.0f, h - 4.0f, frame);
    vita2d_draw_rectangle(x + w - 2.0f, y + 2.0f, 2.0f, h - 4.0f, frame);
    vita2d_draw_rectangle(x + w, y + 4.0f, 3.0f, h - 8.0f, frame);
    float level = (w - 8.0f) * (float)percent / 100.0f;
    if (level < 2.0f) level = 2.0f;
    vita2d_draw_rectangle(x + 4.0f, y + 4.0f, level, h - 8.0f, fill);
}

void home_draw(void)
{
    s_spinner_tick++;
    vita2d_draw_rectangle(0, 0, 960, 544, RGBA8(15, 15, 15, 255));

    if (startup_worker_state == 1 && online_video_count == 0 && loaded_feed_view < 0) {
        static const char *dots_suffix[3] = { ".", "..", "..." };
        unsigned int dot = (startup_frame / 8) % 3;
        char load_full[64];
        char load_cur[64];
        snprintf(load_full, sizeof(load_full), "%s...", i18n_str(STR_LOADING_WORD));
        snprintf(load_cur, sizeof(load_cur), "%s%s", i18n_str(STR_LOADING_WORD), dots_suffix[dot]);

        vita2d_draw_rectangle(0, 0, 960, 544, RGBA8(15, 15, 15, 255));

        draw_splash_logo();

        /* Texto animado de carga centrado abajo en el idioma activo */
        float load_scale = 0.75f;
        float load_w = (float)text_width(load_scale, load_full);
        float load_x = (960.0f - load_w) * 0.5f;
        draw_text(load_x, 364.0f, RGBA8(185, 188, 198, 255),
                  load_scale, load_cur);
        return;
    }

    if (account_view) {
        draw_account_view();
        if (keyboard_active) {
            draw_keyboard();
        }
        return;
    }

    if (keyboard_active && keyboard_target == 0) {
        draw_search_view();
        return;
    }

    if (player_active) {
        draw_player_screen();
        draw_autoplay();
        draw_player_notice();
        return;
    }

    if (channel_shorts_active) {
        draw_shorts_view();
        draw_player_notice();
        return;
    }

    if (channel_view_active) {
        draw_channel_view();
        return;
    }

    /* Vista exclusiva vertical para Shorts (active_view == 1) */
    if (active_view == 1 && !search_results_active) {
        draw_shorts_view();
        draw_player_notice();
        return;
    }

    /* 1. Header estilo YouTube TV: Avatar + Pildora Buscar + Logo YouTube */
    draw_header_avatar();
    draw_clock();

    unsigned int pill_bg = keyboard_active ? RGBA8(245, 245, 245, 255) : RGBA8(38, 38, 38, 255);
    unsigned int pill_fg = keyboard_active ? RGBA8(15, 15, 15, 255) : RGBA8(210, 210, 210, 255);
    draw_rounded_rectangle(52.0f, 10.0f, 210.0f, 32.0f, 16.0f, pill_bg);
    if (sidebar_active && selected_sidebar == SIDEBAR_SEARCH) {
        draw_rounded_outline(49.0f, 7.0f, 216.0f, 38.0f, 19.0f, 3.0f, RGBA8(255, 255, 255, 255));
    }

    draw_ui_icon(UI_ICON_BUSCAR, 70.0f, 26.0f, 14.0f, pill_fg);
    draw_text(85.0f, 32.0f, pill_fg, 0.65f,
              search_label[0] != 0 && search_kind == LIST_OF_SEARCH
                  ? search_label : i18n_str(STR_SEARCH_PLACEHOLDER));

    /* logo and name, right-aligned and centred on the search pill */
    float name_x = 940.0f - (float)text_width(0.95f, "VitaTube");
    draw_logo(s_logo, name_x - 29.0f, 26.0f);
    draw_text(name_x, 36.0f, RGBA8(255, 255, 255, 255), 0.95f, "VitaTube");

    /* 2. Barra lateral (Sidebar): Iconos PNG limpios (solido activo, lineas inactivo) */
    for (unsigned int slot = 0; slot < SIDEBAR_ITEMS; ++slot) {
        unsigned int i = sidebar_order[slot];
        float y = sidebar_slot_y(slot);
        unsigned int is_item_active = ((sidebar_active && i == selected_sidebar) ||
                                       (!sidebar_active && i == sidebar_current()));

        if (sidebar_active && i == selected_sidebar) {
            draw_rounded_rectangle(3.0f, y - 23.0f, 50.0f, 46.0f, 23.0f, RGBA8(255, 255, 255, 35));
        }

        unsigned int icon_color = is_item_active ? RGBA8(255, 255, 255, 255) : RGBA8(160, 160, 160, 190);
        draw_sidebar_icon(i, y, icon_color, (int)is_item_active);
    }

    if (search_results_active && search_kind != LIST_OF_SEARCH) {
        char title[128];
        text_fit(0.85f, search_label, 780.0f, title, sizeof(title));
        draw_text(76.0f, 74.0f, RGBA8(255, 255, 255, 255), 0.85f, title);
        if (search_kind == LIST_OF_CHANNELS && search_video_count > 0) {
            char count[16];
            snprintf(count, sizeof(count), "%u", search_video_count);
            draw_text(90.0f + (float)text_width(0.85f, title), 74.0f,
                      RGBA8(170, 170, 170, 255), 0.65f, count);
        }
    } else if (search_results_active) {
        draw_text(76.0f, 74.0f, RGBA8(255, 255, 255, 255), 0.85f,
                  i18n_str(STR_SEARCH_RESULTS));
        draw_text(320.0f, 74.0f, RGBA8(170, 170, 170, 255), 0.65f,
                  search_label);
    } else if (active_view == 5) {
        draw_settings();
    } else {
        const char *view_title = active_view == 1 ? i18n_str(STR_NAV_SHORTS)
            : active_view == 2 ? i18n_str(STR_NAV_TRENDING)
            : active_view == 3 ? i18n_str(STR_NAV_SUBSCRIPTIONS)
            : active_view == 4 ? i18n_str(STR_NAV_LIBRARY)
            : i18n_str(STR_NAV_HOME);
        draw_text(76.0f, 74.0f, RGBA8(255, 255, 255, 255), 0.85f, view_title);
        if (active_view == 0) {
            char region_text[40];
            snprintf(region_text, sizeof(region_text), i18n_str(STR_REGION_FMT),
                     youtube_region());
            draw_text(740.0f, 74.0f, RGBA8(160, 160, 160, 255), 0.60f,
                      region_text);
        }
    }

    if (active_view != 5) {
        unsigned int total_active = search_results_active ? search_video_count :
            (active_view == 3 ? subs_video_count :
            (active_view == 4 ? history_count() : online_video_count));

        if (search_results_active && search_kind != LIST_OF_SEARCH && search_video_count == 0) {
            if (search_worker_state == 0) {
                const char *text = i18n_str(!youtube_is_logged_in() ? STR_NEED_LOGIN
                                            : search_list_failed ? STR_LIST_FAILED : STR_LIST_EMPTY);
                draw_text(510.0f - (float)text_width(0.80f, text) * 0.5f, 270.0f,
                          RGBA8(235, 238, 245, 255), 0.80f, text);
            }
        } else if (active_view == 3 && !search_results_active && !youtube_has_subscriptions()) {
            draw_text(200, 250, RGBA8(235, 238, 245, 255), 0.88f,
                      i18n_str(STR_SUBS_EMPTY_TITLE));
            draw_text_with_buttons(200, 285, RGBA8(160, 163, 175, 255), 0.68f,
                      i18n_str(STR_SUBS_EMPTY_SUB));
        } else if (active_view == 3 && !search_results_active && subs_worker_state == 1) {
            draw_text(330, 260, RGBA8(235, 238, 245, 255), 0.90f,
                      i18n_str(STR_SUBS_LOADING));
        } else if (active_view == 3 && !search_results_active && subs_worker_state != 1 && subs_video_count == 0) {
            draw_text(220, 260, RGBA8(235, 238, 245, 255), 0.88f,
                      i18n_str(STR_SUBS_NO_VIDEOS_TITLE));
            draw_text(220, 295, RGBA8(160, 163, 175, 255), 0.68f,
                      i18n_str(STR_SUBS_NO_VIDEOS_SUB));
        } else if (active_view == 4 && !search_results_active && history_count() == 0) {
            draw_text(260, 260, RGBA8(235, 238, 245, 255), 0.90f,
                      i18n_str(STR_HIST_EMPTY_TITLE));
            draw_text(220, 295, RGBA8(160, 163, 175, 255), 0.70f,
                      i18n_str(STR_HIST_EMPTY_SUB));
        } else {
            vita2d_enable_clipping();
            vita2d_set_clip_rectangle(56, (int)GRID_TOP, 946, (int)GRID_BOTTOM);
            unsigned int rows = total_active ? grid_rows() : CARD_ROWS;
            for (unsigned int row = 0; row < rows; ++row) {
                float y = grid_row_y(row);
                if (y > GRID_BOTTOM || y + grid_pitch_y() < GRID_TOP) continue;
                for (unsigned int column = 0; column < grid_columns(); ++column) {
                    draw_card(row, column);
                }
            }
            if (shelf_exists() && shelf_top() < GRID_BOTTOM &&
                shelf_top() + SHELF_BLOCK_H > GRID_TOP) {
                draw_home_shorts_shelf();
            }

            vita2d_disable_clipping();

            /* Barra de desplazamiento vertical (Scrollbar) */
            float limit = scroll_limit();
            if (channel_list_shown()) {
                draw_letter_bar();
            } else if (limit > 0.0f) {
                const float track_x = 948.0f;
                const float track_y = 88.0f;
                const float track_h = 410.0f;
                float thumb_h = track_h * GRID_VIEW_H / (limit + GRID_VIEW_H);
                if (thumb_h < 30.0f) thumb_h = 30.0f;
                float progress = scroll_px / limit;
                if (progress > 1.0f) progress = 1.0f;
                float thumb_y = track_y + progress * (track_h - thumb_h);

                draw_rounded_rectangle(track_x, track_y, 4.0f, track_h, 2.0f, RGBA8(30, 30, 30, 200));
                draw_rounded_rectangle(track_x, thumb_y, 4.0f, thumb_h, 2.0f, RGBA8(150, 150, 150, 220));
            }
        }
    }

    if (active_view == 5) {
        draw_text_with_buttons(76, 530, RGBA8(130, 130, 130, 255), 0.52f,
                               i18n_str(STR_HINT_SETTINGS));
    } else if (active_view == 3 && !search_results_active && !youtube_has_subscriptions()) {
        draw_text_with_buttons(76, 530, RGBA8(130, 130, 130, 255), 0.52f,
                               i18n_str(STR_HINT_SUBS_LOGIN));
    } else if (active_view == 4 && !search_results_active) {
        draw_text_with_buttons(76, 530, RGBA8(130, 130, 130, 255), 0.52f,
                               i18n_str(STR_HINT_HISTORY));
    } else {
        float w = draw_text_with_buttons(76, 530, RGBA8(130, 130, 130, 255), 0.52f,
                                         i18n_str(STR_HINT_MAIN));
        if (channel_list_shown()) {
            draw_text_with_buttons(94.0f + w, 530, RGBA8(130, 130, 130, 255), 0.52f, "[L] [R] A-Z");
        }
    }
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(676, 508, 898, 544);
    draw_text_with_buttons(680, 530, RGBA8(140, 140, 140, 255), 0.52f, status_message);
    vita2d_disable_clipping();
    draw_battery();

    if (search_results_active && !keyboard_active && !search_worker_cancel &&
        (search_kind == LIST_OF_SEARCH || search_worker_state == 1) &&
        (search_worker_state == 1 || search_worker_state == 3 ||
         search_worker_state == 4 || search_worker_state == 5 ||
         search_worker_state == 6 || search_worker_state == 7 ||
         search_worker_state == 8)) {
        vita2d_draw_rectangle(335, 235, 290, 70,
                              RGBA8(35, 38, 48, 235));
        draw_text(365, 278, RGBA8(245, 245, 248, 255), 0.76f,
                  search_kind != LIST_OF_SEARCH ? i18n_str(STR_LOADING_WORD)
                  : search_worker_state == 1
                      ? i18n_str(STR_SEARCH_SEARCHING) : i18n_str(STR_SEARCH_LOADING_THUMBS));
    }

    if (keyboard_active) {
        draw_keyboard();
    }

    if (list_popup) {
        draw_list_popup();
    }
}

void home_shutdown(void)
{
    save_resume_position();
    log_event("home_shutdown");
    flush_watch_progress();
    clear_player_subtitles();
    save_recent_searches();
    stop_oauth_worker();
    video_player_close();
    if (suggestions_thread >= 0) {
        suggestions_worker_state = -2;
        sceKernelWaitThreadEnd(suggestions_thread, NULL, NULL);
        sceKernelDeleteThread(suggestions_thread);
        suggestions_thread = -1;
    }
    if (startup_thread >= 0) {
        startup_worker_cancel = 1;
        startup_worker_state = -2;
        sceKernelWaitThreadEnd(startup_thread, NULL, NULL);
        sceKernelDeleteThread(startup_thread);
        startup_thread = -1;
    }
    if (search_thread >= 0) {
        search_worker_cancel = 1;
        search_worker_state = -2;
        sceKernelWaitThreadEnd(search_thread, NULL, NULL);
        sceKernelDeleteThread(search_thread);
        search_thread = -1;
    }
    if (subs_thread >= 0) {
        subs_worker_cancel = 1;
        subs_worker_state = -2;
        sceKernelWaitThreadEnd(subs_thread, NULL, NULL);
        sceKernelDeleteThread(subs_thread);
        subs_thread = -1;
    }
    if (history_thread >= 0) {
        history_worker_cancel = 1;
        history_worker_state = -2;
        sceKernelWaitThreadEnd(history_thread, NULL, NULL);
        sceKernelDeleteThread(history_thread);
        history_thread = -1;
    }
    if (shorts_meta_thread >= 0) {
        shorts_meta_state = -2;
        sceKernelWaitThreadEnd(shorts_meta_thread, NULL, NULL);
        sceKernelDeleteThread(shorts_meta_thread);
        shorts_meta_thread = -1;
    }
    if (shorts_prefetch_thread >= 0) {
        sceKernelWaitThreadEnd(shorts_prefetch_thread, NULL, NULL);
        sceKernelDeleteThread(shorts_prefetch_thread);
        shorts_prefetch_thread = -1;
    }
    if (home_more_thread >= 0) {
        sceKernelWaitThreadEnd(home_more_thread, NULL, NULL);
        sceKernelDeleteThread(home_more_thread);
        home_more_thread = -1;
    }
    if (s_ping_thread >= 0) {
        sceKernelWaitThreadEnd(s_ping_thread, NULL, NULL);
        sceKernelDeleteThread(s_ping_thread);
        s_ping_thread = -1;
    }
    if (player_thread >= 0) {
        sceKernelWaitThreadEnd(player_thread, NULL, NULL);
        sceKernelDeleteThread(player_thread);
        player_thread = -1;
    }
    ++related_version;
    if (related_thread >= 0) {
        sceKernelWaitThreadEnd(related_thread, NULL, NULL);
        sceKernelDeleteThread(related_thread);
        related_thread = -1;
    }
    free_related_textures();
    stop_channel_worker();
    free_channel_textures();
    clear_thumbnails(online_thumbnails);
    clear_thumbnails(home_shorts_thumbnails);
    clear_thumbnails(search_thumbnails);
    clear_thumbnails(subs_thumbnails);
    clear_thumbnails(history_thumbnails);
    free_author_avatar_texture();
    if (s_phone_ui_tex) {
        vita2d_free_texture(s_phone_ui_tex);
        s_phone_ui_tex = NULL;
    }
    free_button_icons();
    text_shutdown();
}
