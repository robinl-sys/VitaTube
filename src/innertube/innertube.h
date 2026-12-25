#ifndef VITATUBE_INNERTUBE_H
#define VITATUBE_INNERTUBE_H

#include <stddef.h>
#include "../auth/auth.h"
#include "../youtube/youtube.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Browse IDs estandar de InnerTube */
#define INNERTUBE_BROWSE_HOME          "FEwhat_to_watch"
#define INNERTUBE_BROWSE_TRENDING      "FEtrending"
#define INNERTUBE_BROWSE_SUBSCRIPTIONS "FEsubscriptions"
#define INNERTUBE_BROWSE_SHORTS        "FEshorts"

typedef enum {
    IT_CLIENT_TV = 0, /* Cliente TV ("TVHTML5") */
    IT_CLIENT_WEB     /* Cliente Escritorio ("WEB") */
} InnerTubeClientType;

typedef enum {
    IT_OK = 0,
    IT_ERR_NETWORK      = -1,
    IT_ERR_JSON         = -2,
    IT_ERR_UNAUTHORIZED = -3,
    IT_ERR_NO_MEM       = -4
} InnerTubeStatus;

/*
 * Funcion base para hacer peticiones POST a cualquier endpoint de InnerTube
 * (ej. "browse", "search", "next").
 * Inyecta automaticamente `Authorization: Bearer <access_token>` si el usuario inicio sesion,
 * arma el bloque "context" ("TV" o "WEB"), y libera el buffer crudo de red inmediatamente
 * despues de construir el arbol `json_t *` con jansson.
 * IMPORTANTE: El llamador debe liberar `*out_root` con `json_decref(*out_root)`.
 */
InnerTubeStatus innertube_post_endpoint(const char *endpoint,
                                        AuthSession *session,
                                        InnerTubeClientType client_type,
                                        const char *hl,
                                        const char *gl,
                                        const char *browse_id,
                                        const char *search_query,
                                        const char *params,
                                        void **out_json_root);

/*
 * Consulta https://www.youtube.com/youtubei/v1/browse (Home, Suscripciones, Tendencias o Shorts),
 * extrae los videos en `out_videos` y libera inmediatamente toda la memoria JSON de jansson.
 */
InnerTubeStatus innertube_browse(AuthSession *session,
                                 InnerTubeClientType client_type,
                                 const char *browse_id,
                                 const char *hl,
                                 const char *gl,
                                 YoutubeVideo *out_videos,
                                 unsigned int capacity,
                                 unsigned int *out_count);

/*
 * Consulta https://www.youtube.com/youtubei/v1/search para buscar videos o Shorts directamente
 * en InnerTube y libera inmediatamente los nodos JSON de jansson.
 */
InnerTubeStatus innertube_search(AuthSession *session,
                                 InnerTubeClientType client_type,
                                 const char *query,
                                 const char *hl,
                                 const char *gl,
                                 YoutubeVideo *out_videos,
                                 unsigned int capacity,
                                 unsigned int *out_count);

/* Lists of the signed-in account. They add to out_items; `more` is the place to
 * continue from, empty at first and again when there is nothing left. */
InnerTubeStatus innertube_subscribed_channels(AuthSession *session,
                                              const char *hl, const char *gl,
                                              YoutubeVideo *out_items, unsigned int capacity,
                                              unsigned int *count);
/* The videos of the subscriptions feed. The first part also brings the list of
 * subscribed channels; it goes to `channels` unless that is NULL. */
InnerTubeStatus innertube_subscription_videos(AuthSession *session,
                                              const char *hl, const char *gl,
                                              YoutubeVideo *out_items, unsigned int capacity,
                                              unsigned int *count, char *more, size_t more_size,
                                              YoutubeVideo *channels, unsigned int channel_capacity,
                                              unsigned int *channel_count);
