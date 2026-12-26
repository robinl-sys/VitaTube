#ifndef YOUTUBE_H
#define YOUTUBE_H

#include "http.h"
#include "../auth/auth.h"

/* What a list entry is (YoutubeVideo.is_channel). A playlist keeps its ID, which
 * is too long for `id`, in `channel` and its number of videos in `published`.
 * The watch history is stored as an array of this struct: do not change its
 * layout. */
enum { YT_ITEM_VIDEO = 0, YT_ITEM_CHANNEL = 1, YT_ITEM_PLAYLIST = 2 };

typedef struct YoutubeVideo {
    char id[32];
    char title[128];
    char thumbnail[512];
    char channel[96];
    char published[48];
    unsigned int duration;
    unsigned long views;
    unsigned short is_live;
    unsigned short is_channel;
} YoutubeVideo;

typedef struct YoutubeComment {
    char author[64];
    char text[256];
    char likes[24];
} YoutubeComment;

/* Of a video, as YouTube writes them; empty where it does not show them. */
typedef struct YoutubeCounts {
    char likes[24];
    char likes_with_own[24];        /* if the account likes the video */
    char comments[24];
} YoutubeCounts;

#define YOUTUBE_MAX_CAPTION_TRACKS 48
#define YOUTUBE_MAX_SUBTITLE_CUES  1500

typedef struct YoutubeCaptionTrack {
    char lang[24];
    char label[64];
    char base_url[1536];
    int is_auto;
    int is_translatable;
} YoutubeCaptionTrack;

typedef struct YoutubeSubtitleCue {
    unsigned int start_ms;
    unsigned int end_ms;
    char text[192];
} YoutubeSubtitleCue;

typedef struct YoutubeChannelBrief {
    char channel_id[48];
    char name[96];
    char handle[64];
    char subscribers[64];
    char avatar_url[512];
} YoutubeChannelBrief;

typedef struct YoutubeChannelPost {
    char id[48];
    char text[384];
    char published[48];
    char likes[24];
    char comments[24];
    char image_url[512];
    int image_count;
} YoutubeChannelPost;

#define CHANNEL_MAX_LIVE   4
#define CHANNEL_MAX_VIDEOS 30
#define CHANNEL_MAX_POSTS  12
#define CHANNEL_MAX_SHORTS 15

typedef struct YoutubeChannelPage {
    char channel_id[48];
    char name[96];
    char handle[64];
    char subscribers[64];
    char description[512];
    char avatar_url[512];
    char banner_url[512];

    YoutubeVideo live_videos[CHANNEL_MAX_LIVE];
    unsigned int live_count;

    YoutubeVideo videos[CHANNEL_MAX_VIDEOS];
    unsigned int video_count;

    YoutubeChannelPost posts[CHANNEL_MAX_POSTS];
    unsigned int post_count;

    YoutubeVideo shorts[CHANNEL_MAX_SHORTS];
    unsigned int shorts_count;
} YoutubeChannelPage;

int youtube_init(void);
void youtube_shutdown(void);

/* OAuth 2.0 Device Flow (Google / YouTube TV) */
AuthSession *youtube_auth_session(void);
int youtube_oauth_start(AuthDeviceCode *out_code);
int youtube_oauth_poll(const AuthDeviceCode *code, volatile int *cancel_flag);

int youtube_is_logged_in(void);
void youtube_logout(void);

/* Consultas a InnerTube (Home, Shorts, Tendencias, Suscripciones, Busqueda) */
int youtube_home(YoutubeVideo *videos, unsigned int capacity);
int youtube_more_home(YoutubeVideo *videos, unsigned int capacity);
int youtube_shorts(YoutubeVideo *videos, unsigned int capacity);
int youtube_more_shorts(YoutubeVideo *videos, unsigned int capacity);
int youtube_trending(YoutubeVideo *videos, unsigned int capacity);
/* The account's channels and playlists, and the videos of a playlist. Each call
 * adds to the list and returns how many entries were added, or -1. `more` holds
 * where to continue: empty for the first call, and empty again at the end. */
#define YOUTUBE_MORE_SIZE 2048
int youtube_subscriptions(YoutubeVideo *items, unsigned int count, unsigned int capacity,
                          char more[YOUTUBE_MORE_SIZE]);