/* Subscribes the account to a channel, or ends the subscription. */
InnerTubeStatus innertube_set_subscription(AuthSession *session, const char *channel_id,
                                           int subscribe, const char *hl, const char *gl);
/* Likes (1) or dislikes (-1) a video, or takes that back (0). */
InnerTubeStatus innertube_rate_video(AuthSession *session, const char *video_id, int rating,
                                     const char *hl, const char *gl);
/* The account's rating of a video, as above. */
InnerTubeStatus innertube_video_rating(AuthSession *session, const char *video_id,
                                       const char *hl, const char *gl, int *rating);
/* Adds a video to the playlist "Watch later", or takes it out. */
InnerTubeStatus innertube_save_video(AuthSession *session, const char *video_id, int save,
                                     const char *hl, const char *gl);
/* Whether a video is in "Watch later". */
InnerTubeStatus innertube_video_saved(AuthSession *session, const char *video_id,
                                      const char *hl, const char *gl, int *saved);
/* Name and picture of the signed-in account. */
InnerTubeStatus innertube_account_profile(AuthSession *session, const char *hl, const char *gl,
                                          char *name, size_t name_size,
                                          char *picture_url, size_t url_size);
InnerTubeStatus innertube_playlists(AuthSession *session,
                                    const char *hl, const char *gl,
                                    YoutubeVideo *out_items, unsigned int capacity,
                                    unsigned int *count, char *more, size_t more_size);
/* Public playlists work without an account too. */
InnerTubeStatus innertube_playlist_videos(AuthSession *session, const char *playlist_id,
                                          const char *hl, const char *gl,
                                          YoutubeVideo *out_items, unsigned int capacity,
                                          unsigned int *count, char *more, size_t more_size);

InnerTubeStatus innertube_search_shorts(AuthSession *session,
                                        const char *query,
                                        const char *hl,
                                        const char *gl,
                                        YoutubeVideo *out_videos,
                                        unsigned int capacity,
                                        unsigned int *out_count);

/*
 * Obtiene el siguiente lote fresco de Shorts (usando reel/reel_watch_sequence autenticado
 * con continuacion o busqueda TV personalizada) para scroll infinito sin duplicados.
 */
InnerTubeStatus innertube_fetch_more_shorts(AuthSession *session,
                                            const char *hl,
                                            const char *gl,
                                            YoutubeVideo *out_videos,
                                            unsigned int capacity,
                                            unsigned int *out_count);

/*
 * Obtiene el siguiente lote de videos (y Shorts en cache) para scroll infinito en Inicio,
 * usando el token de continuacion de `FEwhat_to_watch` (TV OAuth) o consultas regionales.
 */
/* Search term that stands for "popular in this region". */
const char *innertube_region_query(const char *gl, const char *hl);
/* Forget cached videos, e.g. after the region changed. */
void innertube_reset_feed_cache(void);

InnerTubeStatus innertube_fetch_more_home(AuthSession *session,
                                          const char *hl,
                                          const char *gl,
                                          YoutubeVideo *out_videos,
                                          unsigned int capacity,
                                          unsigned int *out_count);

/* Reinicia el estado de continuacion y cache de Shorts (al iniciar/cerrar sesion). */
void innertube_reset_shorts_feed(void);

/*
 * Consulta https://www.youtube.com/youtubei/v1/next para obtener el canal autor del video/Short,
 * su avatar (imagen de perfil) y la lista de comentarios reales desde InnerTube, liberando toda
 * la memoria JSON al instante.
 */
InnerTubeStatus innertube_get_comments(AuthSession *session,
                                       const char *video_id,
                                       const char *hl,
                                       const char *gl,
                                       char *out_channel,
                                       size_t channel_sz,
                                       char *out_avatar_url,
                                       size_t avatar_sz,
                                       YoutubeComment *out_comments,
                                       unsigned int capacity,
                                       unsigned int *out_count);