int youtube_subscribed_channels(YoutubeVideo *items, unsigned int capacity);
int youtube_playlists(YoutubeVideo *items, unsigned int count, unsigned int capacity,
                      char more[YOUTUBE_MORE_SIZE]);
int youtube_playlist_videos(const char *playlist_id, YoutubeVideo *items,
                            unsigned int count, unsigned int capacity,
                            char more[YOUTUBE_MORE_SIZE]);
int youtube_search_videos(const char *query, YoutubeVideo *videos, unsigned int capacity);
int youtube_search_shorts(const char *query, YoutubeVideo *videos, unsigned int capacity);

/* Interacciones de canal, likes y comentarios (InnerTube + persistencia local) */
/* Subscriptions of the account, or of this console when not signed in. */
int youtube_is_channel_subscribed(const char *channel_id, const char *channel);
/* Returns whether it is subscribed to now, or -1 if the channel's ID, which the
 * account needs, is not known yet. */
int youtube_toggle_channel_subscription(const char *channel_id, const char *channel);
int youtube_has_subscriptions(void);
/* 1 liked, -1 disliked, 0 neither: of the account if signed in, else kept until
 * the app is closed. */
int youtube_get_video_rating(const char *video_id);
/* Has fetched what the account says about this video: rated, saved. */
void youtube_want_video_marks(const char *video_id);
void youtube_set_video_rating(const char *video_id, int rating);
int youtube_get_comments(const char *video_id,
                         char *out_channel, unsigned int channel_sz,
                         char *out_avatar_url, unsigned int avatar_sz,
                         YoutubeComment *out_comments, unsigned int max_comments);
void youtube_get_last_video_channel(YoutubeChannelBrief *out);
void youtube_get_last_counts(YoutubeCounts *out);
int youtube_get_channel_page(const char *channel_id, const char *channel_name,
                             YoutubeChannelPage *out_page);
void youtube_mark_video_watched(const char *video_id);
int youtube_is_video_watched(const char *video_id);
void youtube_report_watch(const char *video_id);

void youtube_clear_caption_tracks(void);
int youtube_get_caption_tracks(YoutubeCaptionTrack *out, int max_count);
int youtube_fetch_subtitles(const char *base_url,
                            YoutubeSubtitleCue *out_cues,
                            unsigned int max_cues);

int youtube_suggestions(const char *query, char suggestions[][64], unsigned int max_count);
int youtube_select_stream(const char *json, char *url, unsigned int size,
                          unsigned int *quality);
int youtube_get_stream_url(const char *video_id, char *url, unsigned int size);
int youtube_get_stream_urls(const char *video_id,
                            char *video_url, unsigned int video_size,
                            char *audio_url, unsigned int audio_size);
int youtube_get_direct_stream_url(const char *video_id, char *url, unsigned int size);
int youtube_parse_videos(const char *json, YoutubeVideo *videos,
                         unsigned int capacity);
int youtube_download_thumbnail(const YoutubeVideo *video, void *buffer,
                               unsigned int size);
const char *youtube_region(void);
/* Region choices of the settings row; option 0 is "Auto". */
unsigned int youtube_region_count(void);
const char *youtube_region_option_label(unsigned int option);
unsigned int youtube_region_selected(void);
void youtube_select_region(unsigned int option);
const char *youtube_region_setting_label(void);
const char *youtube_username(void);
unsigned int youtube_max_quality(void);
void youtube_set_max_quality(unsigned int quality);
unsigned int youtube_preferred_fps(void);
void youtube_set_preferred_fps(unsigned int fps);
const char *youtube_quality_label(void);
void youtube_cycle_quality(void);
int youtube_autoplay(void);
void youtube_toggle_autoplay(void);
int youtube_rear_touch(void);
int youtube_clock_24h(void);
void youtube_toggle_clock(void);
int youtube_left_handed(void);
void youtube_toggle_left_handed(void);
/* The keyboard of the search screen is on the left, the searches on the right. */
int youtube_left_keyboard(void);
void youtube_toggle_left_keyboard(void);
/* Suggestions that came with the last youtube_get_comments() call. */
unsigned int youtube_get_related(YoutubeVideo *out, unsigned int capacity);
void youtube_toggle_rear_touch(void);
void youtube_save_config(void);

#endif