/* Devuelve la informacion breve del canal del ultimo /next (ID, nombre, @handle, suscriptores, avatar). */
unsigned int innertube_get_last_related(YoutubeVideo *out, unsigned int capacity);
void innertube_get_last_video_channel(YoutubeChannelBrief *out);
void innertube_get_last_counts(YoutubeCounts *out);

/*
 * Carga la pagina completa de un canal de YouTube desde InnerTube:
 * cabecera (banner, avatar, nombre, @handle, suscriptores, descripcion),
 * directos activos, videos normales, publicaciones (comunidad) y Shorts.
 */
InnerTubeStatus innertube_fetch_channel(AuthSession *session,
                                        const char *channel_id,
                                        const char *channel_name,
                                        const char *hl,
                                        const char *gl,
                                        YoutubeChannelPage *out_page);

/*
 * Marca un video o Short como visto localmente (persistido en ux0:data/vitatube/watched_ids.txt)
 * para que no vuelva a aparecer repetido en el feed de Shorts ni en Inicio.
 */
void innertube_mark_video_watched(const char *video_id);
int innertube_is_video_watched(const char *video_id);

/*
 * Sesion de seguimiento de historial en tiempo real (videostatsPlaybackUrl + videostatsWatchtimeUrl).
 * Permite reportar a Google el tiempo exacto visto y diferenciar Shorts (reel_item_watch / el=shortspage)
 * de videos normales (el=detailpage).
 */
typedef struct {
    char video_id[32];
    char cpn[20];
    char ei[128];
    char vm[512];
    char of[128];
    char title[128];
    char author[96];
    char ptracking_url[1536];
    char playback_url[1536];
    char watchtime_url[1536];
    unsigned int length_sec;
    unsigned long view_count;
    int is_short;
    int is_live;
    int auth_verified;
    int valid;
    int playback_sent;
    unsigned int last_reported_sec;
} InnerTubeWatchSession;

InnerTubeStatus innertube_watch_init(AuthSession *session,
                                     const char *video_id,
                                     int is_short,
                                     const char *hl,
                                     const char *gl,
                                     InnerTubeWatchSession *out_ws);

void innertube_watch_ping(AuthSession *session,
                          InnerTubeWatchSession *ws,
                          unsigned int start_sec,
                          unsigned int end_sec,
                          int is_final);

/*
 * Notifica a los servidores de Google/YouTube (InnerTube /player + videostatsPlaybackUrl)
 * con el token OAuth 2.0 del usuario que el video/Short fue reproducido, para que quede
 * registrado en el historial de reproduccion de su cuenta de Google.
 */
InnerTubeStatus innertube_report_watch(AuthSession *session,
                                       const char *video_id,
                                       const char *hl,
                                       const char *gl);

/*
 * Extraccion directa en consola desde /youtubei/v1/player (ANDROID / IOS / ANDROID_VR / VISIONOS):
 * - Para directos en vivo: devuelve hlsManifestUrl (.m3u8) en out_url y deja out_audio_url vacio.
 * - Para videos/Shorts: soporta tanto MP4 progresivo (out_audio_url vacio) como Adaptive DASH
 *   (video H.264 360p/480p/720p en out_url + pista de audio AAC original en out_audio_url).
 */
InnerTubeStatus innertube_extract_direct_stream(AuthSession *session,
                                                const char *video_id,
                                                unsigned int max_quality,
                                                const char *hl,
                                                const char *gl,
                                                char *out_url,
                                                size_t out_size,
                                                char *out_audio_url,
                                                size_t audio_size);

/* Subtitulos (captionTracks extraidos de /player + descarga/parseo WebVTT/XML) */
void innertube_clear_caption_tracks(void);
int innertube_get_caption_tracks(YoutubeCaptionTrack *out, int max_count);
int innertube_fetch_subtitles(const char *base_url,
                              YoutubeSubtitleCue *out_cues,
                              unsigned int max_cues);

#ifdef __cplusplus
}
#endif

#endif /* VITATUBE_INNERTUBE_H */
