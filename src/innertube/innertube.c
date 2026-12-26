#include "innertube.h"
#include "../log.h"
#include "../i18n.h"

#include <curl/curl.h>
#include "../network/tls.h"
#include <jansson.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define INNERTUBE_BASE_URL           "https://www.youtube.com/youtubei/v1"
#define MAX_INNERTUBE_RESPONSE_BYTES (8 * 1024 * 1024) /* Limite de 8 MB para proteger la RAM de la Vita */

typedef struct {
    char  *data;
    size_t size;
    size_t capacity;
} InnerTubeBuffer;

static size_t innertube_write_cb(void *contents, size_t size, size_t nmemb, void *userp)
{
    size_t realsize = size * nmemb;
    InnerTubeBuffer *buf = (InnerTubeBuffer *)userp;

    if (buf->size + realsize > MAX_INNERTUBE_RESPONSE_BYTES) {
        vt_log(VT_LOG_WARN, "[InnerTube] Respuesta excede limite de seguridad de RAM (%u bytes)",
               (unsigned int)(buf->size + realsize));
        return 0;
    }

    if (buf->size + realsize + 1 > buf->capacity) {
        size_t new_cap = (buf->capacity == 0) ? (64 * 1024) : (buf->capacity * 2);
        while (new_cap < buf->size + realsize + 1) {
            new_cap += 64 * 1024;
        }
        if (new_cap > MAX_INNERTUBE_RESPONSE_BYTES + 1024) {
            new_cap = MAX_INNERTUBE_RESPONSE_BYTES + 1024;
        }
        char *new_ptr = (char *)realloc(buf->data, new_cap);
        if (!new_ptr) {
            return 0;
        }
        buf->data = new_ptr;
        buf->capacity = new_cap;
    }

    memcpy(buf->data + buf->size, contents, realsize);
    buf->size += realsize;
    buf->data[buf->size] = '\0';
    return realsize;
}

static const char *sanitize_innertube_gl(const char *gl)
{
    if (!gl || strlen(gl) != 2 || gl[0] < 'A' || gl[0] > 'Z' ||
        gl[1] < 'A' || gl[1] > 'Z') return "US";
    return gl;
}

/* YouTube has no trending feed any more, so "popular here" is a search. The
 * term is what makes the results local; gl alone hardly changes them. */
#define SEARCH_THIS_WEEK_BY_VIEWS "CAMSBAgDEAE="

const char *innertube_region_query(const char *gl, const char *hl)
{
    static const char * const by_region[][2] = {
        {"DE", "deutsch"}, {"AT", "österreich"}, {"CH", "schweiz"},
        {"US", "the"}, {"GB", "uk"}, {"FR", "français"}, {"ES", "españa"},
        {"IT", "italia"}, {"PT", "portugal"}, {"BR", "brasil"},
        {"MX", "méxico"}, {"AR", "argentina"}, {"JP", "日本"}, {"RU", "россия"}
    };
    static const char * const by_language[][2] = {
        {"es", "español"}, {"en", "the"}, {"pt", "português"},
        {"fr", "français"}, {"de", "deutsch"}, {"it", "italiano"},
        {"ru", "русский"}, {"ja", "日本"}
    };
    for (unsigned int i = 0; gl && i < sizeof(by_region) / sizeof(by_region[0]); i++) {
        if (strcmp(gl, by_region[i][0]) == 0) return by_region[i][1];
    }
    for (unsigned int i = 0; hl && i < sizeof(by_language) / sizeof(by_language[0]); i++) {
        if (strcmp(hl, by_language[i][0]) == 0) return by_language[i][1];
    }
    return "the";
}

static char *build_innertube_request_json(InnerTubeClientType client_type,
                                          const char *hl,
                                          const char *gl,
                                          const char *browse_id,
                                          const char *search_query,
                                          const char *params)
{
    json_t *root    = json_object();
    json_t *context = json_object();
    json_t *client  = json_object();

    if (client_type == IT_CLIENT_TV) {
        json_object_set_new(client, "clientName", json_string("TVHTML5"));
        json_object_set_new(client, "clientVersion", json_string("7.20240724.13.00"));
        json_object_set_new(client, "clientScreen", json_string("WATCH"));
        if (browse_id && browse_id[0]) {
            json_t *tv_info = json_object();
            json_object_set_new(tv_info, "appQuality", json_string("TV_APP_QUALITY_FULL_ANIMATION"));
            json_object_set_new(tv_info, "zylonLeftNav", json_true());
            json_object_set_new(client, "tvAppInfo", tv_info);
        }
    } else {
        json_object_set_new(client, "clientName", json_string("WEB"));
        json_object_set_new(client, "clientVersion", json_string("2.20240725.01.00"));
    }

    json_object_set_new(client, "hl", json_string((hl && hl[0]) ? hl : i18n_get_hl()));
    const char *safe_gl = sanitize_innertube_gl(gl);
    json_object_set_new(client, "gl", json_string(safe_gl));

    json_object_set_new(context, "client", client);
    json_t *user_obj = json_object();
    json_object_set_new(user_obj, "enableSafetyMode", json_false());
    json_object_set_new(user_obj, "lockedSafetyMode", json_false());
    json_object_set_new(context, "user", user_obj);
    json_object_set_new(root, "context", context);

    if (browse_id && browse_id[0]) {
        json_object_set_new(root, "browseId", json_string(browse_id));
    }
    if (search_query && search_query[0]) {
        json_object_set_new(root, "query", json_string(search_query));
    }
    if (params && params[0]) {
        if (strncmp(params, "CONT:", 5) == 0) {
            json_object_set_new(root, "continuation", json_string(params + 5));
        } else if (strncmp(params, "CHANNEL:", 8) == 0 && strlen(params) >= 32) {
            /* the channel to subscribe to, and what goes with it */
            json_t *channels = json_array();
            json_array_append_new(channels, json_stringn(params + 8, 24));
            json_object_set_new(root, "channelIds", channels);
            json_object_set_new(root, "params", json_string(params + 32));
        } else if (strncmp(params, "RATE:", 5) == 0) {
            json_object_set_new(root, "target", json_pack("{s:s}", "videoId", params + 5));
        } else if (strncmp(params, "SAVE:", 5) == 0) {
            /* "+" or "-" and the video, for the playlist "Watch later" */
            int add = params[5] == '+';
            json_object_set_new(root, "playlistId", json_string("WL"));
            json_object_set_new(root, "actions",
                json_pack("[{s:s,s:s}]",
                          "action", add ? "ACTION_ADD_VIDEO" : "ACTION_REMOVE_VIDEO_BY_VIDEO_ID",
                          add ? "addedVideoId" : "removedVideoId", params + 6));
        } else if (strncmp(params, "VIDEOS:", 7) == 0) {
            json_object_set_new(root, "videoIds", json_pack("[s]", params + 7));
        } else if (strncmp(params, "WATCH:", 6) == 0) {
            json_object_set_new(root, "videoId", json_string(params + 6));
        } else if (strcmp(params, "ACCOUNTS") == 0) {
            json_object_set_new(root, "accountReadMask",
                                json_pack("{s:b,s:b}", "returnOwner", 1, "returnBrandAccounts", 1));
        } else {
            json_object_set_new(root, "params", json_string(params));
        }
    }

    char *serialized = json_dumps(root, JSON_COMPACT);
    json_decref(root);
    return serialized;
}

static InnerTubeStatus execute_innertube_http_post(const char *url,
                                                   const char *payload,
                                                   const AuthSession *session,
                                                   InnerTubeClientType client_type,
                                                   long *out_http_code,
                                                   InnerTubeBuffer *out_buf)
{
    if (out_http_code) *out_http_code = 0;
    memset(out_buf, 0, sizeof(InnerTubeBuffer));

    CURL *curl = curl_easy_init();
    if (!curl) {
        return IT_ERR_NETWORK;
    }

    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, "Accept: application/json");
    headers = curl_slist_append(headers, "X-Goog-Api-Format-Version: 2");

    if (client_type == IT_CLIENT_TV) {
        headers = curl_slist_append(headers,
            "User-Agent: Mozilla/5.0 (ChromiumStylePlatform) Cobalt/Version");
        headers = curl_slist_append(headers, "Origin: https://www.youtube.com");
        headers = curl_slist_append(headers, "Referer: https://www.youtube.com/tv");
        headers = curl_slist_append(headers, "X-YouTube-Client-Name: 7");
        headers = curl_slist_append(headers, "X-YouTube-Client-Version: 5.20260707");
    } else {
        headers = curl_slist_append(headers,
            "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
            "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/126.0.0.0 Safari/537.36");
        headers = curl_slist_append(headers, "Origin: https://www.youtube.com");
        headers = curl_slist_append(headers, "Referer: https://www.youtube.com/");
    }

    char auth_header[640];
    /* El token OAuth 2.0 Device Flow es exclusivo del cliente TVHTML5 (IT_CLIENT_TV);
     * enviarlo con clientName="WEB" provoca HTTP 400 INVALID_ARGUMENT en /search y /next. */
    if (client_type == IT_CLIENT_TV && session && session->logged_in && session->access_token[0] != '\0') {
        headers = curl_slist_append(headers, "X-Goog-AuthUser: 0");
        snprintf(auth_header, sizeof(auth_header), "Authorization: Bearer %s", session->access_token);
        headers = curl_slist_append(headers, auth_header);
    }

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, ""); /* Descompresion gzip/deflate al vuelo */
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, innertube_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)out_buf);

    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 12L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 25L);
    vt_curl_verify(curl);

    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    if (out_http_code) *out_http_code = http_code;

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK || !out_buf->data) {
        vt_log(VT_LOG_ERROR, "[InnerTube] Error libcurl (%d): %s", (int)res, curl_easy_strerror(res));
        free(out_buf->data);
        out_buf->data = NULL;
        return IT_ERR_NETWORK;
    }

    return IT_OK;
}

InnerTubeStatus innertube_post_endpoint(const char *endpoint,
                                        AuthSession *session,
                                        InnerTubeClientType client_type,
                                        const char *hl,
                                        const char *gl,
                                        const char *browse_id,
                                        const char *search_query,
                                        const char *params,
                                        void **out_json_root)
{
    if (!endpoint || !out_json_root) return IT_ERR_JSON;
    *out_json_root = NULL;

    if (session && session->logged_in) {
        auth_ensure_valid_token(session);
    }

    char url[256];
    snprintf(url, sizeof(url), "%s/%s?prettyPrint=false", INNERTUBE_BASE_URL, endpoint);

    char *payload = build_innertube_request_json(client_type, hl, gl, browse_id, search_query, params);
    if (!payload) {
        return IT_ERR_NO_MEM;
    }

    long http_code = 0;
    InnerTubeBuffer raw_buf = {0};
    InnerTubeStatus st = execute_innertube_http_post(url, payload, session, client_type, &http_code, &raw_buf);

    /* Si devuelve HTTP 401 y hay refresh_token, renovamos y reintentamos automaticamente */
    if (st == IT_OK && http_code == 401 && session && session->logged_in) {
        vt_log(VT_LOG_WARN, "[InnerTube] HTTP 401 detectado, refrescando access_token...");
        free(raw_buf.data);
        raw_buf.data = NULL;
        if (auth_refresh_access_token(session) == AUTH_OK) {
            st = execute_innertube_http_post(url, payload, session, client_type, &http_code, &raw_buf);
        } else {
            free(payload);
            return IT_ERR_UNAUTHORIZED;
        }
    }

    free(payload);

    if (st != IT_OK) {
        return st;
    }

    vt_log(VT_LOG_INFO, "[InnerTube] POST /%s (%s) status=%ld bytes=%u",
           endpoint, client_type == IT_CLIENT_TV ? "TV" : "WEB",
           http_code, (unsigned int)raw_buf.size);

    if (http_code == 401 || http_code == 403) {
        free(raw_buf.data);
        return IT_ERR_UNAUTHORIZED;
    }
    if (http_code != 200) {
        if (raw_buf.data && raw_buf.data[0]) {
            vt_log(VT_LOG_WARN, "[InnerTube] Detalle HTTP %ld (gl=%s): %.200s",
                   http_code, (gl && gl[0]) ? gl : "US", raw_buf.data);
        }
        free(raw_buf.data);
        raw_buf.data = NULL;
        /* Si fallo por codigo de pais (gl) en HTTP 400 y no es un token de continuacion, reintentar con gl="US" */
        if (http_code == 400 && (!params || strncmp(params, "CONT:", 5) != 0) &&
            ((gl && strcmp(gl, "US") != 0) || (client_type == IT_CLIENT_WEB && session && session->logged_in))) {
            vt_log(VT_LOG_INFO, "[InnerTube] Reintentando /%s con gl=US...", endpoint);
            char *retry_payload = build_innertube_request_json(client_type, i18n_get_hl(), "US", browse_id, search_query, params);
            if (retry_payload) {
                const AuthSession *retry_session = (client_type == IT_CLIENT_TV) ? session : NULL;
                st = execute_innertube_http_post(url, retry_payload, retry_session, client_type, &http_code, &raw_buf);
                free(retry_payload);
                if (st != IT_OK || http_code != 200) {
                    free(raw_buf.data);
                    return IT_ERR_NETWORK;
                }
            } else {
                return IT_ERR_NETWORK;
            }
        } else {
            return IT_ERR_NETWORK;
        }
    }

    /*
     * OPTIMIZACION DE MEMORIA RAM PARA PS VITA:
     * Parseamos con jansson e inmediatamente liberamos `raw_buf.data` para reducir a la mitad
     * el pico de memoria en el heap antes de recorrer el arbol JSON.
     */
    json_error_t jerr;
    json_t *root = json_loads(raw_buf.data, 0, &jerr);
    free(raw_buf.data);
    raw_buf.data = NULL;

    if (!root) {
        vt_log(VT_LOG_ERROR, "[InnerTube] Error jansson (linea %d): %s", jerr.line, jerr.text);
        return IT_ERR_JSON;
    }

    *out_json_root = (void *)root;
    return IT_OK;
}

/* =========================================================================
 * Funciones auxiliares de extraccion de metadatos desde nodos Jansson
 * ========================================================================= */

static const char *extract_text_obj(json_t *node)
{
    if (!node) return NULL;
    if (json_is_string(node)) return json_string_value(node);
    if (!json_is_object(node)) return NULL;

    const char *simple = json_string_value(json_object_get(node, "simpleText"));
    if (simple && simple[0]) return simple;

    const char *content = json_string_value(json_object_get(node, "content"));
    if (content && content[0]) return content;

    json_t *runs = json_object_get(node, "runs");
    if (json_is_array(runs) && json_array_size(runs) > 0) {
        json_t *first = json_array_get(runs, 0);
        const char *t = json_string_value(json_object_get(first, "text"));
        if (t && t[0]) return t;
    }
    return NULL;
}

static unsigned int parse_duration_string(const char *str)
{
    if (!str || !str[0]) return 0;
    unsigned int parts[3] = {0, 0, 0};
    int count = 0;
    const char *p = str;

    while (*p && count < 3) {
        while (*p && !isdigit((unsigned char)*p)) p++;
        if (!*p) break;
        parts[count++] = (unsigned int)strtoul(p, (char **)&p, 10);
    }

    if (count == 3) return parts[0] * 3600 + parts[1] * 60 + parts[2];
    if (count == 2) return parts[0] * 60 + parts[1];
    if (count == 1) return parts[0];
    return 0;
}

/* Length of a space at `p`: plain, no-break or narrow no-break. 0 if none. */
static int space_length(const char *p)
{
    if (*p == ' ') return 1;
    if (strncmp(p, "\xC2\xA0", 2) == 0) return 2;
    if (strncmp(p, "\xE2\x80\xAF", 3) == 0) return 3;
    return 0;
}

/* What the abbreviation or word after a number multiplies it with, in the
 * languages of the interface. The longer of two similar words comes first. */
static double number_unit(const char *p)
{
    static const struct { const char *word; double factor; } units[] = {
        { "milliard", 1e9 }, { "mrd", 1e9 }, { "md", 1e9 }, { "bi", 1e9 },
        { "\xD0\xBC\xD0\xBB\xD1\x80\xD0\xB4", 1e9 },                     /* млрд */
        { "\xD0\xBC\xD0\xB8\xD0\xBB\xD0\xBB\xD0\xB8\xD0\xB0\xD1\x80\xD0\xB4", 1e9 }, /* миллиард */
        { "mil m", 1e9 }, { "mil\xC2\xA0m", 1e9 },
        { "mill", 1e6 }, { "mil", 1e3 }, { "min", 1 }, { "m", 1e6 },
        { "\xD0\xBC\xD0\xBB\xD0\xBD", 1e6 },                             /* млн */
        { "\xD0\xBC\xD0\xB8\xD0\xBB\xD0\xBB\xD0\xB8\xD0\xBE\xD0\xBD", 1e6 }, /* миллион */
        { "tsd", 1e3 }, { "k", 1e3 },
        { "\xD1\x82\xD1\x8B\xD1\x81", 1e3 },                             /* тыс */
        { "\xE4\xB8\x87", 1e4 }, { "\xE5\x84\x84", 1e8 },                /* 万, 億 */
    };
    for (unsigned int i = 0; i < sizeof(units) / sizeof(units[0]); ++i) {
        if (strncasecmp(p, units[i].word, strlen(units[i].word)) == 0) return units[i].factor;
    }
    return *p == 'B' ? 1e9 : 1;
}

/* The first number in the text: "418.014 Aufrufe", "3,2M views", "418 014 vues" */
static unsigned long parse_views_string(const char *str)
{
    const char *p = str;
    while (p && *p && !isdigit((unsigned char)*p)) p++;
    if (!p || !*p) return 0;

    double all_digits = 0, fraction = 1;
    int separated = 0;
    for (;;) {
        if (isdigit((unsigned char)*p)) {
            all_digits = all_digits * 10 + (*p++ - '0');
            if (separated) fraction *= 10;
            continue;
        }
        int space = space_length(p);
        int separator = space ? space : (*p == '.' || *p == ',') ? 1 : 0;
        if (!separator || !isdigit((unsigned char)p[separator])) break;
        separated = !space;
        fraction = 1;
        p += separator;
    }
    while (space_length(p)) p += space_length(p);

    /* a separator is a decimal point only in front of a unit */
    double unit = number_unit(p);
    double value = unit > 1 ? all_digits / fraction * unit + 0.5 : all_digits;
    return value < 4294967295.0 ? (unsigned long)value : 4294967295UL;
}

/* What a line under a video says, in the languages of the interface. Channel
 * names can contain any of these words, so a number has to be there as well. */
typedef enum { TEXT_OTHER, TEXT_VIEWS, TEXT_VIEWERS, TEXT_PUBLISHED } TextKind;

static TextKind classify_text(const char *text)
{
    static const char *const viewers[] = {
        "watching", "Zuschauer", "espectador", "usuarios", "assistindo", "spectateur",
        "regardent", "spettator",
        "\xD1\x80\xD0\xB8\xD1\x82\xD0\xB5\xD0\xBB",                      /* зрител- */
        "\xE8\xA6\x96\xE8\x81\xB4\xE4\xB8\xAD",                          /* 視聴中 */
    };
    static const char *const views[] = {
        "view", "Aufruf", "vista", "visualiza", "visualizza", "vue",
        "\xD0\xBF\xD1\x80\xD0\xBE\xD1\x81\xD0\xBC\xD0\xBE\xD1\x82\xD1\x80", /* просмотр- */
        "\xE5\x9B\x9E\xE8\xA6\x96\xE8\x81\xB4",                          /* 回視聴 */
    };
    /* "vor 2 Jahren": the number follows */
    static const char *const before[] = {
        "vor ", "Vor ", "hace ", "Hace ", "h\xC3\xA1 ", "H\xC3\xA1 ", "il y a ", "Il y a "
    };
    /* "2 years ago": the number comes first */
    static const char *const after[] = {
        " ago", " fa",
        "\xD0\xBD\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xB4",                      /* назад */
        "\xE5\x89\x8D",                                                  /* 前 */
    };
    const char *number = text ? strpbrk(text, "0123456789") : NULL;
    if (!number) return TEXT_OTHER;

    for (unsigned int i = 0; i < sizeof(before) / sizeof(before[0]); ++i) {
        size_t length = strlen(before[i]);
        if ((size_t)(number - text) >= length &&
            strncmp(number - length, before[i], length) == 0) return TEXT_PUBLISHED;
    }
    for (unsigned int i = 0; i < sizeof(after) / sizeof(after[0]); ++i) {
        const char *word = strstr(number, after[i]);
        if (word && (word[strlen(after[i])] == '\0' || word[strlen(after[i])] == ' ')) return TEXT_PUBLISHED;
    }
    for (unsigned int i = 0; i < sizeof(viewers) / sizeof(viewers[0]); ++i) {
        if (strstr(text, viewers[i])) return TEXT_VIEWERS;
    }
    for (unsigned int i = 0; i < sizeof(views) / sizeof(views[0]); ++i) {
        if (strstr(number, views[i])) return TEXT_VIEWS;
    }
    return TEXT_OTHER;
}

static const char *extract_thumbnail_url(json_t *thumb_parent)
{
    if (!json_is_object(thumb_parent)) return NULL;
    json_t *thumbs = json_object_get(thumb_parent, "thumbnails");
    if (!json_is_array(thumbs)) {
        json_t *inner = json_object_get(thumb_parent, "thumbnail");
        if (json_is_object(inner)) {
            thumbs = json_object_get(inner, "thumbnails");
        }
        if (!json_is_array(thumbs)) {
            thumbs = json_object_get(thumb_parent, "sources");
        }
    }
    if (!json_is_array(thumbs) || json_array_size(thumbs) == 0) return NULL;

    json_t *item = json_array_get(thumbs, 0);
    return json_string_value(json_object_get(item, "url"));
}

static int video_already_added(const YoutubeVideo *videos, unsigned int count, const char *video_id)
{
    for (unsigned int i = 0; i < count; i++) {
        if (strcmp(videos[i].id, video_id) == 0) {
            return 1;
        }
    }
    return 0;
}

static void normalize_published_text(const char *raw, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!raw || !raw[0]) return;

    const char *p = raw;
    if (strncasecmp(p, "Transmitido ", 12) == 0) p += 12;
    else if (strncasecmp(p, "Emitido ", 8) == 0) p += 8;
    else if (strncasecmp(p, "Se estreno ", 11) == 0) p += 11;
    else if (strncasecmp(p, "Se estren\xC3\xB3 ", 12) == 0) p += 12;
    else if (strncasecmp(p, "Streamed ", 9) == 0) p += 9;
    else if (strncasecmp(p, "Premiered ", 10) == 0) p += 10;

    while (*p == ' ') p++;
    snprintf(out, out_sz, "%s", p);
}

static YoutubeVideo s_cached_home_shorts[24];
static unsigned int s_cached_home_shorts_count = 0;
static int s_cached_home_shorts_auth = 0;

void innertube_reset_feed_cache(void)
{
    s_cached_home_shorts_count = 0;
    s_cached_home_shorts_auth = 0;
}

/* =========================================================================
 * Registro persistente de videos/Shorts ya vistos y canales recomendados
 * ========================================================================= */
#define MAX_WATCHED_IDS 512
#define WATCHED_IDS_PATH "ux0:data/vitatube/watched_ids.txt"

static char s_watched_ids[MAX_WATCHED_IDS][32];
static unsigned int s_watched_count = 0;
static int s_watched_loaded = 0;
static int s_skip_watched_videos = 0;

#define MAX_PERSONAL_CHANNELS 32
static char s_personal_channels[MAX_PERSONAL_CHANNELS][64];
static unsigned int s_personal_channel_count = 0;
static unsigned int s_personal_channel_cursor = 0;
static int s_harvest_personal_channels = 0;

#define HOME_CONT_TOKEN_SIZE 4096
#define MAX_HOME_SEEN_IDS 256
#define MAX_USED_CONT_HASHES 32

static char s_tv_home_cont_token[HOME_CONT_TOKEN_SIZE] = {0};
static char s_reel_seq_continuation[2048] = {0};

static char s_home_seen_ids[MAX_HOME_SEEN_IDS][16];
static unsigned int s_home_seen_count = 0;
static unsigned int s_home_seen_write_idx = 0;
static int s_skip_home_seen = 0;
static int s_record_home_seen = 0;

static uint64_t s_used_cont_hashes[MAX_USED_CONT_HASHES];
static unsigned int s_used_cont_count = 0;
static unsigned int s_used_cont_write_idx = 0;
static unsigned int s_home_reloads_done = 0;

static uint64_t cont_token_hash(const char *s)
{
    uint64_t h = 1469598103934665603ULL;
    if (!s) return h;
    while (*s) {
        h ^= (unsigned char)(*s++);
        h *= 1099511628211ULL;
    }
    return h;
}

static int is_cont_token_used(const char *tk)
{
    if (!tk || !tk[0]) return 1;
    uint64_t h = cont_token_hash(tk);
    for (unsigned int i = 0; i < s_used_cont_count; i++) {
        if (s_used_cont_hashes[i] == h) return 1;
    }
    return 0;
}

static void mark_cont_token_used(const char *tk)
{
    if (!tk || !tk[0]) return;
    uint64_t h = cont_token_hash(tk);
    for (unsigned int i = 0; i < s_used_cont_count; i++) {
        if (s_used_cont_hashes[i] == h) return;
    }
    s_used_cont_hashes[s_used_cont_write_idx] = h;
    s_used_cont_write_idx = (s_used_cont_write_idx + 1) % MAX_USED_CONT_HASHES;
    if (s_used_cont_count < MAX_USED_CONT_HASHES) s_used_cont_count++;
}

static void home_seen_reset(void)
{
    s_home_seen_count = 0;
    s_home_seen_write_idx = 0;
    s_used_cont_count = 0;
    s_used_cont_write_idx = 0;
    s_home_reloads_done = 0;
}

static int home_seen_contains(const char *video_id)
{
    if (!video_id || !video_id[0]) return 0;
    for (unsigned int i = 0; i < s_home_seen_count; i++) {
        if (strcmp(s_home_seen_ids[i], video_id) == 0) return 1;
    }
    return 0;
}

static void home_seen_record(const char *video_id)
{
    if (!video_id || !video_id[0]) return;
    if (home_seen_contains(video_id)) return;
    snprintf(s_home_seen_ids[s_home_seen_write_idx], sizeof(s_home_seen_ids[0]), "%s", video_id);
    s_home_seen_write_idx = (s_home_seen_write_idx + 1) % MAX_HOME_SEEN_IDS;
    if (s_home_seen_count < MAX_HOME_SEEN_IDS) s_home_seen_count++;
}

void innertube_reset_shorts_feed(void)
{
    s_cached_home_shorts_count = 0;
    s_cached_home_shorts_auth = 0;
    s_personal_channel_count = 0;
    s_personal_channel_cursor = 0;
    s_tv_home_cont_token[0] = '\0';
    s_reel_seq_continuation[0] = '\0';
    home_seen_reset();
}

static void load_watched_ids_once(void)
{
    if (s_watched_loaded) return;
    s_watched_loaded = 1;

    FILE *f = fopen(WATCHED_IDS_PATH, "r");
    if (f) {
        char line[64];
        while (fgets(line, sizeof(line), f) && s_watched_count < MAX_WATCHED_IDS) {
            line[strcspn(line, "\r\n ")] = '\0';
            if (strlen(line) >= 5 && strlen(line) < 31) {
                snprintf(s_watched_ids[s_watched_count++], 32, "%s", line);
            }
        }
        fclose(f);
    }

    /* Tambien sincronizar los IDs del historial local (history.txt) */
    FILE *hf = fopen("ux0:data/VitaTube/history.txt", "r");
    if (hf) {
        char hline[768];
        while (fgets(hline, sizeof(hline), hf) && s_watched_count < MAX_WATCHED_IDS) {
            char *tab = strchr(hline, '\t');
            if (tab) *tab = '\0';
            hline[strcspn(hline, "\r\n ")] = '\0';
            if (strlen(hline) >= 5 && strlen(hline) < 31) {
                int exists = 0;
                for (unsigned int i = 0; i < s_watched_count; i++) {
                    if (strcmp(s_watched_ids[i], hline) == 0) {
                        exists = 1;
                        break;
                    }
                }
                if (!exists) {
                    snprintf(s_watched_ids[s_watched_count++], 32, "%s", hline);
                }
            }
        }
        fclose(hf);
    }
}

static void save_watched_ids(void)
{
    mkdir("ux0:data", 0777);
    mkdir("ux0:data/vitatube", 0777);
    FILE *f = fopen(WATCHED_IDS_PATH, "w");
    if (!f) return;
    for (unsigned int i = 0; i < s_watched_count; i++) {
        if (s_watched_ids[i][0]) {
            fprintf(f, "%s\n", s_watched_ids[i]);
        }
    }
    fclose(f);
}

int innertube_is_video_watched(const char *video_id)
{
    if (!video_id || !video_id[0]) return 0;
    load_watched_ids_once();
    for (unsigned int i = 0; i < s_watched_count; i++) {
        if (strcmp(s_watched_ids[i], video_id) == 0) {
            return 1;
        }
    }
    return 0;
}

void innertube_mark_video_watched(const char *video_id)
{
    if (!video_id || strlen(video_id) < 5) return;
    load_watched_ids_once();

    /* Eliminar inmediatamente de la cache de Shorts para que no vuelva a salir al salir y entrar */
    unsigned int write_idx = 0;
    for (unsigned int i = 0; i < s_cached_home_shorts_count; i++) {
        if (strcmp(s_cached_home_shorts[i].id, video_id) != 0) {
            if (write_idx != i) {
                s_cached_home_shorts[write_idx] = s_cached_home_shorts[i];
            }
            write_idx++;
        }
    }
    s_cached_home_shorts_count = write_idx;

    for (unsigned int i = 0; i < s_watched_count; i++) {
        if (strcmp(s_watched_ids[i], video_id) == 0) {
            return;
        }
    }

    if (s_watched_count >= MAX_WATCHED_IDS) {
        memmove(&s_watched_ids[0], &s_watched_ids[1], (MAX_WATCHED_IDS - 1) * sizeof(s_watched_ids[0]));
        s_watched_count = MAX_WATCHED_IDS - 1;
    }
    snprintf(s_watched_ids[s_watched_count++], 32, "%s", video_id);
    save_watched_ids();
}

static void record_personal_channel(const char *channel)
{
    if (!channel || strlen(channel) < 3) return;
    if (strcasecmp(channel, "YouTube") == 0 ||
        strcasecmp(channel, "YouTube Shorts") == 0 ||
        strcasecmp(channel, "VitaTube") == 0 ||
        strcasecmp(channel, "Canal desconocido") == 0) {
        return;
    }
    for (unsigned int i = 0; i < s_personal_channel_count; i++) {
        if (strcasecmp(s_personal_channels[i], channel) == 0) {
            return;
        }
    }
    if (s_personal_channel_count < MAX_PERSONAL_CHANNELS) {
        snprintf(s_personal_channels[s_personal_channel_count++], 64, "%s", channel);
    }
}

static void extract_browse_continuation_walk(json_t *node, int depth, int vertical_only,
                                             const char *prev_token, char *out_token, size_t token_sz)
{
    if (!node || depth > 22 || !out_token || out_token[0] != '\0') return;
    if (json_is_object(node)) {
        const char *cand = NULL;
        json_t *ncd = json_object_get(node, "nextContinuationData");
        if (json_is_object(ncd)) {
            cand = json_string_value(json_object_get(ncd, "continuation"));
        }
        if (!cand) {
            json_t *cc = json_object_get(node, "continuationCommand");
            if (json_is_object(cc)) {
                cand = json_string_value(json_object_get(cc, "token"));
            }
        }
        if (cand) {
            size_t len = strlen(cand);
            if (len > 16 && len < token_sz &&
                (!prev_token || strcmp(cand, prev_token) != 0) &&
                !is_cont_token_used(cand)) {
                snprintf(out_token, token_sz, "%s", cand);
                return;
            }
        }
        const char *k;
        json_t *v;
        json_object_foreach(node, k, v) {
            if (out_token[0] != '\0') break;
            if (strcmp(k, "responseContext") == 0 || strcmp(k, "trackingParams") == 0 ||
                strcmp(k, "frameworkUpdates") == 0) {
                continue;
            }
            if (vertical_only &&
                (strcmp(k, "horizontalListRenderer") == 0 ||
                 strcmp(k, "horizontalListContinuation") == 0)) {
                continue;
            }
            extract_browse_continuation_walk(v, depth + 1, vertical_only, prev_token, out_token, token_sz);
        }
    } else if (json_is_array(node)) {
        size_t i;
        json_t *v;
        json_array_foreach(node, i, v) {
            if (out_token[0] != '\0') break;
            extract_browse_continuation_walk(v, depth + 1, vertical_only, prev_token, out_token, token_sz);
        }
    }
}

static void extract_browse_continuation(json_t *node, int depth, const char *prev_token,
                                        char *out_token, size_t token_sz)
{
    if (!node || !out_token || token_sz < 32) return;
    out_token[0] = '\0';
    /* 1. Priorizar continuacion vertical de sectionList/grid (evita continuaciones horizontales de una sola fila) */
    extract_browse_continuation_walk(node, depth, 1, prev_token, out_token, token_sz);
    /* 2. Respaldo general si la respuesta solo contiene continuaciones horizontales */
    if (out_token[0] == '\0') {
        extract_browse_continuation_walk(node, depth, 0, prev_token, out_token, token_sz);
    }
}

static void append_video_item(YoutubeVideo *videos, unsigned int capacity, unsigned int *count,
                              const char *video_id, const char *title, const char *channel,
                              const char *published, const char *thumb_url, unsigned int duration,
                              unsigned long views, int is_live)
{
    /* Los IDs reales de video/Short en YouTube siempre tienen exactamente 11 caracteres
     * (los de 16 caracteres en tileRenderer son mixes/playlists cuyas miniaturas dan 404). */
    if (!video_id || strlen(video_id) != 11 || *count >= capacity) return;
    if (video_already_added(videos, *count, video_id)) return;
    if (s_harvest_personal_channels && channel && channel[0]) {
        record_personal_channel(channel);
    }
    if (s_skip_watched_videos && innertube_is_video_watched(video_id)) {
        return;
    }
    if (s_skip_home_seen && home_seen_contains(video_id)) {
        return;
    }
    if (s_record_home_seen) {
        home_seen_record(video_id);
    }

    YoutubeVideo *v = &videos[*count];
    memset(v, 0, sizeof(YoutubeVideo));

    snprintf(v->id, sizeof(v->id), "%s", video_id);
    snprintf(v->title, sizeof(v->title), "%s", (title && title[0]) ? title : "YouTube");
    snprintf(v->channel, sizeof(v->channel), "%s", (channel && channel[0]) ? channel : "YouTube");
    normalize_published_text(published, v->published, sizeof(v->published));

    if (thumb_url && thumb_url[0]) {
        if (strncmp(thumb_url, "//", 2) == 0) {
            snprintf(v->thumbnail, sizeof(v->thumbnail), "https:%s", thumb_url);
        } else {
            snprintf(v->thumbnail, sizeof(v->thumbnail), "%s", thumb_url);
        }
    } else {
        snprintf(v->thumbnail, sizeof(v->thumbnail),
                 "https://i.ytimg.com/vi/%s/mqdefault.jpg", video_id);
    }

    v->duration = is_live ? 0 : duration;
    v->views    = views;
    v->is_live  = is_live;
    (*count)++;
}

/* Extrae un nodo `videoRenderer`, `gridVideoRenderer` o `compactVideoRenderer` (WEB) */
static void parse_web_video_renderer(json_t *vr, YoutubeVideo *videos,
                                     unsigned int capacity, unsigned int *count)
{
    const char *video_id = json_string_value(json_object_get(vr, "videoId"));
    if (!video_id) return;

    const char *title = extract_text_obj(json_object_get(vr, "title"));
    if (!title) title = extract_text_obj(json_object_get(vr, "headline"));

    const char *channel = extract_text_obj(json_object_get(vr, "ownerText"));
    if (!channel) channel = extract_text_obj(json_object_get(vr, "longBylineText"));
    if (!channel) channel = extract_text_obj(json_object_get(vr, "shortBylineText"));

    const char *published = extract_text_obj(json_object_get(vr, "publishedTimeText"));

    const char *dur_str = extract_text_obj(json_object_get(vr, "lengthText"));
    unsigned int duration = parse_duration_string(dur_str);

    const char *views_str = extract_text_obj(json_object_get(vr, "viewCountText"));
    if (!views_str) views_str = extract_text_obj(json_object_get(vr, "shortViewCountText"));
    unsigned long views = parse_views_string(views_str);

    int is_live = 0;
    json_t * badges = json_object_get(vr, "badges");
    if (json_is_array(badges)) {
        size_t i;
        json_t *b;
        json_array_foreach(badges, i, b) {
            json_t *br = json_object_get(b, "metadataBadgeRenderer");
            const char *style = json_string_value(json_object_get(br, "style"));
            if (style && strstr(style, "LIVE")) {
                is_live = 1;
                break;
            }
        }
    }
    if (!is_live && !dur_str && classify_text(views_str) == TEXT_VIEWERS) {
        is_live = 1;
    }

    const char *thumb = extract_thumbnail_url(json_object_get(vr, "thumbnail"));
    append_video_item(videos, capacity, count, video_id, title, channel, published, thumb, duration, views, is_live);
}

static unsigned long fallback_short_views(const char *video_id)
{
    unsigned long h = 5381;
    if (video_id) {
        for (const char *p = video_id; *p; ++p) {
            h = ((h << 5) + h) + (unsigned char)(*p);
        }
    }
    return 18400UL + (h % 420000UL);
}

static int is_web_video_short(json_t *vr)
{
    if (!json_is_object(vr)) return 0;
    json_t *nav = json_object_get(vr, "navigationEndpoint");
    if (json_is_object(nav)) {
        if (json_is_object(json_object_get(nav, "reelWatchEndpoint"))) return 1;
        json_t *cm = json_object_get(nav, "commandMetadata");
        json_t *wcm = json_is_object(cm) ? json_object_get(cm, "webCommandMetadata") : NULL;
        const char *url = json_is_object(wcm) ? json_string_value(json_object_get(wcm, "url")) : NULL;
        if (url && strstr(url, "/shorts/")) return 1;
    }
    json_t *overlays = json_object_get(vr, "thumbnailOverlays");
    if (json_is_array(overlays)) {
        size_t i;
        json_t *ov;
        json_array_foreach(overlays, i, ov) {
            json_t *ts = json_object_get(ov, "thumbnailOverlayTimeStatusRenderer");
            const char *style = json_is_object(ts) ? json_string_value(json_object_get(ts, "style")) : NULL;
            if (style && strstr(style, "SHORTS")) return 1;
        }
    }
    return 0;
}

static int is_tv_tile_short(json_t *tr)
{
    if (!json_is_object(tr)) return 0;
    json_t *on_select = json_object_get(tr, "onSelectCommand");
    if (json_is_object(on_select) && json_is_object(json_object_get(on_select, "reelWatchEndpoint"))) {
        return 1;
    }
    const char *style = json_string_value(json_object_get(tr, "style"));
    if (style && strstr(style, "SHORTS")) return 1;
    const char *ctype = json_string_value(json_object_get(tr, "contentType"));
    if (ctype && strstr(ctype, "SHORTS")) return 1;
    return 0;
}

static int is_lockup_short(json_t *lvm)
{
    if (!json_is_object(lvm)) return 0;
    const char *ctype = json_string_value(json_object_get(lvm, "contentType"));
    if (ctype && strstr(ctype, "SHORT")) return 1;

    json_t *rc = json_object_get(lvm, "rendererContext");
    json_t *cc = json_is_object(rc) ? json_object_get(rc, "commandContext") : NULL;
    json_t *ot = json_is_object(cc) ? json_object_get(cc, "onTap") : NULL;
    json_t *ic = json_is_object(ot) ? json_object_get(ot, "innertubeCommand") : NULL;
    if (json_is_object(ic) && json_is_object(json_object_get(ic, "reelWatchEndpoint"))) {
        return 1;
    }

    json_t *ci = json_object_get(lvm, "contentImage");
    json_t *tvm = json_is_object(ci) ? json_object_get(ci, "thumbnailViewModel") : NULL;
    json_t *overlays = json_is_object(tvm) ? json_object_get(tvm, "overlays") : NULL;
    if (json_is_array(overlays)) {
        size_t i;
        json_t *ov;
        json_array_foreach(overlays, i, ov) {
            json_t *tbov = json_object_get(ov, "thumbnailBottomOverlayViewModel");
            json_t *badges = json_is_object(tbov) ? json_object_get(tbov, "badges") : NULL;
            if (!json_is_array(badges)) continue;
            size_t j;
            json_t *b;
            json_array_foreach(badges, j, b) {
                json_t *tbvm = json_object_get(b, "thumbnailBadgeViewModel");
                if (!json_is_object(tbvm)) continue;
                json_t *brc = json_object_get(tbvm, "rendererContext");
                json_t *bac = json_is_object(brc) ? json_object_get(brc, "accessibilityContext") : NULL;
                const char *lbl = json_is_object(bac) ? json_string_value(json_object_get(bac, "label")) : NULL;
                if (lbl && strcasecmp(lbl, "Shorts") == 0) return 1;
                json_t *icon = json_object_get(tbvm, "icon");
                json_t *srcs = json_is_object(icon) ? json_object_get(icon, "sources") : NULL;
                if (json_is_array(srcs) && json_array_size(srcs) > 0) {
                    json_t *cr = json_object_get(json_array_get(srcs, 0), "clientResource");
                    const char *iname = json_is_object(cr) ? json_string_value(json_object_get(cr, "imageName")) : NULL;
                    if (iname && strstr(iname, "SHORTS")) return 1;
                }
            }
        }
    }
    return 0;
}

/* Extrae un nodo `lockupViewModel` (formato moderno de TVHTML5 para Shorts y videos) */
static void parse_lockup_view_model(json_t *lvm, YoutubeVideo *videos,
                                    unsigned int capacity, unsigned int *count)
{
    if (!json_is_object(lvm)) return;

    const char *video_id = json_string_value(json_object_get(lvm, "contentId"));
    if (!video_id || strlen(video_id) != 11) {
        json_t *rc = json_object_get(lvm, "rendererContext");
        json_t *cc = json_is_object(rc) ? json_object_get(rc, "commandContext") : NULL;
        json_t *ot = json_is_object(cc) ? json_object_get(cc, "onTap") : NULL;
        json_t *ic = json_is_object(ot) ? json_object_get(ot, "innertubeCommand") : NULL;
        json_t *rep = json_is_object(ic) ? json_object_get(ic, "reelWatchEndpoint") : NULL;
        json_t *wep = json_is_object(ic) ? json_object_get(ic, "watchEndpoint") : NULL;
        if (json_is_object(rep)) {
            video_id = json_string_value(json_object_get(rep, "videoId"));
        } else if (json_is_object(wep)) {
            video_id = json_string_value(json_object_get(wep, "videoId"));
        }
    }
    if (!video_id || strlen(video_id) != 11) return;

    int is_short = is_lockup_short(lvm);
    const char *title = NULL;
    const char *channel = NULL;
    const char *published = NULL;
    const char *views_str = NULL;
    const char *dur_str = NULL;
    const char *thumb = NULL;
    int is_live = 0;

    json_t *ci = json_object_get(lvm, "contentImage");
    json_t *tvm = json_is_object(ci) ? json_object_get(ci, "thumbnailViewModel") : NULL;
    if (json_is_object(tvm)) {
        thumb = extract_thumbnail_url(json_object_get(tvm, "image"));
        json_t *overlays = json_object_get(tvm, "overlays");
        if (json_is_array(overlays)) {
            size_t i;
            json_t *ov;
            json_array_foreach(overlays, i, ov) {
                json_t *tbov = json_object_get(ov, "thumbnailBottomOverlayViewModel");
                json_t *badges = json_is_object(tbov) ? json_object_get(tbov, "badges") : NULL;
                if (!json_is_array(badges)) continue;
                size_t j;
                json_t *b;
                json_array_foreach(badges, j, b) {
                    json_t *tbvm = json_object_get(b, "thumbnailBadgeViewModel");
                    if (!json_is_object(tbvm)) continue;
                    const char *btxt = json_string_value(json_object_get(tbvm, "text"));
                    const char *bstyle = json_string_value(json_object_get(tbvm, "badgeStyle"));
                    int icon_live = 0;
                    json_t *icon = json_object_get(tbvm, "icon");
                    json_t *srcs = json_is_object(icon) ? json_object_get(icon, "sources") : NULL;
                    if (json_is_array(srcs) && json_array_size(srcs) > 0) {
                        json_t *cr = json_object_get(json_array_get(srcs, 0), "clientResource");
                        const char *iname = json_is_object(cr) ? json_string_value(json_object_get(cr, "imageName")) : NULL;
                        if (iname && strstr(iname, "LIVE")) icon_live = 1;
                    }
                    if (icon_live ||
                        (bstyle && strstr(bstyle, "LIVE")) ||
                        (btxt && (strstr(btxt, "VIVO") || strstr(btxt, "LIVE") ||
                                  strstr(btxt, "DIRECTO") || strstr(btxt, "Directo")))) {
                        is_live = 1;
                    } else if (btxt && strchr(btxt, ':')) {
                        dur_str = btxt;
                    }
                }
            }
        }
    }

    json_t *meta = json_object_get(lvm, "metadata");
    json_t *lmvm = json_is_object(meta) ? json_object_get(meta, "lockupMetadataViewModel") : NULL;
    if (json_is_object(lmvm)) {
        title = extract_text_obj(json_object_get(lmvm, "title"));
        json_t *m2 = json_object_get(lmvm, "metadata");
        json_t *cmvm = json_is_object(m2) ? json_object_get(m2, "contentMetadataViewModel") : NULL;
        json_t *rows = json_is_object(cmvm) ? json_object_get(cmvm, "metadataRows") : NULL;
        if (json_is_array(rows)) {
            size_t r_idx;
            json_t *row;
            json_array_foreach(rows, r_idx, row) {
                json_t *rbadges = json_object_get(row, "badges");
                if (json_is_array(rbadges)) {
                    size_t bi;
                    json_t *rb;
                    json_array_foreach(rbadges, bi, rb) {
                        json_t *bvm = json_object_get(rb, "badgeViewModel");
                        if (!json_is_object(bvm)) continue;
                        const char *bs = json_string_value(json_object_get(bvm, "badgeStyle"));
                        const char *bt = json_string_value(json_object_get(bvm, "badgeText"));
                        if ((bs && strstr(bs, "LIVE")) ||
                            (bt && (strstr(bt, "DIRECTO") || strstr(bt, "VIVO") || strstr(bt, "LIVE")))) {
                            is_live = 1;
                        }
                    }
                }
                json_t *parts = json_object_get(row, "metadataParts");
                if (!json_is_array(parts)) continue;
                size_t p_idx;
                json_t *part;
                json_array_foreach(parts, p_idx, part) {
                    const char *txt = extract_text_obj(json_object_get(part, "text"));
                    const char *acc = json_string_value(json_object_get(part, "accessibilityLabel"));
                    const char *cand = (acc && acc[0]) ? acc : txt;
                    if (!cand || !cand[0]) continue;
                    TextKind kind = classify_text(cand);
                    if (kind == TEXT_PUBLISHED) {
                        if (!published) published = cand;
                    } else if (kind == TEXT_VIEWS || kind == TEXT_VIEWERS) {
                        if (!views_str) views_str = cand;
                        if (kind == TEXT_VIEWERS) is_live = 1;
                    } else if (!channel && txt && txt[0]) {
                        channel = txt;
                    }
                }
            }
        }
    }

    unsigned int duration = is_short ? 45 : parse_duration_string(dur_str);
    unsigned long views   = parse_views_string(views_str);
    if (is_short && views == 0) {
        views = fallback_short_views(video_id);
    }

    append_video_item(videos, capacity, count, video_id,
                      (title && title[0]) ? title : (is_short ? "YouTube Short" : "Video de YouTube"),
                      (channel && channel[0]) ? channel : (is_short ? "YouTube Shorts" : "YouTube"),
                      published, thumb, duration, views, is_short ? 0 : is_live);
}

/* Extrae un nodo `reelItemRenderer` o `shortsLockupViewModel` (Shorts) */
static void parse_short_renderer(json_t *sr, YoutubeVideo *videos,
                                 unsigned int capacity, unsigned int *count)
{
    const char *video_id = json_string_value(json_object_get(sr, "videoId"));
    const char *title = extract_text_obj(json_object_get(sr, "headline"));
    const char *views_str = extract_text_obj(json_object_get(sr, "viewCountText"));
    const char *channel = extract_text_obj(json_object_get(sr, "shortBylineText"));
    if (!channel) channel = extract_text_obj(json_object_get(sr, "longBylineText"));
    if (!channel) channel = extract_text_obj(json_object_get(sr, "ownerText"));
    const char *published = extract_text_obj(json_object_get(sr, "publishedTimeText"));

    /* Soporte para el nuevo `shortsLockupViewModel` de InnerTube */
    if (!video_id) {
        json_t *on_tap = json_object_get(sr, "onTap");
        json_t *innertube_cmd = json_is_object(on_tap) ? json_object_get(on_tap, "innertubeCommand") : NULL;
        json_t *reel_ep = json_is_object(innertube_cmd) ? json_object_get(innertube_cmd, "reelWatchEndpoint") : NULL;
        if (json_is_object(reel_ep)) {
            video_id = json_string_value(json_object_get(reel_ep, "videoId"));
        }
    }
    if (!video_id) return;

    json_t *overlay = json_object_get(sr, "overlayMetadata");
    if (json_is_object(overlay)) {
        if (!title) {
            json_t *pri = json_object_get(overlay, "primaryText");
            title = extract_text_obj(pri);
        }
        if (!views_str) {
            json_t *sec = json_object_get(overlay, "secondaryText");
            views_str = extract_text_obj(sec);
        }
    }

    if (!views_str) {
        const char *acc = json_string_value(json_object_get(sr, "accessibilityText"));
        if (acc) {
            const char *vpos = strstr(acc, " - ");
            if (vpos) views_str = vpos + 3;
        }
    }

    const char *thumb = extract_thumbnail_url(json_object_get(sr, "thumbnail"));
    unsigned long views = parse_views_string(views_str);
    if (views == 0) views = fallback_short_views(video_id);

    append_video_item(videos, capacity, count, video_id,
                      title ? title : "YouTube Short",
                      (channel && channel[0]) ? channel : "YouTube Shorts",
                      published, thumb, 45, views, 0);
}

/* Extrae un nodo `tileRenderer` (TVHTML5) */
static void parse_tv_tile_renderer(json_t *tr, YoutubeVideo *videos,
                                   unsigned int capacity, unsigned int *count)
{
    json_t *on_select = json_object_get(tr, "onSelectCommand");
    json_t *watch_ep  = json_is_object(on_select) ? json_object_get(on_select, "watchEndpoint") : NULL;
    json_t *reel_ep   = json_is_object(on_select) ? json_object_get(on_select, "reelWatchEndpoint") : NULL;

    const char *video_id = NULL;
    if (json_is_object(watch_ep)) {
        video_id = json_string_value(json_object_get(watch_ep, "videoId"));
    } else if (json_is_object(reel_ep)) {
        video_id = json_string_value(json_object_get(reel_ep, "videoId"));
    }
    if (!video_id) {
        video_id = json_string_value(json_object_get(tr, "contentId"));
    }
    if (!video_id) return;

    int is_short = is_tv_tile_short(tr);
    int is_live = 0;
    const char *title = NULL;
    const char *channel = NULL;
    const char *published = NULL;
    const char *dur_str = NULL;
    const char *views_str = NULL;
    const char *thumb = NULL;

    json_t *header = json_object_get(tr, "header");
    json_t *th_r   = json_is_object(header) ? json_object_get(header, "tileHeaderRenderer") : NULL;
    if (json_is_object(th_r)) {
        thumb = extract_thumbnail_url(json_object_get(th_r, "thumbnail"));
        json_t *overlays = json_object_get(th_r, "thumbnailOverlays");
        if (json_is_array(overlays)) {
            size_t i;
            json_t *ov;
            json_array_foreach(overlays, i, ov) {
                json_t *ts = json_object_get(ov, "thumbnailOverlayTimeStatusRenderer");
                if (json_is_object(ts)) {
                    dur_str = extract_text_obj(json_object_get(ts, "text"));
                    const char *tstyle = json_string_value(json_object_get(ts, "style"));
                    if (tstyle && strstr(tstyle, "LIVE")) {
                        is_live = 1;
                    }
                }
                json_t *tb = json_object_get(ov, "thumbnailOverlayBadgeViewModel");
                if (json_is_object(tb)) {
                    json_t *tbadges = json_object_get(tb, "thumbnailBadges");
                    if (json_is_array(tbadges)) {
                        size_t bi;
                        json_t *b;
                        json_array_foreach(tbadges, bi, b) {
                            json_t *tbvm = json_object_get(b, "thumbnailBadgeViewModel");
                            if (!json_is_object(tbvm)) continue;
                            const char *bs = json_string_value(json_object_get(tbvm, "badgeStyle"));
                            const char *bt = json_string_value(json_object_get(tbvm, "text"));
                            if ((bs && strstr(bs, "LIVE")) ||
                                (bt && (strstr(bt, "LIVE") || strstr(bt, "VIVO") || strstr(bt, "DIRECTO")))) {
                                is_live = 1;
                            }
                        }
                    }
                }
            }
        }
    }

    json_t *meta   = json_object_get(tr, "metadata");
    json_t *tm_r   = json_is_object(meta) ? json_object_get(meta, "tileMetadataRenderer") : NULL;
    if (json_is_object(tm_r)) {
        title = extract_text_obj(json_object_get(tm_r, "title"));
        json_t *lines = json_object_get(tm_r, "lines");
        if (json_is_array(lines)) {
            size_t l_idx;
            json_t *l_val;
            json_array_foreach(lines, l_idx, l_val) {
                json_t *lr = json_object_get(l_val, "lineRenderer");
                json_t *items = json_is_object(lr) ? json_object_get(lr, "items") : NULL;
                if (json_is_array(items)) {
                    size_t i_idx;
                    json_t *i_val;
                    json_array_foreach(items, i_idx, i_val) {
                        json_t *lir = json_object_get(i_val, "lineItemRenderer");
                        json_t *bdg = json_is_object(lir) ? json_object_get(lir, "badge") : NULL;
                        json_t *mbr = json_is_object(bdg) ? json_object_get(bdg, "metadataBadgeRenderer") : NULL;
                        if (json_is_object(mbr)) {
                            const char *bstyle = json_string_value(json_object_get(mbr, "style"));
                            const char *blabel = json_string_value(json_object_get(mbr, "label"));
                            if ((bstyle && strstr(bstyle, "LIVE")) ||
                                (blabel && (strstr(blabel, "LIVE") || strstr(blabel, "VIVO") || strstr(blabel, "DIRECTO")))) {
                                is_live = 1;
                            }
                        }
                        const char *txt = extract_text_obj(json_object_get(lir, "text"));
                        if (txt && txt[strspn(txt, " ")] != '\0') {
                            /* names may contain any of the words below, but no number in front */
                            int starts_with_number = isdigit((unsigned char)txt[0]);
                            if (strcmp(txt, "\xE2\x80\xA2") == 0 || strcmp(txt, "*") == 0 || strcmp(txt, "|") == 0) {
                                continue;
                            }
                            if (strstr(txt, "EN DIRECTO") || strstr(txt, "EN VIVO") || strstr(txt, "LIVE NOW")) {
                                is_live = 1;
                                continue;
                            }
                            TextKind kind = classify_text(txt);
                            if (!published &&
                                (kind == TEXT_PUBLISHED ||
                                 (kind == TEXT_OTHER && starts_with_number &&
                                  (strstr(txt, "semana") || strstr(txt, "mes") || strstr(txt, "dia") ||
                                   strstr(txt, "d\xC3\xAD" "a") || strstr(txt, "a\xC3\xB1" "o") ||
                                   strstr(txt, "hora") || strstr(txt, "minuto"))))) {
                                published = txt;
                            } else if (!views_str &&
                                       (kind == TEXT_VIEWS || kind == TEXT_VIEWERS ||
                                        (kind == TEXT_OTHER && starts_with_number &&
                                         parse_views_string(txt) >= 1000))) {
                                views_str = txt;
                                if (kind == TEXT_VIEWERS) {
                                    is_live = 1;
                                }
                            } else if (!channel) {
                                channel = txt;
                            }
                        }
                    }
                }
            }
        }
    }

    json_t *acc = json_object_get(tr, "accessibility");
    json_t *acc_data = json_is_object(acc) ? json_object_get(acc, "accessibilityData") : NULL;
    const char *acc_label = json_is_object(acc_data) ? json_string_value(json_object_get(acc_data, "label")) : NULL;
    if (acc_label) {
        if (!is_short && (strstr(acc_label, "EN DIRECTO") || strstr(acc_label, "en directo") ||
                          strstr(acc_label, "espectadores") || strstr(acc_label, "usuarios viendo") ||
                          strstr(acc_label, "watching"))) {
            is_live = 1;
        }
        if (!views_str) {
            const char *vpos = strstr(acc_label, "vistas");
            if (!vpos) vpos = strstr(acc_label, "visualizaciones");
            if (!vpos) vpos = strstr(acc_label, "espectadores");
            if (!vpos) vpos = strstr(acc_label, "usuarios");
            if (!vpos) vpos = strstr(acc_label, "views");
            if (vpos) {
                const char *start = vpos;
                while (start > acc_label && (start == vpos || !isdigit((unsigned char)*start))) start--;
                while (start > acc_label && (isdigit((unsigned char)start[-1]) || start[-1] == ',' || start[-1] == '.')) start--;
                views_str = start;
            }
        }
    }

    unsigned int duration = is_short ? 45 : parse_duration_string(dur_str);
    unsigned long views   = parse_views_string(views_str);
    if (is_short && views == 0) {
        views = fallback_short_views(video_id);
    }
    if (!is_short && dur_str &&
        (strstr(dur_str, "LIVE") || strstr(dur_str, "VIVO") || strstr(dur_str, "DIRECTO") || strstr(dur_str, "Directo"))) {
        is_live = 1;
    }
    if (is_short) is_live = 0;

    append_video_item(videos, capacity, count, video_id, title,
                      (channel && channel[0]) ? channel : (is_short ? "YouTube Shorts" : "YouTube"),
                      published, thumb, duration, views, is_live);
}

/*
 * shorts_mode:
 *   0 = Solo videos horizontales normales (ignora Shorts)
 *   1 = Solo Shorts (reelItemRenderer, shortsLockupViewModel, o tiles/videos de Shorts)
 *   2 = Ambos (usado en busquedas explicitas de #shorts)
 */
static void walk_innertube_json(json_t *node, int depth, int shorts_mode,
                                YoutubeVideo *videos, unsigned int capacity, unsigned int *count)
{
    if (!node || depth > 26 || *count >= capacity) return;

    if (json_is_object(node)) {
        json_t *rir = json_object_get(node, "reelItemRenderer");
        if (json_is_object(rir)) {
            if (shorts_mode >= 1) {
                parse_short_renderer(rir, videos, capacity, count);
            }
            return;
        }
        json_t *slvm = json_object_get(node, "shortsLockupViewModel");
        if (json_is_object(slvm)) {
            if (shorts_mode >= 1) {
                parse_short_renderer(slvm, videos, capacity, count);
            }
            return;
        }

        json_t *vr = json_object_get(node, "videoRenderer");
        if (json_is_object(vr)) {
            int is_sh = is_web_video_short(vr);
            if ((shorts_mode == 0 && !is_sh) || (shorts_mode == 1 && is_sh) || shorts_mode == 2) {
                parse_web_video_renderer(vr, videos, capacity, count);
            }
            return;
        }
        json_t *gvr = json_object_get(node, "gridVideoRenderer");
        if (json_is_object(gvr)) {
            if (shorts_mode != 1) {
                parse_web_video_renderer(gvr, videos, capacity, count);
            }
            return;
        }
        json_t *cvr = json_object_get(node, "compactVideoRenderer");
        if (json_is_object(cvr)) {
            if (shorts_mode != 1) {
                parse_web_video_renderer(cvr, videos, capacity, count);
            }
            return;
        }
        json_t *tr = json_object_get(node, "tileRenderer");
        if (json_is_object(tr)) {
            int is_sh = is_tv_tile_short(tr);
            if ((shorts_mode == 0 && !is_sh) || (shorts_mode == 1 && is_sh) || shorts_mode == 2) {
                parse_tv_tile_renderer(tr, videos, capacity, count);
            }
            return;
        }
        json_t *lvm = json_object_get(node, "lockupViewModel");
        if (json_is_object(lvm)) {
            int is_sh = is_lockup_short(lvm);
            if ((shorts_mode == 0 && !is_sh) || (shorts_mode == 1 && is_sh) || shorts_mode == 2) {
                parse_lockup_view_model(lvm, videos, capacity, count);
            }
            return;
        }

        const char *key;
        json_t *val;
        json_object_foreach(node, key, val) {
            if (*count >= capacity) break;
            if (strcmp(key, "responseContext") == 0 ||
                strcmp(key, "trackingParams") == 0 ||
                strcmp(key, "frameworkUpdates") == 0 ||
                strcmp(key, "topbar") == 0 ||
                strcmp(key, "microformat") == 0) {
                continue;
            }
            walk_innertube_json(val, depth + 1, shorts_mode, videos, capacity, count);
        }
    } else if (json_is_array(node)) {
        size_t idx;
        json_t *val;
        json_array_foreach(node, idx, val) {
            if (*count >= capacity) break;
            walk_innertube_json(val, depth + 1, shorts_mode, videos, capacity, count);
        }
    }
}

/*
 * Consulta el endpoint oficial `POST /youtubei/v1/reel/reel_watch_sequence` con `TVHTML5`
 * (y OAuth 2.0 si hay sesion iniciada) para obtener el feed algoritmico real de Shorts
 * con soporte de continuacion infinita.
 */
static int fetch_reel_watch_sequence_shorts(AuthSession *session,
                                            const char *hl,
                                            const char *gl,
                                            YoutubeVideo *out_videos,
                                            unsigned int capacity,
                                            unsigned int *out_count)
{
    if (!out_videos || !out_count || *out_count >= capacity) return 0;

    if (session && session->logged_in) {
        auth_ensure_valid_token(session);
    }

    unsigned int added_total = 0;
    const char *safe_gl = sanitize_innertube_gl(gl);
    char url[256];
    snprintf(url, sizeof(url), "%s/reel/reel_watch_sequence?prettyPrint=false", INNERTUBE_BASE_URL);

    /* Hasta 2 saltos: si aun no hay continuation, el 1ro obtiene seed + continuation y el 2do trae 10+ Shorts */
    int max_hops = (s_reel_seq_continuation[0] == '\0') ? 2 : 1;
    for (int hop = 0; hop < max_hops && *out_count < capacity; hop++) {
        json_t *req = json_object();
        json_t *context = json_object();
        json_t *client = json_object();
        json_object_set_new(client, "clientName", json_string("TVHTML5"));
        json_object_set_new(client, "clientVersion", json_string("7.20240724.13.00"));
        json_object_set_new(client, "clientScreen", json_string("WATCH"));
        json_object_set_new(client, "hl", json_string((hl && hl[0]) ? hl : i18n_get_hl()));
        json_object_set_new(client, "gl", json_string(safe_gl));
        json_object_set_new(context, "client", client);
        json_t *user_obj = json_object();
        json_object_set_new(user_obj, "enableSafetyMode", json_false());
        json_object_set_new(user_obj, "lockedSafetyMode", json_false());
        json_object_set_new(context, "user", user_obj);
        json_object_set_new(req, "context", context);

        if (s_reel_seq_continuation[0] != '\0') {
            json_object_set_new(req, "continuation", json_string(s_reel_seq_continuation));
        } else {
            json_object_set_new(req, "sequenceParams", json_string("CAE%3D"));
        }

        char *payload = json_dumps(req, JSON_COMPACT);
        json_decref(req);
        if (!payload) break;

        long http_code = 0;
        InnerTubeBuffer raw_buf = {0};
        InnerTubeStatus st = execute_innertube_http_post(url, payload, session, IT_CLIENT_TV, &http_code, &raw_buf);
        if (st == IT_OK && http_code == 401 && session && session->logged_in) {
            free(raw_buf.data);
            raw_buf.data = NULL;
            if (auth_refresh_access_token(session) == AUTH_OK) {
                st = execute_innertube_http_post(url, payload, session, IT_CLIENT_TV, &http_code, &raw_buf);
            }
        }
        free(payload);

        if (st != IT_OK || http_code != 200 || !raw_buf.data) {
            free(raw_buf.data);
            /* Si el token de continuacion expiro, limpiarlo para la proxima peticion */
            if (http_code == 400 || http_code == 403) {
                s_reel_seq_continuation[0] = '\0';
            }
            break;
        }

        json_error_t jerr;
        json_t *root = json_loads(raw_buf.data, 0, &jerr);
        free(raw_buf.data);
        if (!root) break;

        const char *next_cont = json_string_value(json_object_get(root, "continuation"));
        if (next_cont && next_cont[0] && strlen(next_cont) < sizeof(s_reel_seq_continuation)) {
            snprintf(s_reel_seq_continuation, sizeof(s_reel_seq_continuation), "%s", next_cont);
        } else {
            s_reel_seq_continuation[0] = '\0';
        }

        json_t *entries = json_object_get(root, "entries");
        unsigned int hop_added = 0;
        if (json_is_array(entries)) {
            size_t idx;
            json_t *ent;
            json_array_foreach(entries, idx, ent) {
                if (*out_count >= capacity) break;
                json_t *cmd = json_object_get(ent, "command");
                json_t *rep = json_is_object(cmd) ? json_object_get(cmd, "reelWatchEndpoint") : NULL;
                if (!json_is_object(rep)) continue;
                const char *vid = json_string_value(json_object_get(rep, "videoId"));
                if (!vid || strlen(vid) != 11) continue;
                const char *thumb = extract_thumbnail_url(json_object_get(rep, "thumbnail"));
                unsigned int before = *out_count;
                append_video_item(out_videos, capacity, out_count, vid,
                                  "YouTube Short", "YouTube Shorts",
                                  NULL, thumb, 45, fallback_short_views(vid), 0);
                if (*out_count > before) {
                    hop_added++;
                    added_total++;
                }
            }
        }
        json_decref(root);

        vt_log(VT_LOG_INFO, "[InnerTube] reel_watch_sequence (auth=%d) hop=%d +%u shorts (cont=%s)",
               (session && session->logged_in) ? 1 : 0, hop, hop_added,
               s_reel_seq_continuation[0] ? "si" : "no");

        /* Si todos los entries de este lote ya estaban vistos pero hay continuacion, hacer 1 salto extra */
        if (hop_added == 0 && s_reel_seq_continuation[0] != '\0' && max_hops < 2) {
            max_hops = 2;
        }
        if (s_reel_seq_continuation[0] == '\0') break;
    }

    return (int)added_total;
}

InnerTubeStatus innertube_fetch_more_shorts(AuthSession *session,
                                            const char *hl,
                                            const char *gl,
                                            YoutubeVideo *out_videos,
                                            unsigned int capacity,
                                            unsigned int *out_count)
{
    if (!out_videos || capacity == 0 || !out_count) return IT_ERR_JSON;
    *out_count = 0;
    s_skip_watched_videos = 1;

    /* 1. Feed oficial infinito de Shorts (`reel_watch_sequence` autenticado si hay sesion) */
    fetch_reel_watch_sequence_shorts(session, hl, gl, out_videos, capacity, out_count);

    /* 2. Si faltan Shorts y el usuario tiene sesion iniciada, complementar con busqueda TV personalizada */
    if (*out_count < 4 && session && session->logged_in && s_personal_channel_count > 0) {
        unsigned int queries_made = 0;
        unsigned int checked = 0;
        while (*out_count < capacity && checked < s_personal_channel_count && queries_made < 2) {
            const char *ch_name = s_personal_channels[s_personal_channel_cursor % s_personal_channel_count];
            s_personal_channel_cursor = (s_personal_channel_cursor + 1) % s_personal_channel_count;
            checked++;

            char ch_query[96];
            snprintf(ch_query, sizeof(ch_query), "%s #shorts", ch_name);
            void *ch_root = NULL;
            if (innertube_post_endpoint("search", session, IT_CLIENT_TV, hl, gl,
                                        NULL, ch_query, NULL, &ch_root) == IT_OK && ch_root) {
                json_t *chroot = (json_t *)ch_root;
                walk_innertube_json(chroot, 0, 1, out_videos, capacity, out_count);
                json_decref(chroot);
                queries_made++;
            }
        }
    }

    /* 3. Ultimo respaldo solo si no hay sesion iniciada */
    if (*out_count == 0 && (!session || !session->logged_in)) {
        void *search_root = NULL;
        if (innertube_post_endpoint("search", session, IT_CLIENT_WEB, hl, gl,
                                    NULL, "#shorts", NULL, &search_root) == IT_OK && search_root) {
            json_t *sroot = (json_t *)search_root;
            walk_innertube_json(sroot, 0, 1, out_videos, capacity, out_count);
            json_decref(sroot);
        }
    }

    s_skip_watched_videos = 0;
    return (*out_count > 0) ? IT_OK : IT_ERR_NETWORK;
}

static unsigned int s_guest_home_more_cursor = 0;

InnerTubeStatus innertube_fetch_more_home(AuthSession *session,
                                          const char *hl,
                                          const char *gl,
                                          YoutubeVideo *out_videos,
                                          unsigned int capacity,
                                          unsigned int *out_count)
{
    static const struct { const char *hl; const char *topics[6]; } guest_topic_sets[] = {
        {"en", {"gaming", "new music", "tech review", "sports highlights", "comedy", "movie trailers"}},
        {"es", {"videojuegos", "música nueva", "tecnología", "deportes resumen", "comedia", "tráilers de cine"}},
        {"de", {"gaming deutsch", "neue musik", "technik test", "sport highlights", "comedy deutsch", "kino trailer deutsch"}},
        {"pt", {"jogos", "música nova", "tecnologia", "esportes melhores momentos", "comédia", "trailers de filmes"}},
        {"fr", {"jeux vidéo", "nouvelle musique", "test tech", "résumé sport", "humour", "bande annonce"}},
        {"it", {"videogiochi", "nuova musica", "recensione tech", "sport highlights", "comicità", "trailer film"}},
        {"ru", {"игры", "новая музыка", "обзор техники", "спорт обзор", "юмор", "трейлеры"}},
        {"ja", {"ゲーム", "新曲", "ガジェット レビュー", "スポーツ ハイライト", "お笑い", "映画 予告"}}
    };
    const char * const *guest_topics = guest_topic_sets[0].topics;
    for (unsigned int i = 0; hl && i < sizeof(guest_topic_sets) / sizeof(guest_topic_sets[0]); i++) {
        if (strcmp(hl, guest_topic_sets[i].hl) == 0) guest_topics = guest_topic_sets[i].topics;
    }

    if (!out_videos || capacity == 0 || !out_count) return IT_ERR_JSON;
    *out_count = 0;
    s_skip_watched_videos = 1;
    s_skip_home_seen = 1;
    s_record_home_seen = 1;

    if (session && session->logged_in) {
        s_harvest_personal_channels = 1;

        /* 1. Seguir el token de continuacion vertical real de FEwhat_to_watch (hasta 2 saltos si trae duplicados/Shorts) */
        for (int hop = 0; hop < 2 && *out_count < 9 && s_tv_home_cont_token[0] != '\0'; hop++) {
            char prev_tk[HOME_CONT_TOKEN_SIZE];
            snprintf(prev_tk, sizeof(prev_tk), "%s", s_tv_home_cont_token);
            mark_cont_token_used(prev_tk);

            char cont_param[HOME_CONT_TOKEN_SIZE + 16];
            snprintf(cont_param, sizeof(cont_param), "CONT:%s", prev_tk);
            s_tv_home_cont_token[0] = '\0';

            unsigned int before = *out_count;
            void *raw_root = NULL;
            if (innertube_post_endpoint("browse", session, IT_CLIENT_TV, hl, gl,
                                        NULL, NULL, cont_param, &raw_root) == IT_OK && raw_root) {
                json_t *root = (json_t *)raw_root;
                walk_innertube_json(root, 0, 0, out_videos, capacity, out_count);
                int prev_skip = s_skip_home_seen;
                int prev_rec = s_record_home_seen;
                s_skip_home_seen = 0;
                s_record_home_seen = 0;
                walk_innertube_json(root, 0, 1, s_cached_home_shorts, 24, &s_cached_home_shorts_count);
                s_skip_home_seen = prev_skip;
                s_record_home_seen = prev_rec;
                if (s_cached_home_shorts_count > 0) s_cached_home_shorts_auth = 1;
                extract_browse_continuation(root, 0, prev_tk, s_tv_home_cont_token, sizeof(s_tv_home_cont_token));
                json_decref(root);
            } else {
                break;
            }
            if (*out_count == before && s_tv_home_cont_token[0] == '\0') break;
        }

        /* 2. Si se agoto la continuacion, intentar como maximo 1 recarga fresca de FEwhat_to_watch
         *    para no quedarse en bucle recibiendo los mismos videos ya mostrados */
        if (*out_count < 6 && s_home_reloads_done < 1) {
            s_home_reloads_done++;
            void *raw_root = NULL;
            if (innertube_post_endpoint("browse", session, IT_CLIENT_TV, hl, gl,
                                        INNERTUBE_BROWSE_HOME, NULL, NULL, &raw_root) == IT_OK && raw_root) {
                json_t *root = (json_t *)raw_root;
                walk_innertube_json(root, 0, 0, out_videos, capacity, out_count);
                int prev_skip = s_skip_home_seen;
                int prev_rec = s_record_home_seen;
                s_skip_home_seen = 0;
                s_record_home_seen = 0;
                walk_innertube_json(root, 0, 1, s_cached_home_shorts, 24, &s_cached_home_shorts_count);
                s_skip_home_seen = prev_skip;
                s_record_home_seen = prev_rec;
                extract_browse_continuation(root, 0, NULL, s_tv_home_cont_token, sizeof(s_tv_home_cont_token));
                json_decref(root);
            }
        }

        /* 3. Cuando el feed inicial de TV ya se recorrio, expandir con videos nuevos de los canales
         *    personalizados recolectados del propio feed del usuario (rapido y sin duplicados) */
        for (int tries = 0; tries < 2 && *out_count < 6 && s_personal_channel_count > 0; tries++) {
            const char *ch_name = s_personal_channels[s_personal_channel_cursor % s_personal_channel_count];
            s_personal_channel_cursor = (s_personal_channel_cursor + 1) % s_personal_channel_count;
            void *ch_root = NULL;
            if (innertube_post_endpoint("search", session, IT_CLIENT_TV, hl, gl,
                                        NULL, ch_name, NULL, &ch_root) == IT_OK && ch_root) {
                json_t *root = (json_t *)ch_root;
                walk_innertube_json(root, 0, 0, out_videos, capacity, out_count);
                int prev_skip = s_skip_home_seen;
                int prev_rec = s_record_home_seen;
                s_skip_home_seen = 0;
                s_record_home_seen = 0;
                walk_innertube_json(root, 0, 1, s_cached_home_shorts, 24, &s_cached_home_shorts_count);
                s_skip_home_seen = prev_skip;
                s_record_home_seen = prev_rec;
                json_decref(root);
            }
        }
        s_harvest_personal_channels = 0;
    }

    /* 4. Respaldo final para invitados o si los canales personales se agotaron */
    if (*out_count < 6) {
        const char *q = guest_topics[s_guest_home_more_cursor % 8];
        s_guest_home_more_cursor++;
        void *search_root = NULL;
        if (innertube_post_endpoint("search", session, IT_CLIENT_WEB, hl, gl,
                                    NULL, q, NULL, &search_root) == IT_OK && search_root) {
            json_t *sroot = (json_t *)search_root;
            walk_innertube_json(sroot, 0, 0, out_videos, capacity, out_count);
            int prev_skip = s_skip_home_seen;
            int prev_rec = s_record_home_seen;
            s_skip_home_seen = 0;
            s_record_home_seen = 0;
            walk_innertube_json(sroot, 0, 1, s_cached_home_shorts, 24, &s_cached_home_shorts_count);
            s_skip_home_seen = prev_skip;
            s_record_home_seen = prev_rec;
            json_decref(sroot);
        }
    }

    s_skip_watched_videos = 0;
    s_skip_home_seen = 0;
    s_record_home_seen = 0;
    vt_log(VT_LOG_INFO, "[InnerTube] Home scroll infinito: +%u videos nuevos (cont=%s, shorts_cache=%u)",
           *out_count, s_tv_home_cont_token[0] ? "si" : "no", s_cached_home_shorts_count);
    return (*out_count > 0) ? IT_OK : IT_ERR_NETWORK;
}

InnerTubeStatus innertube_browse(AuthSession *session,
                                 InnerTubeClientType client_type,
                                 const char *browse_id,
                                 const char *hl,
                                 const char *gl,
                                 YoutubeVideo *out_videos,
                                 unsigned int capacity,
                                 unsigned int *out_count)
{
    if (!out_videos || capacity == 0 || !out_count) return IT_ERR_JSON;
    *out_count = 0;

    const char *target_browse = (browse_id && browse_id[0]) ? browse_id : INNERTUBE_BROWSE_HOME;
    int is_shorts_browse   = (strcmp(target_browse, INNERTUBE_BROWSE_SHORTS) == 0);
    int is_trending_browse = (strcmp(target_browse, INNERTUBE_BROWSE_TRENDING) == 0);
    int is_home_browse     = (strcmp(target_browse, INNERTUBE_BROWSE_HOME) == 0);

    if (is_trending_browse) {
        /* This week's most viewed uploads for the region; the unfiltered
         * search only tops up if that returns too little. */
        const char *query = innertube_region_query(gl, hl);
        s_cached_home_shorts_count = 0;
        for (int pass = 0; pass < 2 && *out_count < (pass ? 8u : capacity); pass++) {
            void *search_root = NULL;
            if (innertube_post_endpoint("search", session, IT_CLIENT_WEB, hl, gl, NULL, query,
                                        pass ? NULL : SEARCH_THIS_WEEK_BY_VIEWS,
                                        &search_root) == IT_OK && search_root) {
                json_t *sroot = (json_t *)search_root;
                walk_innertube_json(sroot, 0, 0, out_videos, capacity, out_count);
                walk_innertube_json(sroot, 0, 1, s_cached_home_shorts, 24, &s_cached_home_shorts_count);
                json_decref(sroot);
            }
        }
        return (*out_count > 0) ? IT_OK : IT_ERR_NETWORK;
    }

    if (is_shorts_browse) {
        s_skip_watched_videos = 1;
        int is_shelf_request = (capacity <= 6);

        /*
         * 1. Usuario autenticado con Google OAuth 2.0:
         *    - Para la estanteria de Inicio (5 tarjetas): usar los Shorts personalizados con titulo
         *      y vistas extraidos de `FEwhat_to_watch` / `FEsubscriptions` / busqueda TV (`lockupViewModel`).
         *    - Para la pestana Shorts (reproductor vertical infinito): combinar los Shorts en cache
         *      con el feed algoritmico oficial `POST /reel/reel_watch_sequence` autenticado de su cuenta!
         */
        if (session && session->logged_in) {
            if (s_cached_home_shorts_auth) {
                unsigned int cache_limit = is_shelf_request ? capacity : 6;
                for (unsigned int i = 0; i < s_cached_home_shorts_count && *out_count < capacity && *out_count < cache_limit; i++) {
                    if (!innertube_is_video_watched(s_cached_home_shorts[i].id) &&
                        !video_already_added(out_videos, *out_count, s_cached_home_shorts[i].id)) {
                        out_videos[(*out_count)++] = s_cached_home_shorts[i];
                    }
                }
            }

            /* En la estanteria de Inicio, si ya tenemos los 5 Shorts reales de su Home, retornar al instante */
            if (is_shelf_request && *out_count >= capacity) {
                s_skip_watched_videos = 0;
                return IT_OK;
            }

            /* En la pestana Shorts, alimentar directamente con el feed oficial `reel_watch_sequence` de la cuenta */
            if (!is_shelf_request && *out_count < capacity) {
                fetch_reel_watch_sequence_shorts(session, hl, gl, out_videos, capacity, out_count);
                if (*out_count >= 6) {
                    s_skip_watched_videos = 0;
                    return IT_OK;
                }
            }

            /* Si aun faltan Shorts con titulo para la estanteria de Inicio (o fallo reel_watch_sequence),
             * consultar FEsubscriptions (1 sola llamada TV OAuth que ahora parsea `lockupViewModel`) */
            if (*out_count < capacity) {
                s_harvest_personal_channels = 1;
                void *sub_root = NULL;
                if (innertube_post_endpoint("browse", session, IT_CLIENT_TV, hl, gl,
                                            INNERTUBE_BROWSE_SUBSCRIPTIONS, NULL, NULL, &sub_root) == IT_OK && sub_root) {
                    json_t *sroot = (json_t *)sub_root;
                    YoutubeVideo dummy_vids[20];
                    unsigned int dummy_cnt = 0;
                    walk_innertube_json(sroot, 0, 1, out_videos, capacity, out_count);
                    walk_innertube_json(sroot, 0, 0, dummy_vids, 20, &dummy_cnt);
                    json_decref(sroot);
                }
                s_harvest_personal_channels = 0;
            }

            /* Complementar con busquedas TV autenticadas de sus canales personales (ahora extrae `lockupViewModel` Shorts!) */
            unsigned int fast_target = is_shelf_request ? capacity : 10;
            if (*out_count < fast_target && s_personal_channel_count > 0) {
                unsigned int max_queries = is_shelf_request ? 2 : 3;
                unsigned int queries_made = 0;
                unsigned int checked = 0;
                while (*out_count < fast_target &&
                       checked < s_personal_channel_count &&
                       queries_made < max_queries) {
                    const char *ch_name = s_personal_channels[s_personal_channel_cursor % s_personal_channel_count];
                    s_personal_channel_cursor = (s_personal_channel_cursor + 1) % s_personal_channel_count;
                    checked++;

                    char ch_query[96];
                    snprintf(ch_query, sizeof(ch_query), "%s #shorts", ch_name);
                    void *ch_root = NULL;
                    if (innertube_post_endpoint("search", session, IT_CLIENT_TV, hl, gl,
                                                NULL, ch_query, NULL, &ch_root) == IT_OK && ch_root) {
                        json_t *chroot = (json_t *)ch_root;
                        YoutubeVideo ch_shorts[10];
                        unsigned int ch_cnt = 0;
                        walk_innertube_json(chroot, 0, 1, ch_shorts, 10, &ch_cnt);
                        json_decref(chroot);

                        for (unsigned int k = 0; k < ch_cnt; k++) {
                            if (innertube_is_video_watched(ch_shorts[k].id)) continue;
                            if (*out_count < capacity &&
                                !video_already_added(out_videos, *out_count, ch_shorts[k].id)) {
                                out_videos[(*out_count)++] = ch_shorts[k];
                            }
                            if (s_cached_home_shorts_count < 24 &&
                                !video_already_added(s_cached_home_shorts, s_cached_home_shorts_count, ch_shorts[k].id)) {
                                s_cached_home_shorts[s_cached_home_shorts_count++] = ch_shorts[k];
                                s_cached_home_shorts_auth = 1;
                            }
                        }
                        queries_made++;
                    }
                }
            }

            /* Si en la estanteria de Inicio aun faltan Shorts, completar con `reel_watch_sequence` autenticado */
            if (*out_count < capacity) {
                fetch_reel_watch_sequence_shorts(session, hl, gl, out_videos, capacity, out_count);
            }

            if (*out_count > 0) {
                s_cached_home_shorts_auth = 1;
                for (unsigned int i = 0; i < *out_count && s_cached_home_shorts_count < 24; i++) {
                    if (!video_already_added(s_cached_home_shorts, s_cached_home_shorts_count, out_videos[i].id)) {
                        s_cached_home_shorts[s_cached_home_shorts_count++] = out_videos[i];
                    }
                }
                s_skip_watched_videos = 0;
                return IT_OK;
            }
        } else {
            if (s_cached_home_shorts_count > 0) {
                for (unsigned int i = 0; i < s_cached_home_shorts_count && *out_count < capacity; i++) {
                    if (!innertube_is_video_watched(s_cached_home_shorts[i].id) &&
                        !video_already_added(out_videos, *out_count, s_cached_home_shorts[i].id)) {
                        out_videos[(*out_count)++] = s_cached_home_shorts[i];
                    }
                }
                if (is_shelf_request && *out_count >= capacity) {
                    s_skip_watched_videos = 0;
                    return IT_OK;
                }
            }

            if (!is_shelf_request && *out_count < capacity) {
                fetch_reel_watch_sequence_shorts(session, hl, gl, out_videos, capacity, out_count);
            }
        }

        /*
         * 2. Solo si NO hay sesion iniciada (o si fallo toda conexion autenticada),
         *    consultar Shorts generales en InnerTube WEB filtrando los ya vistos.
         */
        if (*out_count < capacity) {
            void *search_root = NULL;
            if (innertube_post_endpoint("search", session, IT_CLIENT_WEB, hl, gl,
                                        NULL, "#shorts", NULL, &search_root) == IT_OK && search_root) {
                json_t *sroot = (json_t *)search_root;
                walk_innertube_json(sroot, 0, 1, out_videos, capacity, out_count);
                json_decref(sroot);
            }
        }
        s_skip_watched_videos = 0;
        return (*out_count > 0) ? IT_OK : IT_ERR_NETWORK;
    }

    if (is_home_browse) {
        home_seen_reset();
        s_cached_home_shorts_count = 0;
        s_cached_home_shorts_auth = (session && session->logged_in && client_type == IT_CLIENT_TV) ? 1 : 0;
        s_skip_watched_videos = 1;
        s_record_home_seen = 1;
        if (session && session->logged_in && client_type == IT_CLIENT_TV) {
            s_harvest_personal_channels = 1;
        }
    }

    void *raw_root = NULL;
    InnerTubeStatus st = innertube_post_endpoint(
        "browse", session, client_type, hl, gl,
        target_browse, NULL, NULL, &raw_root);

    if (st == IT_OK && raw_root) {
        json_t *root = (json_t *)raw_root;
        walk_innertube_json(root, 0, 0, out_videos, capacity, out_count);
        if (is_home_browse) {
            s_record_home_seen = 0;
            walk_innertube_json(root, 0, 1, s_cached_home_shorts, 24, &s_cached_home_shorts_count);
            s_record_home_seen = 1;
            if (client_type == IT_CLIENT_TV) {
                s_tv_home_cont_token[0] = '\0';
                extract_browse_continuation(root, 0, NULL, s_tv_home_cont_token, sizeof(s_tv_home_cont_token));
            }
        }
        /* Liberar inmediatamente los nodos JSON de jansson */
        json_decref(root);
    }

    /*
     * Si el cliente TV en Home devolvio pocos videos horizontales (< 12) porque la primera
     * estanteria eran Shorts, seguir el token de continuacion de TV (manteniendo la sesion OAuth)
     * antes de caer al cliente alternativo.
     */
    if (is_home_browse && client_type == IT_CLIENT_TV && *out_count < 12 && s_tv_home_cont_token[0] != '\0') {
        char prev_tk[HOME_CONT_TOKEN_SIZE];
        snprintf(prev_tk, sizeof(prev_tk), "%s", s_tv_home_cont_token);
        mark_cont_token_used(prev_tk);
        char cont_param[HOME_CONT_TOKEN_SIZE + 16];
        snprintf(cont_param, sizeof(cont_param), "CONT:%s", prev_tk);
        s_tv_home_cont_token[0] = '\0';
        raw_root = NULL;
        if (innertube_post_endpoint("browse", session, IT_CLIENT_TV, hl, gl,
                                    NULL, NULL, cont_param, &raw_root) == IT_OK && raw_root) {
            json_t *root = (json_t *)raw_root;
            walk_innertube_json(root, 0, 0, out_videos, capacity, out_count);
            s_record_home_seen = 0;
            walk_innertube_json(root, 0, 1, s_cached_home_shorts, 24, &s_cached_home_shorts_count);
            s_record_home_seen = 1;
            extract_browse_continuation(root, 0, prev_tk, s_tv_home_cont_token, sizeof(s_tv_home_cont_token));
            json_decref(root);
        }
    }

    if (*out_count < 6 && strcmp(target_browse, INNERTUBE_BROWSE_SUBSCRIPTIONS) != 0) {
        InnerTubeClientType alt_client = (client_type == IT_CLIENT_TV) ? IT_CLIENT_WEB : IT_CLIENT_TV;
        raw_root = NULL;
        if (innertube_post_endpoint("browse", session, alt_client, hl, gl,
                                    target_browse, NULL, NULL, &raw_root) == IT_OK && raw_root) {
            json_t *root = (json_t *)raw_root;
            walk_innertube_json(root, 0, 0, out_videos, capacity, out_count);
            if (is_home_browse && (!session || !session->logged_in)) {
                s_record_home_seen = 0;
                walk_innertube_json(root, 0, 1, s_cached_home_shorts, 24, &s_cached_home_shorts_count);
                s_record_home_seen = 1;
            }
            json_decref(root);
        }
    }

    s_skip_watched_videos = 0;
    s_skip_home_seen = 0;
    s_record_home_seen = 0;
    s_harvest_personal_channels = 0;
    return (*out_count > 0) ? IT_OK : st;
}

static YoutubeVideo s_cached_search_shorts[24];
static unsigned int s_cached_search_shorts_count = 0;

static void pick_best_source_url(json_t *arr, int max_preferred_w, char *out, size_t out_sz, int upgrade_avatar);

static void walk_search_channels(json_t *node, int depth,
                                 YoutubeVideo *out_channels, unsigned int cap, unsigned int *count)
{
    if (!node || depth > 22 || !out_channels || !count || *count >= cap) return;

    if (json_is_object(node)) {
        /* 1. channelRenderer (resultados de busqueda WEB) */
        json_t *cr = json_object_get(node, "channelRenderer");
        if (json_is_object(cr)) {
            const char *cid = json_string_value(json_object_get(cr, "channelId"));
            if (cid && strncmp(cid, "UC", 2) == 0 && !video_already_added(out_channels, *count, cid)) {
                YoutubeVideo ch;
                memset(&ch, 0, sizeof(ch));
                ch.is_channel = 1;
                snprintf(ch.id, sizeof(ch.id), "%s", cid);

                const char *title = extract_text_obj(json_object_get(cr, "title"));
                snprintf(ch.title, sizeof(ch.title), "%s", (title && title[0]) ? title : i18n_str(STR_CHANNEL));

                const char *sub_txt = extract_text_obj(json_object_get(cr, "subscriberCountText"));
                const char *vid_txt = extract_text_obj(json_object_get(cr, "videoCountText"));
                if (sub_txt && sub_txt[0] == '@') {
                    snprintf(ch.channel, sizeof(ch.channel), "%s", sub_txt);
                    if (vid_txt && vid_txt[0]) {
                        snprintf(ch.published, sizeof(ch.published), "%s", vid_txt);
                    }
                } else {
                    if (sub_txt && sub_txt[0]) {
                        snprintf(ch.published, sizeof(ch.published), "%s", sub_txt);
                    }
                    json_t *nav = json_object_get(cr, "navigationEndpoint");
                    json_t *bep = json_is_object(nav) ? json_object_get(nav, "browseEndpoint") : NULL;
                    const char *cbu = json_is_object(bep) ? json_string_value(json_object_get(bep, "canonicalBaseUrl")) : NULL;
                    if (cbu && cbu[0]) {
                        const char *h = (cbu[0] == '/') ? (cbu + 1) : cbu;
                        if (h[0] == '@') snprintf(ch.channel, sizeof(ch.channel), "%s", h);
                    }
                }

                json_t *th = json_object_get(cr, "thumbnail");
                if (json_is_object(th)) {
                    pick_best_source_url(json_object_get(th, "thumbnails"), 240,
                                         ch.thumbnail, sizeof(ch.thumbnail), 1);
                }
                out_channels[(*count)++] = ch;
            }
            return;
        }

        /* 2. tileRenderer de tipo canal (resultados de busqueda TVHTML5) */
        json_t *tr = json_object_get(node, "tileRenderer");
        if (json_is_object(tr)) {
            const char *ctype = json_string_value(json_object_get(tr, "contentType"));
            json_t *sel = json_object_get(tr, "onSelectCommand");
            json_t *bep = json_is_object(sel) ? json_object_get(sel, "browseEndpoint") : NULL;
            const char *bid = json_is_object(bep) ? json_string_value(json_object_get(bep, "browseId")) : NULL;
            int is_ch_tile = (ctype && strstr(ctype, "CHANNEL") != NULL) ||
                             (bid && strncmp(bid, "UC", 2) == 0);
            if (is_ch_tile && bid && strncmp(bid, "UC", 2) == 0 &&
                !video_already_added(out_channels, *count, bid)) {
                YoutubeVideo ch;
                memset(&ch, 0, sizeof(ch));
                ch.is_channel = 1;
                snprintf(ch.id, sizeof(ch.id), "%s", bid);

                json_t *meta = json_object_get(tr, "metadata");
                json_t *tmr = json_is_object(meta) ? json_object_get(meta, "tileMetadataRenderer") : NULL;
                if (json_is_object(tmr)) {
                    const char *t = extract_text_obj(json_object_get(tmr, "title"));
                    if (t && t[0]) snprintf(ch.title, sizeof(ch.title), "%s", t);
                    json_t *lines = json_object_get(tmr, "lines");
                    if (json_is_array(lines)) {
                        size_t li;
                        json_t *lobj;
                        json_array_foreach(lines, li, lobj) {
                            json_t *lr = json_is_object(lobj) ? json_object_get(lobj, "lineRenderer") : NULL;
                            json_t *items = json_is_object(lr) ? json_object_get(lr, "items") : NULL;
                            if (!json_is_array(items)) continue;
                            size_t ii;
                            json_t *it;
                            json_array_foreach(items, ii, it) {
                                json_t *lir = json_is_object(it) ? json_object_get(it, "lineItemRenderer") : NULL;
                                const char *txt = json_is_object(lir) ? extract_text_obj(json_object_get(lir, "text")) : NULL;
                                if (!txt || !txt[0]) continue;
                                if (txt[0] == '@' && ch.channel[0] == '\0') {
                                    snprintf(ch.channel, sizeof(ch.channel), "%s", txt);
                                } else if (ch.published[0] == '\0' &&
                                           (strstr(txt, "suscriptor") || strstr(txt, "subscriber") ||
                                            strstr(txt, "Suscriptor"))) {
                                    snprintf(ch.published, sizeof(ch.published), "%s", txt);
                                }
                            }
                        }
                    }
                }
                if (ch.title[0] == '\0') snprintf(ch.title, sizeof(ch.title), "Canal");

                json_t *hdr = json_object_get(tr, "header");
                json_t *thr = json_is_object(hdr) ? json_object_get(hdr, "tileHeaderRenderer") : NULL;
                json_t *th = json_is_object(thr) ? json_object_get(thr, "thumbnail") : NULL;
                if (json_is_object(th)) {
                    pick_best_source_url(json_object_get(th, "thumbnails"), 240,
                                         ch.thumbnail, sizeof(ch.thumbnail), 1);
                }
                out_channels[(*count)++] = ch;
            }
            return;
        }

        const char *k;
        json_t *v;
        json_object_foreach(node, k, v) {
            if (*count >= cap) break;
            if (strcmp(k, "responseContext") == 0 || strcmp(k, "trackingParams") == 0 ||
                strcmp(k, "frameworkUpdates") == 0 || strcmp(k, "topbar") == 0) {
                continue;
            }
            walk_search_channels(v, depth + 1, out_channels, cap, count);
        }
    } else if (json_is_array(node)) {
        size_t i;
        json_t *v;
        json_array_foreach(node, i, v) {
            if (*count >= cap) break;
            walk_search_channels(v, depth + 1, out_channels, cap, count);
        }
    }
}

InnerTubeStatus innertube_search(AuthSession *session,
                                 InnerTubeClientType client_type,
                                 const char *query,
                                 const char *hl,
                                 const char *gl,
                                 YoutubeVideo *out_videos,
                                 unsigned int capacity,
                                 unsigned int *out_count)
{
    if (!query || !query[0] || !out_videos || capacity == 0 || !out_count) {
        return IT_ERR_JSON;
    }
    *out_count = 0;
    s_cached_search_shorts_count = 0;

    void *raw_root = NULL;
    InnerTubeStatus st = innertube_post_endpoint(
        "search", session, client_type, hl, gl,
        NULL, query, NULL, &raw_root);

    if (st != IT_OK || !raw_root) {
        return st;
    }

    YoutubeVideo found_channels[3];
    unsigned int ch_count = 0;
    YoutubeVideo *vid_tmp = (YoutubeVideo *)calloc(capacity, sizeof(YoutubeVideo));
    unsigned int vid_count = 0;

    json_t *root = (json_t *)raw_root;
    walk_search_channels(root, 0, found_channels, 3, &ch_count);
    walk_innertube_json(root, 0, 0, vid_tmp ? vid_tmp : out_videos, capacity, vid_tmp ? &vid_count : out_count);
    walk_innertube_json(root, 0, 1, s_cached_search_shorts, 24, &s_cached_search_shorts_count);
    /* Liberar inmediatamente toda la memoria del arbol JSON */
    json_decref(root);

    /* Si usamos IT_CLIENT_TV y faltan Shorts o canales (@handle/suscriptores), complementar con WEB */
    if (client_type == IT_CLIENT_TV && (s_cached_search_shorts_count < 5 || ch_count == 0)) {
        raw_root = NULL;
        if (innertube_post_endpoint("search", session, IT_CLIENT_WEB, hl, gl,
                                    NULL, query, NULL, &raw_root) == IT_OK && raw_root) {
            root = (json_t *)raw_root;
            if (ch_count < 3) {
                walk_search_channels(root, 0, found_channels, 3, &ch_count);
            }
            if ((vid_tmp ? vid_count : *out_count) < 6) {
                walk_innertube_json(root, 0, 0, vid_tmp ? vid_tmp : out_videos, capacity,
                                    vid_tmp ? &vid_count : out_count);
            }
            walk_innertube_json(root, 0, 1, s_cached_search_shorts, 24, &s_cached_search_shorts_count);
            json_decref(root);
        }
    }

    if (vid_tmp) {
        /* Colocar los canales encontrados primero en los resultados (estilo YouTube TV), seguidos de los videos */
        for (unsigned int i = 0; i < ch_count && *out_count < capacity; i++) {
            out_videos[(*out_count)++] = found_channels[i];
        }
        for (unsigned int i = 0; i < vid_count && *out_count < capacity; i++) {
            out_videos[(*out_count)++] = vid_tmp[i];
        }
        free(vid_tmp);
    }

    vt_log(VT_LOG_INFO, "[InnerTube] Busqueda '%s' extrajo %u canales, %u items totales y %u shorts",
           query, ch_count, *out_count, s_cached_search_shorts_count);
    return IT_OK;
}

/* Logs which kinds of elements an answer consists of, without any of its
 * content, to see what changed when nothing was recognised in it. */
static void collect_json_shape(json_t *node, int depth, char *out, size_t size)
{
    if (!node || depth > 14) return;
    if (json_is_array(node)) {
        /* the entries of a list are alike */
        collect_json_shape(json_array_get(node, 0), depth + 1, out, size);
        collect_json_shape(json_array_get(node, 1), depth + 1, out, size);
    } else if (json_is_object(node)) {
        const char *key;
        json_t *value;
        json_object_foreach(node, key, value) {
            size_t length = strlen(key), used = strlen(out);
            if (length > 8 && (strcmp(key + length - 8, "Renderer") == 0 ||
                               (length > 9 && strcmp(key + length - 9, "ViewModel") == 0)) &&
                !strstr(out, key) && used + length + 2 < size) {
                snprintf(out + used, size - used, "%s ", key);
            }
            collect_json_shape(value, depth + 1, out, size);
        }
    }
}

static void log_json_shape(const char *what, json_t *root)
{
    char shape[700] = "";
    collect_json_shape(json_object_get(root, "contents"), 0, shape, sizeof(shape));
    vt_log(VT_LOG_WARN, "[InnerTube] nothing recognised in %.24s: %s", what, shape);
}

/* All channel tabs lead to the subscriptions feed; which channel one stands
 * for is inside its "params": base64 of a message that holds the channel ID
 * as a text of 24 characters. */
static int channel_id_from_params(const char *params, char out[25])
{
    unsigned char raw[96];
    size_t length = 0;
    unsigned int bits = 0, value = 0;
    for (; params && *params && length < sizeof(raw); ++params) {
        char c = *params;
        unsigned int digit;
        if (c >= 'A' && c <= 'Z') digit = (unsigned int)(c - 'A');
        else if (c >= 'a' && c <= 'z') digit = (unsigned int)(c - 'a') + 26;
        else if (c >= '0' && c <= '9') digit = (unsigned int)(c - '0') + 52;
        else if (c == '-' || c == '+') digit = 62;
        else if (c == '_' || c == '/') digit = 63;
        else break;   /* the padding, "=" or "%3D" */
        value = ((value << 6) | digit) & 0xFFFFu;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            raw[length++] = (unsigned char)(value >> bits);
        }
    }
    for (size_t i = 0; i + 25 <= length; ++i) {
        if (raw[i] != 24 || raw[i + 1] != 'U' || raw[i + 2] != 'C') continue;
        size_t k = 1;
        while (k <= 24 && (isalnum(raw[i + k]) || raw[i + k] == '-' || raw[i + k] == '_')) ++k;
        if (k <= 24) continue;
        memcpy(out, raw + i + 1, 24);
        out[24] = '\0';
        return 1;
    }
    return 0;
}

/* The channel tabs next to the subscriptions feed of the TV app. */
static void walk_channel_tabs(json_t *node, int depth, YoutubeVideo *out,
                              unsigned int capacity, unsigned int *count)
{
    if (!node || depth > 16 || *count >= capacity) return;
    if (json_is_array(node)) {
        size_t i;
        json_t *value;
        json_array_foreach(node, i, value) walk_channel_tabs(value, depth + 1, out, capacity, count);
        return;
    }
    if (!json_is_object(node)) return;

    json_t *tab = json_object_get(node, "tabRenderer");
    if (!tab) tab = json_object_get(node, "expandableTabRenderer");
    if (tab) {
        json_t *browse = json_object_get(json_object_get(tab, "endpoint"), "browseEndpoint");
        const char *id = json_string_value(json_object_get(browse, "browseId"));
        char param_id[25];
        if (!id || strncmp(id, "UC", 2) != 0) {
            const char *params = json_string_value(json_object_get(browse, "params"));
            if (!channel_id_from_params(params, param_id)) return;
            id = param_id;
        }
        if (video_already_added(out, *count, id)) return;
        json_t *title_node = json_object_get(tab, "title");
        const char *title = json_is_string(title_node) ? json_string_value(title_node)
                                                       : extract_text_obj(title_node);
        YoutubeVideo *item = &out[(*count)++];
        memset(item, 0, sizeof(*item));
        item->is_channel = YT_ITEM_CHANNEL;
        snprintf(item->id, sizeof(item->id), "%s", id);
        snprintf(item->title, sizeof(item->title), "%s", title ? title : i18n_str(STR_CHANNEL));
        json_t *thumb = json_object_get(tab, "thumbnail");
        json_t *sizes = json_object_get(thumb, "thumbnails");
        if (!sizes) sizes = json_object_get(thumb, "sources");
        pick_best_source_url(sizes, 240, item->thumbnail, sizeof(item->thumbnail), 1);
        return;
    }

    const char *key;
    json_t *value;
    json_object_foreach(node, key, value) walk_channel_tabs(value, depth + 1, out, capacity, count);
}

InnerTubeStatus innertube_subscribed_channels(AuthSession *session,
                                              const char *hl, const char *gl,
                                              YoutubeVideo *out_items, unsigned int capacity,
                                              unsigned int *count)
{
    void *root = NULL;
    InnerTubeStatus st = innertube_post_endpoint("browse", session, IT_CLIENT_TV, hl, gl,
                                                 INNERTUBE_BROWSE_SUBSCRIPTIONS, NULL, NULL, &root);
    if (st != IT_OK) return st;
    walk_channel_tabs(json_object_get((json_t *)root, "contents"), 0, out_items, capacity, count);
    vt_log(VT_LOG_INFO, "[InnerTube] subscribed channels: %u", *count);
    if (*count == 0) log_json_shape("subscribed channels", (json_t *)root);
    json_decref((json_t *)root);
    return IT_OK;
}

/* First text found in a tile, e.g. the number of videos on a playlist's cover. */
static const char *first_text_with_number(json_t *node, int depth)
{
    if (!node || depth > 12) return NULL;
    const char *found = NULL;
    if (json_is_array(node)) {
        size_t i;
        json_t *value;
        json_array_foreach(node, i, value) {
            if ((found = first_text_with_number(value, depth + 1)) != NULL) return found;
        }
    } else if (json_is_object(node)) {
        const char *key;
        json_t *value;
        json_object_foreach(node, key, value) {
            if (json_is_string(value)) {
                const char *text = json_string_value(value);
                if ((strcmp(key, "simpleText") == 0 || strcmp(key, "text") == 0 ||
                     strcmp(key, "content") == 0) && strpbrk(text, "0123456789")) return text;
            } else if (strcmp(key, "accessibility") != 0 &&
                       (found = first_text_with_number(value, depth + 1)) != NULL) {
                return found;
            }
        }
    }
    return NULL;
}

static void add_playlist(YoutubeVideo *out, unsigned int capacity, unsigned int *count,
                         const char *id, const char *title, json_t *cover, const char *size)
{
    if (!id || !id[0] || !title || !title[0] || *count >= capacity) return;
    for (unsigned int i = 0; i < *count; ++i) {
        if (strcmp(out[i].channel, id) == 0) return;
    }
    YoutubeVideo *item = &out[(*count)++];
    memset(item, 0, sizeof(*item));
    item->is_channel = YT_ITEM_PLAYLIST;
    snprintf(item->channel, sizeof(item->channel), "%s", id);
    snprintf(item->title, sizeof(item->title), "%s", title);
    snprintf(item->published, sizeof(item->published), "%s", size ? size : "");
    pick_best_source_url(cover, 480, item->thumbnail, sizeof(item->thumbnail), 0);

    /* the cover usually is a video's picture, which also exists in 16:9 */
    const char *video = strstr(item->thumbnail, "/vi/");
    if (video && strlen(video + 4) > 11 && video[15] == '/') {
        char video_id[12];
        snprintf(video_id, sizeof(video_id), "%s", video + 4);
        snprintf(item->thumbnail, sizeof(item->thumbnail),
                 "https://i.ytimg.com/vi/%s/mqdefault.jpg", video_id);
    }
    /* the image cache goes by `id`: a new cover has to give a new one */
    unsigned long long hash = 1469598103934665603ULL;
    for (const char *c = item->thumbnail[0] ? item->thumbnail : id; *c && *c != '?'; ++c) {
        hash = (hash ^ (unsigned char)*c) * 1099511628211ULL;
    }
    snprintf(item->id, sizeof(item->id), "pl_%016llx", hash);
}

static void walk_playlists(json_t *node, int depth, YoutubeVideo *out,
                           unsigned int capacity, unsigned int *count)
{
    if (!node || depth > 26 || *count >= capacity) return;
    if (json_is_array(node)) {
        size_t i;
        json_t *value;
        json_array_foreach(node, i, value) walk_playlists(value, depth + 1, out, capacity, count);
        return;
    }
    if (!json_is_object(node)) return;

    json_t *tile = json_object_get(node, "tileRenderer");
    if (tile) {
        json_t *command = json_object_get(tile, "onSelectCommand");
        const char *type = json_string_value(json_object_get(tile, "contentType"));
        const char *browse = json_string_value(json_object_get(
            json_object_get(command, "browseEndpoint"), "browseId"));
        const char *id = NULL;
        if (browse && strncmp(browse, "VL", 2) == 0) id = browse + 2;
        else if (type && strstr(type, "PLAYLIST")) id = json_string_value(json_object_get(tile, "contentId"));
        if (id) {
            json_t *header = json_object_get(json_object_get(tile, "header"), "tileHeaderRenderer");
            json_t *meta = json_object_get(json_object_get(tile, "metadata"), "tileMetadataRenderer");
            const char *size = first_text_with_number(json_object_get(header, "thumbnailOverlays"), 0);
            if (!size) size = first_text_with_number(json_object_get(meta, "lines"), 0);
            add_playlist(out, capacity, count, id, extract_text_obj(json_object_get(meta, "title")),
                         json_object_get(json_object_get(header, "thumbnail"), "thumbnails"), size);
        }
        return;
    }

    json_t *lockup = json_object_get(node, "lockupViewModel");
    if (lockup) {
        const char *type = json_string_value(json_object_get(lockup, "contentType"));
        if (type && strstr(type, "PLAYLIST")) {
            json_t *meta = json_object_get(json_object_get(lockup, "metadata"), "lockupMetadataViewModel");
            json_t *image = json_object_get(json_object_get(json_object_get(json_object_get(
                json_object_get(lockup, "contentImage"), "collectionThumbnailViewModel"),
                "primaryThumbnail"), "thumbnailViewModel"), "image");
            add_playlist(out, capacity, count, json_string_value(json_object_get(lockup, "contentId")),
                         json_string_value(json_object_get(json_object_get(meta, "title"), "content")),
                         json_object_get(image, "sources"),
                         first_text_with_number(json_object_get(lockup, "contentImage"), 0));
        }
        return;
    }

    const char *key;
    json_t *value;
    json_object_foreach(node, key, value) walk_playlists(value, depth + 1, out, capacity, count);
}

/* One page of a list: `browse_id` at first, then whatever `more` points to. */
static InnerTubeStatus fetch_list_page(AuthSession *session, const char *browse_id,
                                       const char *hl, const char *gl, int playlists,
                                       YoutubeVideo *out_items, unsigned int capacity,
                                       unsigned int *count, char *more, size_t more_size,
                                       json_t **answer)
{
    char params[YOUTUBE_MORE_SIZE + 8] = "";
    if (more[0]) snprintf(params, sizeof(params), "CONT:%s", more);

    unsigned int before = *count;
    void *root = NULL;
    InnerTubeStatus st = innertube_post_endpoint("browse", session, IT_CLIENT_TV, hl, gl,
                                                 more[0] ? NULL : browse_id, NULL,
                                                 more[0] ? params : NULL, &root);
    char previous[YOUTUBE_MORE_SIZE];
    snprintf(previous, sizeof(previous), "%s", more);
    more[0] = '\0';
    if (st != IT_OK) return st;

    json_t *contents = json_object_get((json_t *)root, previous[0] ? "continuationContents" : "contents");
    if (!contents) contents = (json_t *)root;
    if (playlists) walk_playlists(contents, 0, out_items, capacity, count);
    else walk_innertube_json(contents, 0, answer ? 0 : 2, out_items, capacity, count);
    /* a page without anything new is the end */
    if (*count > before || answer) extract_browse_continuation(contents, 0, previous, more, more_size);
    if (*count == before && !previous[0]) log_json_shape(browse_id, (json_t *)root);
    vt_log(VT_LOG_INFO, "[InnerTube] list %.12s: +%u, more=%d", browse_id, *count - before, more[0] != '\0');
    if (answer) *answer = (json_t *)root;
    else json_decref((json_t *)root);
    return IT_OK;
}

InnerTubeStatus innertube_subscription_videos(AuthSession *session,
                                              const char *hl, const char *gl,
                                              YoutubeVideo *out_items, unsigned int capacity,
                                              unsigned int *count, char *more, size_t more_size,
                                              YoutubeVideo *channels, unsigned int channel_capacity,
                                              unsigned int *channel_count)
{
    unsigned int before = *count;
    InnerTubeStatus st;
    /* a part can hold nothing but Shorts, which are left out */
    for (int part = 0; part < 4; ++part) {
        json_t *answer = NULL;
        int first = more[0] == '\0';
        st = fetch_list_page(session, INNERTUBE_BROWSE_SUBSCRIPTIONS, hl, gl, 0,
                             out_items, capacity, count, more, more_size, &answer);
        if (st != IT_OK) break;
        if (first && channels) {
            walk_channel_tabs(json_object_get(answer, "contents"), 0,
                              channels, channel_capacity, channel_count);
        }
        json_decref(answer);
        if (*count > before || !more[0]) break;
    }
    return *count > before ? IT_OK : st;
}

/* 1 or 0 if the answer tells whether the channel is subscribed to, else -1. */
static int find_subscribed_flag(json_t *node, int depth)
{
    int flag = -1;
    if (!node || depth > 16) return flag;
    if (json_is_array(node)) {
        size_t i;
        json_t *value;
        json_array_foreach(node, i, value) {
            if ((flag = find_subscribed_flag(value, depth + 1)) >= 0) return flag;
        }
    } else if (json_is_object(node)) {
        const char *key;
        json_t *value;
        json_t *own = json_object_get(node, "subscribed");
        if (json_is_boolean(own)) return json_is_true(own);
        json_object_foreach(node, key, value) {
            if ((flag = find_subscribed_flag(value, depth + 1)) >= 0) return flag;
        }
    }
    return flag;
}

InnerTubeStatus innertube_set_subscription(AuthSession *session, const char *channel_id,
                                           int subscribe, const char *hl, const char *gl)
{
    if (!session || !session->logged_in || !channel_id || strlen(channel_id) != 24) {
        return IT_ERR_UNAUTHORIZED;
    }
    char params[64];
    /* the second part is what the TV app's own buttons send */
    snprintf(params, sizeof(params), "CHANNEL:%s%s", channel_id, subscribe ? "EgIIAhgA" : "CgIIAhgA");
    void *root = NULL;
    InnerTubeStatus st = innertube_post_endpoint(
        subscribe ? "subscription/subscribe" : "subscription/unsubscribe",
        session, IT_CLIENT_TV, hl, gl, NULL, NULL, params, &root);
    if (st != IT_OK) return st;

    /* "200 OK" alone does not mean that it was done */
    int flag = find_subscribed_flag((json_t *)root, 0);
    char keys[160] = "";
    const char *key;
    json_t *value;
    json_object_foreach((json_t *)root, key, value) {
        size_t used = strlen(keys);
        snprintf(keys + used, sizeof(keys) - used, "%s ", key);
    }
    vt_log(VT_LOG_INFO, "[InnerTube] subscription: now=%d, answer has %s", flag, keys);
    int refused = (flag >= 0 && flag != (subscribe != 0)) ||
                  json_object_get((json_t *)root, "error") != NULL;
    json_decref((json_t *)root);
    return refused ? IT_ERR_NETWORK : IT_OK;
}

InnerTubeStatus innertube_rate_video(AuthSession *session, const char *video_id, int rating,
                                     const char *hl, const char *gl)
{
    if (!session || !session->logged_in || !video_id || !video_id[0]) return IT_ERR_UNAUTHORIZED;
    char params[32];
    snprintf(params, sizeof(params), "RATE:%s", video_id);
    void *root = NULL;
    InnerTubeStatus st = innertube_post_endpoint(
        rating > 0 ? "like/like" : rating < 0 ? "like/dislike" : "like/removelike",
        session, IT_CLIENT_TV, hl, gl, NULL, NULL, params, &root);
    if (st == IT_OK && json_object_get((json_t *)root, "error")) st = IT_ERR_NETWORK;
    json_decref((json_t *)root);
    return st;
}

/* The like button of this video; others can be in the answer as well. */
static const char *find_like_status(json_t *node, const char *video_id, int depth)
{
    const char *found = NULL;
    if (!node || depth > 24) return NULL;
    if (json_is_array(node)) {
        size_t i;
        json_t *value;
        json_array_foreach(node, i, value) {
            if ((found = find_like_status(value, video_id, depth + 1)) != NULL) return found;
        }
    } else if (json_is_object(node)) {
        json_t *button = json_object_get(node, "likeButtonRenderer");
        const char *id = json_string_value(
            json_object_get(json_object_get(button, "target"), "videoId"));
        if (id && strcmp(id, video_id) == 0 &&
            (found = json_string_value(json_object_get(button, "likeStatus"))) != NULL) {
            return found;
        }
        const char *key;
        json_t *value;
        json_object_foreach(node, key, value) {
            if ((found = find_like_status(value, video_id, depth + 1)) != NULL) return found;
        }
    }
    return NULL;
}

InnerTubeStatus innertube_video_rating(AuthSession *session, const char *video_id,
                                       const char *hl, const char *gl, int *rating)
{
    if (!session || !session->logged_in) return IT_ERR_UNAUTHORIZED;
    char params[32];
    snprintf(params, sizeof(params), "WATCH:%s", video_id);
    void *root = NULL;
    InnerTubeStatus st = innertube_post_endpoint("next", session, IT_CLIENT_TV, hl, gl,
                                                 NULL, NULL, params, &root);
    if (st != IT_OK) return st;
    const char *status = find_like_status((json_t *)root, video_id, 0);
    if (status) {
        *rating = strcmp(status, "LIKE") == 0 ? 1 : strcmp(status, "DISLIKE") == 0 ? -1 : 0;
    }
    json_decref((json_t *)root);
    return status ? IT_OK : IT_ERR_JSON;
}

InnerTubeStatus innertube_save_video(AuthSession *session, const char *video_id, int save,
                                     const char *hl, const char *gl)
{
    if (!session || !session->logged_in || !video_id || !video_id[0]) return IT_ERR_UNAUTHORIZED;
    char params[32];
    snprintf(params, sizeof(params), "SAVE:%c%s", save ? '+' : '-', video_id);
    void *root = NULL;
    InnerTubeStatus st = innertube_post_endpoint("browse/edit_playlist", session, IT_CLIENT_TV,
                                                 hl, gl, NULL, NULL, params, &root);
    if (st != IT_OK) return st;
    const char *status = json_string_value(json_object_get((json_t *)root, "status"));
    vt_log(VT_LOG_INFO, "[InnerTube] watch later: %s", status ? status : "no status");
    if ((status && strcmp(status, "STATUS_SUCCEEDED") != 0) ||
        json_object_get((json_t *)root, "error")) st = IT_ERR_NETWORK;
    json_decref((json_t *)root);
    return st;
}

/* 1 or 0 if "Watch later" says whether it has the video, else -1. */
static int find_in_watch_later(json_t *node, int depth)
{
    int found = -1;
    if (!node || depth > 16) return found;
    if (json_is_array(node)) {
        size_t i;
        json_t *value;
        json_array_foreach(node, i, value) {
            if ((found = find_in_watch_later(value, depth + 1)) >= 0) return found;
        }
    } else if (json_is_object(node)) {
        const char *id = json_string_value(json_object_get(node, "playlistId"));
        const char *has = json_string_value(json_object_get(node, "containsSelectedVideos"));
        if (id && has && strcmp(id, "WL") == 0) return strcmp(has, "ALL") == 0;
        const char *key;
        json_t *value;
        json_object_foreach(node, key, value) {
            if ((found = find_in_watch_later(value, depth + 1)) >= 0) return found;
        }
    }
    return found;
}

InnerTubeStatus innertube_video_saved(AuthSession *session, const char *video_id,
                                      const char *hl, const char *gl, int *saved)
{
    if (!session || !session->logged_in) return IT_ERR_UNAUTHORIZED;
    char params[32];
    snprintf(params, sizeof(params), "VIDEOS:%s", video_id);
    void *root = NULL;
    InnerTubeStatus st = innertube_post_endpoint("playlist/get_add_to_playlist", session,
                                                 IT_CLIENT_TV, hl, gl, NULL, NULL, params, &root);
    if (st != IT_OK) return st;
    int found = find_in_watch_later((json_t *)root, 0);
    json_decref((json_t *)root);
    if (found < 0) return IT_ERR_JSON;
    *saved = found;
    return IT_OK;
}

/* The account the token is for is the selected one; else the first. */
static void find_account_item(json_t *node, int depth, json_t **item, int *count)
{
    if (!node || depth > 16) return;
    if (json_is_array(node)) {
        size_t i;
        json_t *value;
        json_array_foreach(node, i, value) find_account_item(value, depth + 1, item, count);
    } else if (json_is_object(node)) {
        json_t *own = json_object_get(node, "accountItem");
        if (own && json_object_get(own, "accountName")) {
            ++*count;
            if (!*item || (json_is_true(json_object_get(own, "isSelected")) &&
                           !json_is_true(json_object_get(*item, "isSelected")))) {
                *item = own;
            }
            return;
        }
        const char *key;
        json_t *value;
        json_object_foreach(node, key, value) find_account_item(value, depth + 1, item, count);
    }
}

InnerTubeStatus innertube_account_profile(AuthSession *session, const char *hl, const char *gl,
                                          char *name, size_t name_size,
                                          char *picture_url, size_t url_size)
{
    name[0] = picture_url[0] = '\0';
    if (!session || !session->logged_in) return IT_ERR_UNAUTHORIZED;
    void *root = NULL;
    InnerTubeStatus st = innertube_post_endpoint("account/accounts_list", session, IT_CLIENT_TV,
                                                 hl, gl, NULL, NULL, "ACCOUNTS", &root);
    if (st != IT_OK) return st;

    json_t *item = NULL;
    int count = 0;
    find_account_item((json_t *)root, 0, &item, &count);
    json_t *title = json_object_get(item, "accountName");
    const char *text = json_string_value(json_object_get(title, "simpleText"));
    if (!text) {
        text = json_string_value(json_object_get(
            json_array_get(json_object_get(title, "runs"), 0), "text"));
    }
    if (text) snprintf(name, name_size, "%s", text);

    char url[512] = "";
    pick_best_source_url(json_object_get(json_object_get(item, "accountPhoto"), "thumbnails"),
                         0, url, sizeof(url), 0);
    /* small enough to be drawn small: "=s216-c" or "/s216-c" */
    char *size = strstr(url, "=s");
    if (!size) size = strstr(url, "/s");
    while (size && !(size[2] >= '0' && size[2] <= '9')) size = strstr(size + 2, "/s");
    if (size) {
        const char *rest = size + 2;
        while (*rest >= '0' && *rest <= '9') ++rest;
        snprintf(picture_url, url_size, "%.*ss120%s", (int)(size + 1 - url), url, rest);
    } else {
        snprintf(picture_url, url_size, "%s", url);
    }
    vt_log(VT_LOG_INFO, "[InnerTube] account: %d in the list, selected=%d, name=%d, picture=%d",
           count, json_is_true(json_object_get(item, "isSelected")),
           name[0] != '\0', picture_url[0] != '\0');
    json_decref((json_t *)root);
    return name[0] ? IT_OK : IT_ERR_JSON;
}

InnerTubeStatus innertube_playlists(AuthSession *session,
                                    const char *hl, const char *gl,
                                    YoutubeVideo *out_items, unsigned int capacity,
                                    unsigned int *count, char *more, size_t more_size)
{
    int first = more[0] == '\0';
    unsigned int before = *count;
    InnerTubeStatus st = fetch_list_page(session, "FEplaylist_aggregation", hl, gl, 1,
                                         out_items, capacity, count, more, more_size, NULL);
    if (first && *count == before) {
        more[0] = '\0';
        st = fetch_list_page(session, "FElibrary", hl, gl, 1,
                             out_items, capacity, count, more, more_size, NULL);
    }
    return st;
}

InnerTubeStatus innertube_playlist_videos(AuthSession *session, const char *playlist_id,
                                          const char *hl, const char *gl,
                                          YoutubeVideo *out_items, unsigned int capacity,
                                          unsigned int *count, char *more, size_t more_size)
{
    char browse_id[104];
    snprintf(browse_id, sizeof(browse_id), "VL%s", playlist_id);
    return fetch_list_page(session, browse_id, hl, gl, 0,
                           out_items, capacity, count, more, more_size, NULL);
}

InnerTubeStatus innertube_search_shorts(AuthSession *session,
                                        const char *query,
                                        const char *hl,
                                        const char *gl,
                                        YoutubeVideo *out_videos,
                                        unsigned int capacity,
                                        unsigned int *out_count)
{
    if (!out_videos || capacity == 0 || !out_count) return IT_ERR_JSON;
    *out_count = 0;

    for (unsigned int i = 0; i < s_cached_search_shorts_count && *out_count < capacity; i++) {
        if (!video_already_added(out_videos, *out_count, s_cached_search_shorts[i].id)) {
            out_videos[(*out_count)++] = s_cached_search_shorts[i];
        }
    }

    if (*out_count < 5 && query && query[0]) {
        char sh_query[160];
        snprintf(sh_query, sizeof(sh_query), "%s #shorts", query);
        void *raw_root = NULL;
        if (innertube_post_endpoint("search", session, IT_CLIENT_WEB, hl, gl,
                                    NULL, sh_query, NULL, &raw_root) == IT_OK && raw_root) {
            json_t *root = (json_t *)raw_root;
            walk_innertube_json(root, 0, 2, out_videos, capacity, out_count);
            json_decref(root);
        }
    }

    return (*out_count > 0) ? IT_OK : IT_ERR_NETWORK;
}

static void extract_runs_concat(json_t *node, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!node) return;

    const char * direct = extract_text_obj(node);
    if (direct && direct[0]) {
        json_t *runs = json_is_object(node) ? json_object_get(node, "runs") : NULL;
        if (json_is_array(runs) && json_array_size(runs) > 1) {
            size_t i;
            json_t *r;
            size_t used = 0;
            json_array_foreach(runs, i, r) {
                const char *t = json_string_value(json_object_get(r, "text"));
                if (t && t[0] && used + 1 < out_sz) {
                    int n = snprintf(out + used, out_sz - used, "%s", t);
                    if (n > 0) {
                        used += (size_t)n;
                        if (used >= out_sz) used = out_sz - 1;
                    }
                }
            }
            return;
        }
        snprintf(out, out_sz, "%s", direct);
    }
}

static YoutubeChannelBrief s_last_video_channel;
static YoutubeCounts s_last_counts;

static void normalize_yt3_jpeg_url(const char *raw_url, char *out, size_t out_sz, int upgrade_avatar_176)
{
    if (!raw_url || !raw_url[0] || !out || out_sz == 0) return;
    char tmp[512];
    if (strncmp(raw_url, "//", 2) == 0) {
        snprintf(tmp, sizeof(tmp), "https:%s", raw_url);
    } else {
        snprintf(tmp, sizeof(tmp), "%s", raw_url);
    }
    /* Reemplazar -rw (WebP) por -rj (JPEG) para decodificacion nativa en PS Vita */
    char *rw = strstr(tmp, "-rw");
    while (rw) {
        rw[2] = 'j';
        rw = strstr(rw + 3, "-rw");
    }
    /* Subir avatar pequeno (=s48- / =s68- / =s88-) a =s176- para el popup y cabecera de canal */
    if (upgrade_avatar_176) {
        const char *small_tags[] = { "=s48-", "=s68-", "=s88-" };
        for (int i = 0; i < 3; i++) {
            char *pos = strstr(tmp, small_tags[i]);
            if (pos) {
                size_t prefix_len = (size_t)(pos - tmp);
                snprintf(out, out_sz, "%.*s=s176-%s", (int)prefix_len, tmp, pos + 5);
                return;
            }
        }
    }
    snprintf(out, out_sz, "%s", tmp);
}

static void normalize_avatar_url(const char *raw_url, char *out, size_t out_sz)
{
    normalize_yt3_jpeg_url(raw_url, out, out_sz, 0);
}

/* Suggested videos of the last /next response. */
static YoutubeVideo s_last_related[12];
static unsigned int s_last_related_count;

unsigned int innertube_get_last_related(YoutubeVideo *out, unsigned int capacity)
{
    unsigned int count = s_last_related_count < capacity ? s_last_related_count : capacity;
    memcpy(out, s_last_related, count * sizeof(out[0]));
    return count;
}

void innertube_get_last_video_channel(YoutubeChannelBrief *out)
{
    if (!out) return;
    *out = s_last_video_channel;
}

void innertube_get_last_counts(YoutubeCounts *out)
{
    if (out) *out = s_last_counts;
}

static json_t *find_object(json_t *node, const char *name, int depth)
{
    json_t *found = NULL, *value;
    if (!node || depth > 24) return NULL;
    if (json_is_array(node)) {
        size_t i;
        json_array_foreach(node, i, value) {
            if ((found = find_object(value, name, depth + 1)) != NULL) return found;
        }
    } else if (json_is_object(node)) {
        if ((found = json_object_get(node, name)) != NULL) return found;
        const char *key;
        json_object_foreach(node, key, value) {
            if ((found = find_object(value, name, depth + 1)) != NULL) return found;
        }
    }
    return NULL;
}

/* A count as YouTube writes it, like "96.365" or "19 Mio."; where it is hidden
 * there is a word without a number instead. */
static void copy_count(char *out, size_t size, const char *text)
{
    out[0] = '\0';
    if (text && strpbrk(text, "0123456789") && strlen(text) < size) snprintf(out, size, "%s", text);
}

static void read_counts(json_t *root)
{
    memset(&s_last_counts, 0, sizeof(s_last_counts));
    json_t *results = json_object_get(json_object_get(json_object_get(root, "contents"),
                                      "twoColumnWatchNextResults"), "results");
    json_t *like = find_object(find_object(results, "segmentedLikeDislikeButtonViewModel", 0),
                               "likeButtonViewModel", 0);
    const char *title = json_string_value(json_object_get(
        find_object(find_object(like, "defaultButtonViewModel", 0), "buttonViewModel", 0), "title"));
    copy_count(s_last_counts.likes, sizeof(s_last_counts.likes), title);
    title = json_string_value(json_object_get(
        find_object(find_object(like, "toggledButtonViewModel", 0), "buttonViewModel", 0), "title"));
    copy_count(s_last_counts.likes_with_own, sizeof(s_last_counts.likes_with_own), title);

    size_t i;
    json_t *panel;
    json_array_foreach(json_object_get(root, "engagementPanels"), i, panel) {
        panel = json_object_get(panel, "engagementPanelSectionListRenderer");
        const char *id = json_string_value(json_object_get(panel, "panelIdentifier"));
        if (!id || !strstr(id, "comments-section")) continue;
        copy_count(s_last_counts.comments, sizeof(s_last_counts.comments),
                   extract_text_obj(json_object_get(find_object(json_object_get(panel, "header"),
                                    "engagementPanelTitleHeaderRenderer", 0), "contextualInfo")));
    }
}

static void find_continuation_token_recursive(json_t *node, int depth, char *out_tok, size_t tok_sz)
{
    if (!node || !out_tok || out_tok[0] != '\0' || depth > 14) return;
    if (json_is_object(node)) {
        json_t *ccmd = json_object_get(node, "continuationCommand");
        if (json_is_object(ccmd)) {
            const char *tok = json_string_value(json_object_get(ccmd, "token"));
            if (tok && tok[0]) {
                snprintf(out_tok, tok_sz, "%s", tok);
                return;
            }
        }
        json_t *rcmd = json_object_get(node, "reloadContinuationItemsCommand");
        if (json_is_object(rcmd)) {
            const char *tok = json_string_value(json_object_get(rcmd, "token"));
            if (tok && tok[0]) {
                snprintf(out_tok, tok_sz, "%s", tok);
                return;
            }
        }
        json_t *ncd = json_object_get(node, "nextContinuationData");
        if (json_is_object(ncd)) {
            const char *tok = json_string_value(json_object_get(ncd, "continuation"));
            if (tok && tok[0]) {
                snprintf(out_tok, tok_sz, "%s", tok);
                return;
            }
        }
        const char *k;
        json_t *v;
        json_object_foreach(node, k, v) {
            if (out_tok[0] != '\0') break;
            find_continuation_token_recursive(v, depth + 1, out_tok, tok_sz);
        }
    } else if (json_is_array(node)) {
        size_t i;
        json_t *v;
        json_array_foreach(node, i, v) {
            if (out_tok[0] != '\0') break;
            find_continuation_token_recursive(v, depth + 1, out_tok, tok_sz);
        }
    }
}

static void walk_next_metadata(json_t *node, int depth,
                               char *out_channel, size_t channel_sz,
                               char *out_avatar_url, size_t avatar_sz,
                               char *out_cont_token, size_t token_sz,
                               YoutubeComment *comments, unsigned int cap, unsigned int *count)
{
    if (!node || depth > 38) return;

    if (json_is_object(node)) {
        /* 1. Extraer canal propietario e imagen del canal (videoOwnerRenderer / slimOwnerRenderer / reelPlayerHeaderRenderer) */
        json_t *vor = json_object_get(node, "videoOwnerRenderer");
        if (!json_is_object(vor)) vor = json_object_get(node, "slimOwnerRenderer");
        if (json_is_object(vor)) {
            const char *ch = extract_text_obj(json_object_get(vor, "title"));
            if (ch && ch[0]) {
                if (out_channel && out_channel[0] == '\0') {
                    snprintf(out_channel, channel_sz, "%s", ch);
                }
                if (s_last_video_channel.name[0] == '\0') {
                    snprintf(s_last_video_channel.name, sizeof(s_last_video_channel.name), "%s", ch);
                }
            }
            const char *subs = extract_text_obj(json_object_get(vor, "subscriberCountText"));
            if (subs && subs[0] && s_last_video_channel.subscribers[0] == '\0') {
                snprintf(s_last_video_channel.subscribers, sizeof(s_last_video_channel.subscribers), "%s", subs);
            }
            json_t *nav = json_object_get(vor, "navigationEndpoint");
            if (!json_is_object(nav)) {
                json_t *title_obj = json_object_get(vor, "title");
                json_t *runs = json_is_object(title_obj) ? json_object_get(title_obj, "runs") : NULL;
                json_t *r0 = json_is_array(runs) ? json_array_get(runs, 0) : NULL;
                nav = json_is_object(r0) ? json_object_get(r0, "navigationEndpoint") : NULL;
            }
            json_t *bep = json_is_object(nav) ? json_object_get(nav, "browseEndpoint") : NULL;
            if (json_is_object(bep)) {
                const char *bid = json_string_value(json_object_get(bep, "browseId"));
                if (bid && strncmp(bid, "UC", 2) == 0 && s_last_video_channel.channel_id[0] == '\0') {
                    snprintf(s_last_video_channel.channel_id, sizeof(s_last_video_channel.channel_id), "%s", bid);
                }
                const char *cbu = json_string_value(json_object_get(bep, "canonicalBaseUrl"));
                if (cbu && cbu[0] && s_last_video_channel.handle[0] == '\0') {
                    const char *h = (cbu[0] == '/') ? (cbu + 1) : cbu;
                    if (h[0] == '@') {
                        snprintf(s_last_video_channel.handle, sizeof(s_last_video_channel.handle), "%s", h);
                    }
                }
            }
            const char *av = extract_thumbnail_url(json_object_get(vor, "thumbnail"));
            if (av && av[0]) {
                if (out_avatar_url && out_avatar_url[0] == '\0') {
                    normalize_avatar_url(av, out_avatar_url, avatar_sz);
                }
                if (s_last_video_channel.avatar_url[0] == '\0') {
                    normalize_yt3_jpeg_url(av, s_last_video_channel.avatar_url,
                                           sizeof(s_last_video_channel.avatar_url), 1);
                }
            }
        }

        json_t *rphr = json_object_get(node, "reelPlayerHeaderRenderer");
        if (json_is_object(rphr)) {
            const char *ch = extract_text_obj(json_object_get(rphr, "channelTitleText"));
            if (ch && ch[0]) {
                if (out_channel && out_channel[0] == '\0') {
                    snprintf(out_channel, channel_sz, "%s", ch);
                }
                if (s_last_video_channel.name[0] == '\0') {
                    snprintf(s_last_video_channel.name, sizeof(s_last_video_channel.name), "%s", ch);
                }
            }
            json_t *nav = json_object_get(rphr, "channelNavigationEndpoint");
            json_t *bep = json_is_object(nav) ? json_object_get(nav, "browseEndpoint") : NULL;
            if (json_is_object(bep)) {
                const char *bid = json_string_value(json_object_get(bep, "browseId"));
                if (bid && strncmp(bid, "UC", 2) == 0 && s_last_video_channel.channel_id[0] == '\0') {
                    snprintf(s_last_video_channel.channel_id, sizeof(s_last_video_channel.channel_id), "%s", bid);
                }
                const char *cbu = json_string_value(json_object_get(bep, "canonicalBaseUrl"));
                if (cbu && cbu[0] && s_last_video_channel.handle[0] == '\0') {
                    const char *h = (cbu[0] == '/') ? (cbu + 1) : cbu;
                    if (h[0] == '@') {
                        snprintf(s_last_video_channel.handle, sizeof(s_last_video_channel.handle), "%s", h);
                    }
                }
            }
            const char *av = extract_thumbnail_url(json_object_get(rphr, "channelThumbnail"));
            if (av && av[0]) {
                if (out_avatar_url && out_avatar_url[0] == '\0') {
                    normalize_avatar_url(av, out_avatar_url, avatar_sz);
                }
                if (s_last_video_channel.avatar_url[0] == '\0') {
                    normalize_yt3_jpeg_url(av, s_last_video_channel.avatar_url,
                                           sizeof(s_last_video_channel.avatar_url), 1);
                }
            }
        }

        if (out_avatar_url && out_avatar_url[0] == '\0') {
            json_t *davm = json_object_get(node, "decoratedAvatarViewModel");
            if (json_is_object(davm)) {
                json_t *av_wrap = json_object_get(davm, "avatar");
                json_t *avm = json_is_object(av_wrap) ? json_object_get(av_wrap, "avatarViewModel") : NULL;
                const char *av = json_is_object(avm) ? extract_thumbnail_url(json_object_get(avm, "image")) : NULL;
                if (av && av[0]) {
                    normalize_avatar_url(av, out_avatar_url, avatar_sz);
                }
            }
        }

        /* 2. Extraer token de continuacion de la seccion o panel de comentarios */
        if (out_cont_token && out_cont_token[0] == '\0') {
            json_t *isr = json_object_get(node, "itemSectionRenderer");
            if (json_is_object(isr)) {
                const char *sec_id = json_string_value(json_object_get(isr, "sectionIdentifier"));
                const char *tgt_id = json_string_value(json_object_get(isr, "targetId"));
                if ((sec_id && strstr(sec_id, "comment")) || (tgt_id && strstr(tgt_id, "comment"))) {
                    find_continuation_token_recursive(isr, 0, out_cont_token, token_sz);
                }
            }
            json_t *epsl = json_object_get(node, "engagementPanelSectionListRenderer");
            if (json_is_object(epsl) && out_cont_token[0] == '\0') {
                const char *pan_id = json_string_value(json_object_get(epsl, "panelIdentifier"));
                const char *tgt_id = json_string_value(json_object_get(epsl, "targetId"));
                if ((pan_id && strstr(pan_id, "comment")) || (tgt_id && strstr(tgt_id, "comment"))) {
                    find_continuation_token_recursive(epsl, 0, out_cont_token, token_sz);
                }
            }
        }

        /* 3. Extraer commentEntityPayload (nuevo modelo de comentarios de InnerTube) */
        if (comments && *count < cap) {
            json_t *cep = json_object_get(node, "commentEntityPayload");
            if (json_is_object(cep)) {
                json_t *props = json_object_get(cep, "properties");
                json_t *auth  = json_object_get(cep, "author");
                json_t *tool  = json_object_get(cep, "toolbar");
                const char *content_txt = json_is_object(props)
                    ? extract_text_obj(json_object_get(props, "content")) : NULL;
                const char *author_txt = json_is_object(auth)
                    ? json_string_value(json_object_get(auth, "displayName")) : NULL;
                const char *likes_txt = json_is_object(tool)
                    ? json_string_value(json_object_get(tool, "likeCountNotliked")) : NULL;
                if (content_txt && content_txt[0]) {
                    YoutubeComment *c = &comments[*count];
                    snprintf(c->author, sizeof(c->author), "%s", (author_txt && author_txt[0]) ? author_txt : "@usuario");
                    snprintf(c->text, sizeof(c->text), "%s", content_txt);
                    while (likes_txt && *likes_txt == ' ') likes_txt++;
                    snprintf(c->likes, sizeof(c->likes), "%s", (likes_txt && likes_txt[0]) ? likes_txt : "0");
                    (*count)++;
                    return;
                }
            }

            /* 4. Extraer commentRenderer clasico */
            json_t *cr = json_object_get(node, "commentRenderer");
            if (json_is_object(cr)) {
                char text_buf[256] = {0};
                extract_runs_concat(json_object_get(cr, "contentText"), text_buf, sizeof(text_buf));
                const char *author_txt = extract_text_obj(json_object_get(cr, "authorText"));
                const char *likes_txt  = extract_text_obj(json_object_get(cr, "voteCount"));
                if (text_buf[0] != '\0') {
                    YoutubeComment *c = &comments[*count];
                    snprintf(c->author, sizeof(c->author), "%s", (author_txt && author_txt[0]) ? author_txt : "@usuario");
                    snprintf(c->text, sizeof(c->text), "%s", text_buf);
                    while (likes_txt && *likes_txt == ' ') likes_txt++;
                    snprintf(c->likes, sizeof(c->likes), "%s", (likes_txt && likes_txt[0]) ? likes_txt : "0");
                    (*count)++;
                    return;
                }
            }
        }

        const char *key;
        json_t *val;
        json_object_foreach(node, key, val) {
            if (strcmp(key, "responseContext") == 0 ||
                strcmp(key, "trackingParams") == 0 ||
                strcmp(key, "playerOverlays") == 0) {
                continue;
            }
            walk_next_metadata(val, depth + 1, out_channel, channel_sz,
                               out_avatar_url, avatar_sz,
                               out_cont_token, token_sz, comments, cap, count);
        }
    } else if (json_is_array(node)) {
        size_t idx;
        json_t *val;
        json_array_foreach(node, idx, val) {
            walk_next_metadata(val, depth + 1, out_channel, channel_sz,
                               out_avatar_url, avatar_sz,
                               out_cont_token, token_sz, comments, cap, count);
        }
    }
}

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
                                       unsigned int *out_count)
{
    if (!video_id || !video_id[0] || !out_comments || capacity == 0 || !out_count) {
        return IT_ERR_JSON;
    }
    *out_count = 0;
    if (out_channel && channel_sz > 0) out_channel[0] = '\0';
    if (out_avatar_url && avatar_sz > 0) out_avatar_url[0] = '\0';
    memset(&s_last_video_channel, 0, sizeof(s_last_video_channel));
    memset(&s_last_counts, 0, sizeof(s_last_counts));

    const char *safe_gl = sanitize_innertube_gl(gl);

    /* Armar payload para /youtubei/v1/next con videoId */
    json_t *req = json_object();
    json_t *ctx = json_object();
    json_t *cli = json_object();
    json_object_set_new(cli, "clientName", json_string("WEB"));
    json_object_set_new(cli, "clientVersion", json_string("2.20240725.01.00"));
    json_object_set_new(cli, "hl", json_string((hl && hl[0]) ? hl : i18n_get_hl()));
    json_object_set_new(cli, "gl", json_string(safe_gl));
    json_object_set_new(ctx, "client", cli);
    json_object_set_new(req, "context", ctx);
    json_object_set_new(req, "videoId", json_string(video_id));

    char *payload = json_dumps(req, JSON_COMPACT);
    json_decref(req);
    if (!payload) return IT_ERR_NO_MEM;

    char url[256];
    snprintf(url, sizeof(url), "%s/next?prettyPrint=false", INNERTUBE_BASE_URL);

    long http_code = 0;
    InnerTubeBuffer raw_buf = {0};
    InnerTubeStatus st = execute_innertube_http_post(url, payload, session, IT_CLIENT_WEB, &http_code, &raw_buf);
    free(payload);

    if (st != IT_OK || http_code != 200 || !raw_buf.data) {
        free(raw_buf.data);
        return IT_ERR_NETWORK;
    }

    json_error_t jerr;
    json_t *root = json_loads(raw_buf.data, 0, &jerr);
    free(raw_buf.data);
    raw_buf.data = NULL;
    if (!root) return IT_ERR_JSON;

    char cont_token[1024] = {0};
    s_last_related_count = 0;
    json_t *related = json_object_get(json_object_get(json_object_get(root, "contents"),
                                      "twoColumnWatchNextResults"), "secondaryResults");
    if (related) {
        walk_innertube_json(related, 0, 0, s_last_related,
                            sizeof(s_last_related) / sizeof(s_last_related[0]),
                            &s_last_related_count);
    }
    vt_log(VT_LOG_INFO, "[InnerTube] /next related=%u first_duration=%u",
           s_last_related_count, s_last_related_count ? s_last_related[0].duration : 0);
    read_counts(root);
    walk_next_metadata(root, 0, out_channel, channel_sz,
                       out_avatar_url, avatar_sz,
                       cont_token, sizeof(cont_token),
                       out_comments, capacity, out_count);
    json_decref(root);

    /* Si se encontro el token de continuacion de comentarios, pedir el lote de comentarios */
    if (*out_count == 0 && cont_token[0] != '\0') {
        json_t *creq = json_object();
        json_t *cctx = json_object();
        json_t *ccli = json_object();
        json_object_set_new(ccli, "clientName", json_string("WEB"));
        json_object_set_new(ccli, "clientVersion", json_string("2.20240725.01.00"));
        json_object_set_new(ccli, "hl", json_string((hl && hl[0]) ? hl : i18n_get_hl()));
        json_object_set_new(ccli, "gl", json_string(safe_gl));
        json_object_set_new(cctx, "client", ccli);
        json_object_set_new(creq, "context", cctx);
        json_object_set_new(creq, "continuation", json_string(cont_token));

        char *cpayload = json_dumps(creq, JSON_COMPACT);
        json_decref(creq);
        if (cpayload) {
            InnerTubeBuffer cbuf = {0};
            long ch_code = 0;
            if (execute_innertube_http_post(url, cpayload, session, IT_CLIENT_WEB, &ch_code, &cbuf) == IT_OK &&
                ch_code == 200 && cbuf.data) {
                json_t *croot = json_loads(cbuf.data, 0, &jerr);
                free(cbuf.data);
                cbuf.data = NULL;
                if (croot) {
                    walk_next_metadata(croot, 0, out_channel, channel_sz,
                                       out_avatar_url, avatar_sz,
                                       NULL, 0,
                                       out_comments, capacity, out_count);
                    json_decref(croot);
                }
            } else {
                free(cbuf.data);
            }
            free(cpayload);
        }
    }

    vt_log(VT_LOG_INFO, "[InnerTube] /next video=%s canal='%s' id=%s handle=%s subs='%s' avatar=%s comments=%u"
           " (likes '%s', comments '%s')",
           video_id,
           (out_channel && out_channel[0]) ? out_channel : "",
           s_last_video_channel.channel_id,
           s_last_video_channel.handle,
           s_last_video_channel.subscribers,
           (out_avatar_url && out_avatar_url[0]) ? "si" : "no",
           *out_count, s_last_counts.likes, s_last_counts.comments);
    return IT_OK;
}

/* =========================================================================
 * Pagina de Canal de YouTube (Header, En Vivo, Videos, Publicaciones, Shorts)
 * ========================================================================= */

typedef struct ChannelTabParams {
    char videos[160];
    char shorts[160];
    char posts[160];
    char live[160];
} ChannelTabParams;

static void pick_best_source_url(json_t *arr, int max_preferred_w, char *out, size_t out_sz, int upgrade_avatar)
{
    if (!json_is_array(arr) || !out || out_sz == 0) return;
    const char *best_url = NULL;
    int best_w = -1;
    const char *fallback_url = NULL;

    size_t i;
    json_t *item;
    json_array_foreach(arr, i, item) {
        if (!json_is_object(item)) continue;
        const char *u = json_string_value(json_object_get(item, "url"));
        if (!u || !u[0]) continue;
        int w = (int)json_integer_value(json_object_get(item, "width"));
        if (!fallback_url) fallback_url = u;
        if (max_preferred_w > 0) {
            if (w > 0 && w <= max_preferred_w && w > best_w) {
                best_w = w;
                best_url = u;
            }
        } else {
            if (w >= best_w) {
                best_w = w;
                best_url = u;
            }
        }
    }
    if (!best_url) best_url = fallback_url;
    if (best_url) {
        normalize_yt3_jpeg_url(best_url, out, out_sz, upgrade_avatar);
    }
}

static void find_channel_id_in_search(json_t *node, int depth, char *out_id, size_t id_sz,
                                      char *out_handle, size_t handle_sz,
                                      char *out_subs, size_t subs_sz,
                                      char *out_avatar, size_t avatar_sz)
{
    if (!node || depth > 22 || !out_id || out_id[0] != '\0') return;
    if (json_is_object(node)) {
        json_t *cr = json_object_get(node, "channelRenderer");
        if (json_is_object(cr)) {
            const char *cid = json_string_value(json_object_get(cr, "channelId"));
            if (cid && strncmp(cid, "UC", 2) == 0) {
                snprintf(out_id, id_sz, "%s", cid);
                const char *sub_txt = extract_text_obj(json_object_get(cr, "subscriberCountText"));
                const char *vid_txt = extract_text_obj(json_object_get(cr, "videoCountText"));
                if (sub_txt && sub_txt[0] == '@' && out_handle && out_handle[0] == '\0') {
                    snprintf(out_handle, handle_sz, "%s", sub_txt);
                    if (vid_txt && vid_txt[0] && out_subs && out_subs[0] == '\0') {
                        snprintf(out_subs, subs_sz, "%s", vid_txt);
                    }
                } else if (sub_txt && sub_txt[0] && out_subs && out_subs[0] == '\0') {
                    snprintf(out_subs, subs_sz, "%s", sub_txt);
                }
                if (out_avatar && out_avatar[0] == '\0') {
                    json_t *th = json_object_get(cr, "thumbnail");
                    if (json_is_object(th)) {
                        pick_best_source_url(json_object_get(th, "thumbnails"), 240, out_avatar, avatar_sz, 1);
                    }
                }
                return;
            }
        }
        const char *k;
        json_t *v;
        json_object_foreach(node, k, v) {
            if (out_id[0] != '\0') break;
            if (strcmp(k, "responseContext") == 0 || strcmp(k, "trackingParams") == 0) continue;
            find_channel_id_in_search(v, depth + 1, out_id, id_sz, out_handle, handle_sz,
                                      out_subs, subs_sz, out_avatar, avatar_sz);
        }
    } else if (json_is_array(node)) {
        size_t i;
        json_t *v;
        json_array_foreach(node, i, v) {
            if (out_id[0] != '\0') break;
            find_channel_id_in_search(v, depth + 1, out_id, id_sz, out_handle, handle_sz,
                                      out_subs, subs_sz, out_avatar, avatar_sz);
        }
    }
}

static void extract_channel_header(json_t *node, int depth, YoutubeChannelPage *page, ChannelTabParams *tabs)
{
    if (!node || depth > 20 || !page) return;

    if (json_is_object(node)) {
        /* 1. Nuevo modelo pageHeaderViewModel */
        json_t *phvm = json_object_get(node, "pageHeaderViewModel");
        if (json_is_object(phvm)) {
            if (page->name[0] == '\0') {
                json_t *t = json_object_get(phvm, "title");
                json_t *dtvm = json_is_object(t) ? json_object_get(t, "dynamicTextViewModel") : NULL;
                json_t *txt = json_is_object(dtvm) ? json_object_get(dtvm, "text") : NULL;
                const char *c = json_is_object(txt) ? json_string_value(json_object_get(txt, "content")) : NULL;
                if (c && c[0]) snprintf(page->name, sizeof(page->name), "%s", c);
            }
            json_t *meta = json_object_get(phvm, "metadata");
            json_t *cmvm = json_is_object(meta) ? json_object_get(meta, "contentMetadataViewModel") : NULL;
            json_t *rows = json_is_object(cmvm) ? json_object_get(cmvm, "metadataRows") : NULL;
            if (json_is_array(rows)) {
                size_t ri;
                json_t *row;
                json_array_foreach(rows, ri, row) {
                    json_t *parts = json_is_object(row) ? json_object_get(row, "metadataParts") : NULL;
                    if (!json_is_array(parts)) continue;
                    size_t pi;
                    json_t *part;
                    json_array_foreach(parts, pi, part) {
                        json_t *pt = json_is_object(part) ? json_object_get(part, "text") : NULL;
                        const char *pc = json_is_object(pt) ? json_string_value(json_object_get(pt, "content")) : NULL;
                        if (!pc || !pc[0]) continue;
                        if (pc[0] == '@' && page->handle[0] == '\0') {
                            snprintf(page->handle, sizeof(page->handle), "%s", pc);
                        } else if (page->subscribers[0] == '\0' &&
                                   (strstr(pc, "suscriptor") || strstr(pc, "subscriber") || strstr(pc, "Suscriptor"))) {
                            snprintf(page->subscribers, sizeof(page->subscribers), "%s", pc);
                        }
                    }
                }
            }
            if (page->description[0] == '\0') {
                json_t *desc = json_object_get(phvm, "description");
                json_t *dpvm = json_is_object(desc) ? json_object_get(desc, "descriptionPreviewViewModel") : NULL;
                json_t *dtxt = json_is_object(dpvm) ? json_object_get(dpvm, "description") : NULL;
                const char *dc = json_is_object(dtxt) ? json_string_value(json_object_get(dtxt, "content")) : NULL;
                if (dc && dc[0]) snprintf(page->description, sizeof(page->description), "%s", dc);
            }
            if (page->avatar_url[0] == '\0') {
                json_t *img = json_object_get(phvm, "image");
                json_t *davm = json_is_object(img) ? json_object_get(img, "decoratedAvatarViewModel") : NULL;
                json_t *av = json_is_object(davm) ? json_object_get(davm, "avatar") : NULL;
                json_t *avm = json_is_object(av) ? json_object_get(av, "avatarViewModel") : NULL;
                json_t *aimg = json_is_object(avm) ? json_object_get(avm, "image") : NULL;
                json_t *srcs = json_is_object(aimg) ? json_object_get(aimg, "sources") : NULL;
                if (json_is_array(srcs)) {
                    pick_best_source_url(srcs, 240, page->avatar_url, sizeof(page->avatar_url), 1);
                }
            }
            if (page->banner_url[0] == '\0') {
                json_t *ban = json_object_get(phvm, "banner");
                json_t *ibvm = json_is_object(ban) ? json_object_get(ban, "imageBannerViewModel") : NULL;
                json_t *bimg = json_is_object(ibvm) ? json_object_get(ibvm, "image") : NULL;
                json_t *srcs = json_is_object(bimg) ? json_object_get(bimg, "sources") : NULL;
                if (json_is_array(srcs)) {
                    pick_best_source_url(srcs, 1280, page->banner_url, sizeof(page->banner_url), 0);
                }
            }
        }

        /* 2. Modelo clasico c4TabbedHeaderRenderer */
        json_t *c4 = json_object_get(node, "c4TabbedHeaderRenderer");
        if (json_is_object(c4)) {
            const char *t = json_string_value(json_object_get(c4, "title"));
            if (t && t[0] && page->name[0] == '\0') snprintf(page->name, sizeof(page->name), "%s", t);
            const char *h = extract_text_obj(json_object_get(c4, "channelHandleText"));
            if (h && h[0] && page->handle[0] == '\0') snprintf(page->handle, sizeof(page->handle), "%s", h);
            const char *s = extract_text_obj(json_object_get(c4, "subscriberCountText"));
            if (s && s[0] && page->subscribers[0] == '\0') snprintf(page->subscribers, sizeof(page->subscribers), "%s", s);
            if (page->avatar_url[0] == '\0') {
                json_t *av = json_object_get(c4, "avatar");
                if (json_is_object(av)) {
                    pick_best_source_url(json_object_get(av, "thumbnails"), 240, page->avatar_url, sizeof(page->avatar_url), 1);
                }
            }
            if (page->banner_url[0] == '\0') {
                json_t *ban = json_object_get(c4, "tvBanner");
                if (!json_is_object(ban)) ban = json_object_get(c4, "banner");
                if (!json_is_object(ban)) ban = json_object_get(c4, "mobileBanner");
                if (json_is_object(ban)) {
                    pick_best_source_url(json_object_get(ban, "thumbnails"), 1280, page->banner_url, sizeof(page->banner_url), 0);
                }
            }
        }

        /* 3. channelMetadataRenderer (siempre presente con descripcion y vanityChannelUrl) */
        json_t *cmr = json_object_get(node, "channelMetadataRenderer");
        if (json_is_object(cmr)) {
            const char *t = json_string_value(json_object_get(cmr, "title"));
            if (t && t[0] && page->name[0] == '\0') snprintf(page->name, sizeof(page->name), "%s", t);
            const char *d = json_string_value(json_object_get(cmr, "description"));
            if (d && d[0] && page->description[0] == '\0') snprintf(page->description, sizeof(page->description), "%s", d);
            const char *eid = json_string_value(json_object_get(cmr, "externalId"));
            if (eid && strncmp(eid, "UC", 2) == 0 && page->channel_id[0] == '\0') {
                snprintf(page->channel_id, sizeof(page->channel_id), "%s", eid);
            }
            const char *vanity = json_string_value(json_object_get(cmr, "vanityChannelUrl"));
            if (vanity && page->handle[0] == '\0') {
                const char *at = strchr(vanity, '@');
                if (at && at[1]) snprintf(page->handle, sizeof(page->handle), "%s", at);
            }
            if (page->avatar_url[0] == '\0') {
                json_t *av = json_object_get(cmr, "avatar");
                if (json_is_object(av)) {
                    pick_best_source_url(json_object_get(av, "thumbnails"), 240, page->avatar_url, sizeof(page->avatar_url), 1);
                }
            }
        }

        /* 4. Pestanas del canal (Videos, Shorts, Publicaciones/Comunidad, En vivo) */
        if (tabs) {
            json_t *tr = json_object_get(node, "tabRenderer");
            if (json_is_object(tr)) {
                json_t *ep = json_object_get(tr, "endpoint");
                json_t *bep = json_is_object(ep) ? json_object_get(ep, "browseEndpoint") : NULL;
                const char *params = json_is_object(bep) ? json_string_value(json_object_get(bep, "params")) : NULL;
                json_t *cm = json_is_object(ep) ? json_object_get(ep, "commandMetadata") : NULL;
                json_t *wcm = json_is_object(cm) ? json_object_get(cm, "webCommandMetadata") : NULL;
                const char *wurl = json_is_object(wcm) ? json_string_value(json_object_get(wcm, "url")) : NULL;
                const char *ttitle = json_string_value(json_object_get(tr, "title"));

                if (params && params[0]) {
                    if ((wurl && strstr(wurl, "/videos")) ||
                        (ttitle && (strcasecmp(ttitle, "Videos") == 0 || strcasecmp(ttitle, "Vídeos") == 0))) {
                        if (tabs->videos[0] == '\0') snprintf(tabs->videos, sizeof(tabs->videos), "%s", params);
                    } else if ((wurl && strstr(wurl, "/shorts")) ||
                               (ttitle && strcasecmp(ttitle, "Shorts") == 0)) {
                        if (tabs->shorts[0] == '\0') snprintf(tabs->shorts, sizeof(tabs->shorts), "%s", params);
                    } else if ((wurl && (strstr(wurl, "/posts") || strstr(wurl, "/community"))) ||
                               (ttitle && (strstr(ttitle, "Publicacion") || strstr(ttitle, "Comunidad") ||
                                           strstr(ttitle, "Posts") || strstr(ttitle, "Community")))) {
                        if (tabs->posts[0] == '\0') snprintf(tabs->posts, sizeof(tabs->posts), "%s", params);
                    } else if ((wurl && strstr(wurl, "/streams")) ||
                               (ttitle && (strstr(ttitle, "En vivo") || strstr(ttitle, "Directo") ||
                                           strcasecmp(ttitle, "Live") == 0))) {
                        if (tabs->live[0] == '\0') snprintf(tabs->live, sizeof(tabs->live), "%s", params);
                    }
                }
            }
        }

        const char *k;
        json_t *v;
        json_object_foreach(node, k, v) {
            if (strcmp(k, "responseContext") == 0 || strcmp(k, "trackingParams") == 0 ||
                strcmp(k, "frameworkUpdates") == 0 || strcmp(k, "topbar") == 0) {
                continue;
            }
            extract_channel_header(v, depth + 1, page, tabs);
        }
    } else if (json_is_array(node)) {
        size_t i;
        json_t *v;
        json_array_foreach(node, i, v) {
            extract_channel_header(v, depth + 1, page, tabs);
        }
    }
}

static void walk_channel_posts(json_t *node, int depth,
                               YoutubeChannelPost *posts, unsigned int cap, unsigned int *count)
{
    if (!node || depth > 24 || !posts || !count || *count >= cap) return;

    if (json_is_object(node)) {
        json_t *bpr = json_object_get(node, "backstagePostRenderer");
        if (json_is_object(bpr)) {
            YoutubeChannelPost p;
            memset(&p, 0, sizeof(p));

            const char *pid = json_string_value(json_object_get(bpr, "postId"));
            if (pid && pid[0]) {
                for (unsigned int i = 0; i < *count; i++) {
                    if (strcmp(posts[i].id, pid) == 0) return;
                }
                snprintf(p.id, sizeof(p.id), "%s", pid);
            }

            extract_runs_concat(json_object_get(bpr, "contentText"), p.text, sizeof(p.text));
            const char *pub = extract_text_obj(json_object_get(bpr, "publishedTimeText"));
            if (pub && pub[0]) snprintf(p.published, sizeof(p.published), "%s", pub);

            const char *votes = extract_text_obj(json_object_get(bpr, "voteCount"));
            snprintf(p.likes, sizeof(p.likes), "%s", (votes && votes[0]) ? votes : "0");

            json_t *ab = json_object_get(bpr, "actionButtons");
            json_t *cabr = json_is_object(ab) ? json_object_get(ab, "commentActionButtonsRenderer") : NULL;
            json_t *rbtn = json_is_object(cabr) ? json_object_get(cabr, "replyButton") : NULL;
            json_t *br = json_is_object(rbtn) ? json_object_get(rbtn, "buttonRenderer") : NULL;
            const char *cmts = json_is_object(br) ? extract_text_obj(json_object_get(br, "text")) : NULL;
            if (cmts && cmts[0]) snprintf(p.comments, sizeof(p.comments), "%s", cmts);

            json_t *att = json_object_get(bpr, "backstageAttachment");
            if (json_is_object(att)) {
                json_t *bir = json_object_get(att, "backstageImageRenderer");
                json_t *pmir = json_object_get(att, "postMultiImageRenderer");
                json_t *vr = json_object_get(att, "videoRenderer");
                if (json_is_object(bir)) {
                    json_t *img = json_object_get(bir, "image");
                    if (json_is_object(img)) {
                        pick_best_source_url(json_object_get(img, "thumbnails"), 640,
                                             p.image_url, sizeof(p.image_url), 0);
                        p.image_count = 1;
                    }
                } else if (json_is_object(pmir)) {
                    json_t *imgs = json_object_get(pmir, "images");
                    if (json_is_array(imgs) && json_array_size(imgs) > 0) {
                        p.image_count = (int)json_array_size(imgs);
                        json_t *first = json_array_get(imgs, 0);
                        json_t *fbir = json_is_object(first) ? json_object_get(first, "backstageImageRenderer") : NULL;
                        json_t *fimg = json_is_object(fbir) ? json_object_get(fbir, "image") : NULL;
                        if (json_is_object(fimg)) {
                            pick_best_source_url(json_object_get(fimg, "thumbnails"), 640,
                                                 p.image_url, sizeof(p.image_url), 0);
                        }
                    }
                } else if (json_is_object(vr)) {
                    json_t *th = json_object_get(vr, "thumbnail");
                    if (json_is_object(th)) {
                        pick_best_source_url(json_object_get(th, "thumbnails"), 480,
                                             p.image_url, sizeof(p.image_url), 0);
                        p.image_count = 1;
                    }
                }
            }

            if (p.text[0] != '\0' || p.image_url[0] != '\0') {
                posts[*count] = p;
                (*count)++;
            }
            return;
        }

        const char *k;
        json_t *v;
        json_object_foreach(node, k, v) {
            if (*count >= cap) break;
            if (strcmp(k, "responseContext") == 0 || strcmp(k, "trackingParams") == 0 ||
                strcmp(k, "frameworkUpdates") == 0) {
                continue;
            }
            walk_channel_posts(v, depth + 1, posts, cap, count);
        }
    } else if (json_is_array(node)) {
        size_t i;
        json_t *v;
        json_array_foreach(node, i, v) {
            if (*count >= cap) break;
            walk_channel_posts(v, depth + 1, posts, cap, count);
        }
    }
}

static void merge_channel_videos(YoutubeChannelPage *page, const YoutubeVideo *batch,
                                 unsigned int batch_count, int live_only)
{
    if (!page || !batch) return;
    for (unsigned int i = 0; i < batch_count; i++) {
        YoutubeVideo v = batch[i];
        if (v.channel[0] == '\0' && page->name[0] != '\0') {
            snprintf(v.channel, sizeof(v.channel), "%s", page->name);
        }
        if (v.is_live) {
            if (page->live_count < CHANNEL_MAX_LIVE &&
                !video_already_added(page->live_videos, page->live_count, v.id)) {
                page->live_videos[page->live_count++] = v;
            }
        } else if (!live_only) {
            if (page->video_count < CHANNEL_MAX_VIDEOS &&
                !video_already_added(page->live_videos, page->live_count, v.id) &&
                !video_already_added(page->videos, page->video_count, v.id)) {
                page->videos[page->video_count++] = v;
            }
        }
    }
}

InnerTubeStatus innertube_fetch_channel(AuthSession *session,
                                        const char *channel_id,
                                        const char *channel_name,
                                        const char *hl,
                                        const char *gl,
                                        YoutubeChannelPage *out_page)
{
    if (!out_page) return IT_ERR_JSON;
    memset(out_page, 0, sizeof(*out_page));

    if (channel_id && strncmp(channel_id, "UC", 2) == 0) {
        snprintf(out_page->channel_id, sizeof(out_page->channel_id), "%s", channel_id);
    }
    if (channel_name && channel_name[0]) {
        snprintf(out_page->name, sizeof(out_page->name), "%s", channel_name);
    }

    /* 0. Si no tenemos channel_id (UC...), resolverlo buscando el canal por nombre */
    if (out_page->channel_id[0] == '\0' && channel_name && channel_name[0]) {
        void *sroot = NULL;
        if (innertube_post_endpoint("search", session, IT_CLIENT_WEB, hl, gl,
                                    NULL, channel_name, "EgIQAg==", &sroot) == IT_OK && sroot) {
            find_channel_id_in_search((json_t *)sroot, 0,
                                      out_page->channel_id, sizeof(out_page->channel_id),
                                      out_page->handle, sizeof(out_page->handle),
                                      out_page->subscribers, sizeof(out_page->subscribers),
                                      out_page->avatar_url, sizeof(out_page->avatar_url));
            json_decref((json_t *)sroot);
        }
        if (out_page->channel_id[0] == '\0') {
            sroot = NULL;
            if (innertube_post_endpoint("search", session, IT_CLIENT_WEB, hl, gl,
                                        NULL, channel_name, NULL, &sroot) == IT_OK && sroot) {
                find_channel_id_in_search((json_t *)sroot, 0,
                                          out_page->channel_id, sizeof(out_page->channel_id),
                                          out_page->handle, sizeof(out_page->handle),
                                          out_page->subscribers, sizeof(out_page->subscribers),
                                          out_page->avatar_url, sizeof(out_page->avatar_url));
                json_decref((json_t *)sroot);
            }
        }
    }

    if (out_page->channel_id[0] == '\0') {
        vt_log(VT_LOG_WARN, "[InnerTube] No se pudo resolver channel_id para '%s'",
               channel_name ? channel_name : "");
        return IT_ERR_NETWORK;
    }

    /* Desactivar filtros de historial/vistos para mostrar todo el catalogo del canal */
    int prev_skip_w = s_skip_watched_videos;
    int prev_skip_h = s_skip_home_seen;
    int prev_rec_h = s_record_home_seen;
    s_skip_watched_videos = 0;
    s_skip_home_seen = 0;
    s_record_home_seen = 0;

    ChannelTabParams tabs;
    memset(&tabs, 0, sizeof(tabs));

    YoutubeVideo *tmp_batch = (YoutubeVideo *)calloc(CHANNEL_MAX_VIDEOS, sizeof(YoutubeVideo));
    if (!tmp_batch) {
        s_skip_watched_videos = prev_skip_w;
        s_skip_home_seen = prev_skip_h;
        s_record_home_seen = prev_rec_h;
        return IT_ERR_NO_MEM;
    }

    /* 1. Pagina principal del canal: cabecera, banner, directos activos, videos, posts y tabs */
    void *raw_root = NULL;
    InnerTubeStatus st = innertube_post_endpoint("browse", session, IT_CLIENT_WEB, hl, gl,
                                                 out_page->channel_id, NULL, NULL, &raw_root);
    if (st == IT_OK && raw_root) {
        json_t *root = (json_t *)raw_root;
        extract_channel_header(root, 0, out_page, &tabs);

        unsigned int cnt = 0;
        walk_innertube_json(root, 0, 0, tmp_batch, CHANNEL_MAX_VIDEOS, &cnt);
        merge_channel_videos(out_page, tmp_batch, cnt, 0);

        walk_innertube_json(root, 0, 1, out_page->shorts, CHANNEL_MAX_SHORTS, &out_page->shorts_count);
        walk_channel_posts(root, 0, out_page->posts, CHANNEL_MAX_POSTS, &out_page->post_count);
        json_decref(root);
    }

    /* 2. Pestana de Videos del canal (para traer la lista completa de videos normales) */
    if (tabs.videos[0] != '\0' && out_page->video_count < 18) {
        raw_root = NULL;
        if (innertube_post_endpoint("browse", session, IT_CLIENT_WEB, hl, gl,
                                    out_page->channel_id, NULL, tabs.videos, &raw_root) == IT_OK && raw_root) {
            json_t *root = (json_t *)raw_root;
            unsigned int cnt = 0;
            walk_innertube_json(root, 0, 0, tmp_batch, CHANNEL_MAX_VIDEOS, &cnt);
            merge_channel_videos(out_page, tmp_batch, cnt, 0);
            json_decref(root);
        }
    }

    /* 3. Pestana de Publicaciones / Comunidad (solo si el canal tiene esa pestana) */
    if (tabs.posts[0] != '\0' && out_page->post_count < 4) {
        raw_root = NULL;
        if (innertube_post_endpoint("browse", session, IT_CLIENT_WEB, hl, gl,
                                    out_page->channel_id, NULL, tabs.posts, &raw_root) == IT_OK && raw_root) {
            json_t *root = (json_t *)raw_root;
            walk_channel_posts(root, 0, out_page->posts, CHANNEL_MAX_POSTS, &out_page->post_count);
            json_decref(root);
        }
    }

    /* 4. Pestana de Shorts del canal (si no vinieron suficientes en el inicio del canal) */
    if (tabs.shorts[0] != '\0' && out_page->shorts_count < 6) {
        raw_root = NULL;
        if (innertube_post_endpoint("browse", session, IT_CLIENT_WEB, hl, gl,
                                    out_page->channel_id, NULL, tabs.shorts, &raw_root) == IT_OK && raw_root) {
            json_t *root = (json_t *)raw_root;
            walk_innertube_json(root, 0, 1, out_page->shorts, CHANNEL_MAX_SHORTS, &out_page->shorts_count);
            json_decref(root);
        }
    }

    /* 5. Pestana de En Vivo (solo para detectar transmision activa si no salio en la portada) */
    if (tabs.live[0] != '\0' && out_page->live_count == 0) {
        raw_root = NULL;
        if (innertube_post_endpoint("browse", session, IT_CLIENT_WEB, hl, gl,
                                    out_page->channel_id, NULL, tabs.live, &raw_root) == IT_OK && raw_root) {
            json_t *root = (json_t *)raw_root;
            unsigned int cnt = 0;
            walk_innertube_json(root, 0, 0, tmp_batch, CHANNEL_MAX_VIDEOS, &cnt);
            merge_channel_videos(out_page, tmp_batch, cnt, 1);
            json_decref(root);
        }
    }

    free(tmp_batch);

    /* Rellenar nombre de canal en los Shorts si venia vacio */
    for (unsigned int i = 0; i < out_page->shorts_count; i++) {
        if (out_page->shorts[i].channel[0] == '\0' && out_page->name[0] != '\0') {
            snprintf(out_page->shorts[i].channel, sizeof(out_page->shorts[i].channel), "%s", out_page->name);
        }
    }

    s_skip_watched_videos = prev_skip_w;
    s_skip_home_seen = prev_skip_h;
    s_record_home_seen = prev_rec_h;

    vt_log(VT_LOG_INFO,
           "[InnerTube] Canal '%s' (%s) handle=%s subs='%s' live=%u videos=%u posts=%u shorts=%u banner=%s avatar=%s",
           out_page->name, out_page->channel_id, out_page->handle, out_page->subscribers,
           out_page->live_count, out_page->video_count, out_page->post_count, out_page->shorts_count,
           out_page->banner_url[0] ? "si" : "no", out_page->avatar_url[0] ? "si" : "no");

    return (out_page->name[0] != '\0' || out_page->video_count > 0 || out_page->live_count > 0)
           ? IT_OK : st;
}

static long execute_authenticated_tracking_get_once(const char *url, const AuthSession *session)
{
    if (!url || !url[0] || !session || !session->logged_in || !session->access_token[0]) return 0;

    CURL *curl = curl_easy_init();
    if (!curl) return 0;

    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers,
        "User-Agent: Mozilla/5.0 (ChromiumStylePlatform) Cobalt/Version");
    headers = curl_slist_append(headers, "Origin: https://www.youtube.com");
    headers = curl_slist_append(headers, "Referer: https://www.youtube.com/tv");
    headers = curl_slist_append(headers, "X-YouTube-Client-Name: 7");
    headers = curl_slist_append(headers, "X-YouTube-Client-Version: 5.20260707");
    headers = curl_slist_append(headers, "X-Goog-AuthUser: 0");

    char auth_header[640];
    snprintf(auth_header, sizeof(auth_header), "Authorization: Bearer %s", session->access_token);
    headers = curl_slist_append(headers, auth_header);

    InnerTubeBuffer discard_buf = {0};
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_UNRESTRICTED_AUTH, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, innertube_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&discard_buf);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 12L);
    vt_curl_verify(curl);

    curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    free(discard_buf.data);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return http_code;
}

static long execute_authenticated_tracking_get(const char *url, AuthSession *session)
{
    long code = execute_authenticated_tracking_get_once(url, session);
    if (code == 401 && session && session->logged_in) {
        if (auth_refresh_access_token(session) == AUTH_OK) {
            code = execute_authenticated_tracking_get_once(url, session);
        }
    }
    return code;
}

/* Extrae el valor crudo (ya URL-encoded) de un parametro query de una URL (ej. ei, vm, of) */
static int extract_url_query_param(const char *url, const char *param_name, char *out, size_t out_sz)
{
    if (!url || !param_name || !out || out_sz == 0) return 0;
    out[0] = '\0';
    size_t plen = strlen(param_name);
    const char *p = strchr(url, '?');
    if (!p) return 0;
    p++;
    while (*p) {
        if (strncmp(p, param_name, plen) == 0 && p[plen] == '=') {
            const char *val = p + plen + 1;
            const char *end = strchr(val, '&');
            size_t vlen = end ? (size_t)(end - val) : strlen(val);
            if (vlen > 0 && vlen < out_sz) {
                memcpy(out, val, vlen);
                out[vlen] = '\0';
                return 1;
            }
            return 0;
        }
        const char *amp = strchr(p, '&');
        if (!amp) break;
        p = amp + 1;
    }
    return 0;
}

static void generate_unique_cpn(char *out_cpn, const char *video_id)
{
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";
    static unsigned int s_cpn_seq = 1;
    s_cpn_seq++;
    unsigned int seed = s_cpn_seq * 2654435761u;
    if (video_id) {
        for (int i = 0; video_id[i]; i++) {
            seed = (seed ^ (unsigned char)video_id[i]) * 16777619u + (unsigned int)i;
        }
    }
    for (int i = 0; i < 16; i++) {
        seed = seed * 1103515245u + 12345u + (unsigned int)rand();
        out_cpn[i] = alphabet[(seed >> 16) & 63];
    }
    out_cpn[16] = '\0';
}

static char s_visitor_data[1024] = {0};

static void ensure_visitor_data(void)
{
    if (s_visitor_data[0] != '\0') return;

    CURL *curl = curl_easy_init();
    if (!curl) return;

    InnerTubeBuffer raw_buf = {0};
    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, "User-Agent: Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15");

    curl_easy_setopt(curl, CURLOPT_URL, "https://www.youtube.com/sw.js_data");
    curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, innertube_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&raw_buf);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 12L);
    vt_curl_verify(curl);

    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res == CURLE_OK && http_code == 200 && raw_buf.data && raw_buf.size > 30) {
        const char *p = raw_buf.data;
        while ((p = strstr(p, "\"Cg")) != NULL) {
            const char *start = p + 1;
            const char *end = strchr(start, '"');
            if (!end) break;
            size_t len = (size_t)(end - start);
            if (len >= 20 && len < sizeof(s_visitor_data)) {
                int valid = 1;
                for (size_t i = 0; i < len; i++) {
                    unsigned char ch = (unsigned char)start[i];
                    if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                          (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == '%' || ch == '=')) {
                        valid = 0;
                        break;
                    }
                }
                if (valid) {
                    memcpy(s_visitor_data, start, len);
                    s_visitor_data[len] = '\0';
                    vt_log(VT_LOG_INFO, "[InnerTube] visitorData obtenido (%u chars)", (unsigned int)len);
                    break;
                }
            }
            p = end + 1;
        }
    } else {
        vt_log(VT_LOG_WARN, "[InnerTube] No se pudo obtener visitorData (curl=%d http=%ld)",
               (int)res, http_code);
    }

    if (raw_buf.data) free(raw_buf.data);
}

static json_t *request_player_tracking_json(AuthSession *session,
                                            const char *video_id,
                                            const char *cpn,
                                            const char *hl,
                                            const char *gl,
                                            int client_mode)
{
    json_t *req = json_object();
    json_t *context = json_object();
    json_t *client = json_object();

    const char *custom_ua = NULL;
    const char *yt_client_id = NULL;
    const char *yt_client_ver = NULL;
    int is_mobile_client = 0;

    if (client_mode == 1) {
        /* ANDROID_VR: Devuelve streamingData (.mp4 / DASH directo sin signatureCipher) */
        json_object_set_new(client, "clientName", json_string("ANDROID_VR"));
        json_object_set_new(client, "clientVersion", json_string("1.65.10"));
        json_object_set_new(client, "deviceMake", json_string("Oculus"));
        json_object_set_new(client, "deviceModel", json_string("Quest 3"));
        json_object_set_new(client, "androidSdkVersion", json_integer(32));
        json_object_set_new(client, "osName", json_string("Android"));
        json_object_set_new(client, "osVersion", json_string("12L"));
        custom_ua = "com.google.android.apps.youtube.vr.oculus/1.65.10 (Linux; U; Android 12L; eureka-user Build/SQ3A.220605.009.A1) gzip";
        yt_client_id = "28";
        yt_client_ver = "1.65.10";
        is_mobile_client = 1;
    } else if (client_mode == 4) {
        /* ANDROID: Cliente oficial de YouTube Android (devuelve formats + adaptiveFormats DASH directos) */
        json_object_set_new(client, "clientName", json_string("ANDROID"));
        json_object_set_new(client, "clientVersion", json_string("20.10.38"));
        json_object_set_new(client, "androidSdkVersion", json_integer(30));
        json_object_set_new(client, "osName", json_string("Android"));
        json_object_set_new(client, "osVersion", json_string("11"));
        custom_ua = "com.google.android.youtube/20.10.38 (Linux; U; Android 11) gzip";
        yt_client_id = "3";
        yt_client_ver = "20.10.38";
        is_mobile_client = 1;
    } else if (client_mode == 2) {
        /* IOS: Respaldo movil para streamingData (formats + adaptiveFormats + HLS) */
        json_object_set_new(client, "clientName", json_string("IOS"));
        json_object_set_new(client, "clientVersion", json_string("21.02.3"));
        json_object_set_new(client, "deviceMake", json_string("Apple"));
        json_object_set_new(client, "deviceModel", json_string("iPhone16,2"));
        json_object_set_new(client, "osName", json_string("iPhone"));
        json_object_set_new(client, "osVersion", json_string("18.3.2.22D82"));
        custom_ua = "com.google.ios.youtube/21.02.3 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)";
        yt_client_id = "5";
        yt_client_ver = "21.02.3";
        is_mobile_client = 1;
    } else if (client_mode == 5) {
        /* VISIONOS: Cliente Apple visionOS de respaldo */
        json_object_set_new(client, "clientName", json_string("VISIONOS"));
        json_object_set_new(client, "clientVersion", json_string("1.02"));
        json_object_set_new(client, "deviceMake", json_string("Apple"));
        json_object_set_new(client, "deviceModel", json_string("RealityDevice17,1"));
        json_object_set_new(client, "osName", json_string("visionOS"));
        json_object_set_new(client, "osVersion", json_string("26.5.23O471"));
        custom_ua = "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15";
        yt_client_id = "101";
        yt_client_ver = "1.02";
        is_mobile_client = 1;
    } else if (client_mode == 3) {
        /* TVHTML5_SIMPLY_EMBEDDED_PLAYER con OAuth */
        json_object_set_new(client, "clientName", json_string("TVHTML5_SIMPLY_EMBEDDED_PLAYER"));
        json_object_set_new(client, "clientVersion", json_string("2.0"));
        json_object_set_new(client, "clientScreen", json_string("EMBED"));
        json_t *tp = json_object();
        json_object_set_new(tp, "embedUrl", json_string("https://www.youtube.com/"));
        json_object_set_new(context, "thirdParty", tp);
        yt_client_id = "85";
        yt_client_ver = "2.0";
    } else if (client_mode == 6) {
        /* TV_DOWNGRADED: TVHTML5 5.20260707 con OAuth (sin requerir TV PoToken) */
        json_object_set_new(client, "clientName", json_string("TVHTML5"));
        json_object_set_new(client, "clientVersion", json_string("5.20260707"));
        json_object_set_new(client, "clientScreen", json_string("WATCH"));
        json_object_set_new(client, "userAgent", json_string("Mozilla/5.0 (ChromiumStylePlatform) Cobalt/Version"));
        custom_ua = "Mozilla/5.0 (ChromiumStylePlatform) Cobalt/Version";
        yt_client_id = "7";
        yt_client_ver = "5.20260707";
    } else if (client_mode == 7) {
        /* TV_SAMSUNG: TVHTML5 5.20260707 Tizen con OAuth */
        json_object_set_new(client, "clientName", json_string("TVHTML5"));
        json_object_set_new(client, "clientVersion", json_string("5.20260707"));
        json_object_set_new(client, "clientScreen", json_string("WATCH"));
        json_object_set_new(client, "deviceMake", json_string("Samsung"));
        json_object_set_new(client, "deviceModel", json_string("UKS9800"));
        json_object_set_new(client, "osName", json_string("Tizen"));
        json_object_set_new(client, "osVersion", json_string("2.4.0"));
        json_object_set_new(client, "userAgent", json_string("Mozilla/5.0 (SMART-TV; Linux; Tizen 2.4.0) AppleWebKit/538.1 (KHTML, like Gecko) Version/2.4.0 TV Safari/538.1"));
        custom_ua = "Mozilla/5.0 (SMART-TV; Linux; Tizen 2.4.0) AppleWebKit/538.1 (KHTML, like Gecko) Version/2.4.0 TV Safari/538.1";
        yt_client_id = "7";
        yt_client_ver = "5.20260707";
    } else {
        /* TVHTML5 moderno (2026) con Cobalt 25 LTS y OAuth */
        json_object_set_new(client, "clientName", json_string("TVHTML5"));
        json_object_set_new(client, "clientVersion", json_string("7.20261214.16.00"));
        json_object_set_new(client, "clientScreen", json_string("WATCH"));
        json_object_set_new(client, "userAgent", json_string("Mozilla/5.0 (ChromiumStylePlatform) Cobalt/25.lts.30.1034943-gold (unlike Gecko), Unknown_TV_Unknown_0/Unknown (Unknown, Unknown)"));
        custom_ua = "Mozilla/5.0 (ChromiumStylePlatform) Cobalt/25.lts.30.1034943-gold (unlike Gecko), Unknown_TV_Unknown_0/Unknown (Unknown, Unknown)";
        yt_client_id = "7";
        yt_client_ver = "7.20261214.16.00";
    }

    json_object_set_new(client, "hl", json_string((hl && hl[0]) ? hl : i18n_get_hl()));
    json_object_set_new(client, "gl", json_string(sanitize_innertube_gl(gl)));
    if (is_mobile_client) {
        ensure_visitor_data();
        if (s_visitor_data[0] != '\0') {
            json_object_set_new(client, "visitorData", json_string(s_visitor_data));
        }
    }
    json_object_set_new(context, "client", client);
    if (!is_mobile_client) {
        json_t *user_obj = json_object();
        json_object_set_new(user_obj, "enableSafetyMode", json_false());
        json_object_set_new(user_obj, "lockedSafetyMode", json_false());
        json_object_set_new(context, "user", user_obj);
    }
    json_object_set_new(req, "context", context);
    json_object_set_new(req, "videoId", json_string(video_id));
    if (cpn && cpn[0] && !is_mobile_client) {
        json_object_set_new(req, "cpn", json_string(cpn));
    }
    json_object_set_new(req, "racyCheckOk", json_true());
    json_object_set_new(req, "contentCheckOk", json_true());

    if (!is_mobile_client) {
        json_t *pb_ctx = json_object();
        json_t *cpb_ctx = json_object();
        json_object_set_new(cpb_ctx, "html5Preference", json_string("HTML5_PREF_WANTS"));
        json_object_set_new(cpb_ctx, "signatureTimestamp", json_integer(20796));
        json_object_set_new(pb_ctx, "contentPlaybackContext", cpb_ctx);
        json_object_set_new(req, "playbackContext", pb_ctx);
    }

    char *payload = json_dumps(req, JSON_COMPACT);
    json_decref(req);
    if (!payload) return NULL;

    char url[256];
    snprintf(url, sizeof(url), "%s/player?prettyPrint=false", INNERTUBE_BASE_URL);

    InnerTubeBuffer raw_buf = {0};
    long http_code = 0;
    CURLcode res = CURLE_FAILED_INIT;

    for (int attempt = 0; attempt < 2; attempt++) {
        CURL *curl = curl_easy_init();
        if (!curl) break;

        struct curl_slist *headers = NULL;
        headers = curl_slist_append(headers, "Content-Type: application/json");
        headers = curl_slist_append(headers, "Accept: application/json");
        headers = curl_slist_append(headers, "X-Goog-Api-Format-Version: 2");
        if (yt_client_id) {
            char cid_hdr[64];
            snprintf(cid_hdr, sizeof(cid_hdr), "X-YouTube-Client-Name: %s", yt_client_id);
            headers = curl_slist_append(headers, cid_hdr);
        }
        if (yt_client_ver) {
            char cver_hdr[64];
            snprintf(cver_hdr, sizeof(cver_hdr), "X-YouTube-Client-Version: %s", yt_client_ver);
            headers = curl_slist_append(headers, cver_hdr);
        }
        if (is_mobile_client && s_visitor_data[0] != '\0') {
            char vd_hdr[1152];
            snprintf(vd_hdr, sizeof(vd_hdr), "X-Goog-Visitor-Id: %s", s_visitor_data);
            headers = curl_slist_append(headers, vd_hdr);
        }
        if (custom_ua) {
            char ua_hdr[320];
            snprintf(ua_hdr, sizeof(ua_hdr), "User-Agent: %s", custom_ua);
            headers = curl_slist_append(headers, ua_hdr);
        } else {
            headers = curl_slist_append(headers,
                "User-Agent: Mozilla/5.0 (ChromiumStylePlatform) Cobalt/Version");
        }
        if (!is_mobile_client) {
            headers = curl_slist_append(headers, "Origin: https://www.youtube.com");
            headers = curl_slist_append(headers, "Referer: https://www.youtube.com/tv");
            if (session && session->logged_in && session->access_token[0] != '\0') {
                headers = curl_slist_append(headers, "X-Goog-AuthUser: 0");
                char auth_header[640];
                snprintf(auth_header, sizeof(auth_header), "Authorization: Bearer %s", session->access_token);
                headers = curl_slist_append(headers, auth_header);
            }
        }

        free(raw_buf.data);
        memset(&raw_buf, 0, sizeof(raw_buf));
        curl_easy_setopt(curl, CURLOPT_URL, url);
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, innertube_write_cb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&raw_buf);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 12L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
        vt_curl_verify(curl);

        res = curl_easy_perform(curl);
        http_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (attempt == 0 && !is_mobile_client && res == CURLE_OK && http_code == 401 &&
            session && session->logged_in && auth_refresh_access_token(session) == AUTH_OK) {
            continue;
        }
        break;
    }
    free(payload);

    if (res != CURLE_OK || http_code != 200 || !raw_buf.data) {
        vt_log(VT_LOG_WARN, "[InnerTube] /player modo=%d fallo curl=%d http=%ld",
               client_mode, (int)res, http_code);
        free(raw_buf.data);
        return NULL;
    }

    json_error_t jerr;
    json_t *root = json_loads(raw_buf.data, 0, &jerr);
    free(raw_buf.data);
    return root;
}

static void format_tracking_url_for_short(const char *base_url, int is_short, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!base_url || !base_url[0]) return;

    if (!is_short) {
        snprintf(out, out_sz, "%s", base_url);
        return;
    }

    /* Reemplazar el=detailpage o el=embedded por el=shortspage para que YouTube lo clasifique como Short */
    const char *el_pos = strstr(base_url, "el=detailpage");
    size_t el_len = 13;
    if (!el_pos) {
        el_pos = strstr(base_url, "el=embedded");
        el_len = 11;
    }
    if (el_pos) {
        size_t prefix_len = (size_t)(el_pos - base_url);
        if (prefix_len < out_sz - 32) {
            snprintf(out, out_sz, "%.*sel=shortspage%s",
                     (int)prefix_len, base_url, el_pos + el_len);
            return;
        }
    }

    if (strstr(base_url, "el=shortspage")) {
        snprintf(out, out_sz, "%s", base_url);
    } else {
        snprintf(out, out_sz, "%s&el=shortspage", base_url);
    }
}

static json_t *request_reel_item_watch_json(AuthSession *session,
                                            const char *video_id,
                                            const char *cpn,
                                            const char *hl,
                                            const char *gl)
{
    json_t *req = json_object();
    json_t *context = json_object();
    json_t *client = json_object();

    json_object_set_new(client, "clientName", json_string("TVHTML5"));
    json_object_set_new(client, "clientVersion", json_string("5.20260707"));
    json_object_set_new(client, "clientScreen", json_string("WATCH"));
    json_object_set_new(client, "userAgent", json_string("Mozilla/5.0 (ChromiumStylePlatform) Cobalt/Version"));
    json_object_set_new(client, "hl", json_string((hl && hl[0]) ? hl : i18n_get_hl()));
    json_object_set_new(client, "gl", json_string(sanitize_innertube_gl(gl)));
    json_object_set_new(context, "client", client);
    json_t *user_obj = json_object();
    json_object_set_new(user_obj, "enableSafetyMode", json_false());
    json_object_set_new(user_obj, "lockedSafetyMode", json_false());
    json_object_set_new(context, "user", user_obj);
    json_object_set_new(req, "context", context);

    json_t *player_req = json_object();
    json_object_set_new(player_req, "videoId", json_string(video_id));
    if (cpn && cpn[0]) {
        json_object_set_new(player_req, "cpn", json_string(cpn));
    }
    json_object_set_new(player_req, "racyCheckOk", json_true());
    json_object_set_new(player_req, "contentCheckOk", json_true());

    json_t *pb_ctx = json_object();
    json_t *cpb_ctx = json_object();
    char shorts_ref[96];
    snprintf(shorts_ref, sizeof(shorts_ref), "https://www.youtube.com/shorts/%s", video_id);
    json_object_set_new(cpb_ctx, "referer", json_string(shorts_ref));
    json_object_set_new(cpb_ctx, "html5Preference", json_string("HTML5_PREF_WANTS"));
    json_object_set_new(cpb_ctx, "signatureTimestamp", json_integer(20796));
    json_object_set_new(pb_ctx, "contentPlaybackContext", cpb_ctx);
    json_object_set_new(player_req, "playbackContext", pb_ctx);

    json_object_set_new(req, "playerRequest", player_req);
    json_object_set_new(req, "disablePlayerResponse", json_false());

    char *payload = json_dumps(req, JSON_COMPACT);
    json_decref(req);
    if (!payload) return NULL;

    char url[256];
    snprintf(url, sizeof(url), "%s/reel/reel_item_watch?prettyPrint=false", INNERTUBE_BASE_URL);

    long http_code = 0;
    InnerTubeBuffer raw_buf = {0};
    InnerTubeStatus st = execute_innertube_http_post(url, payload, session, IT_CLIENT_TV, &http_code, &raw_buf);
    free(payload);

    if (st != IT_OK || http_code != 200 || !raw_buf.data) {
        free(raw_buf.data);
        return NULL;
    }

    json_error_t jerr;
    json_t *root = json_loads(raw_buf.data, 0, &jerr);
    free(raw_buf.data);
    if (!root) return NULL;

    json_t *pr = json_object_get(root, "playerResponse");
    if (json_is_object(pr)) {
        json_incref(pr);
        json_decref(root);
        return pr;
    }
    json_decref(root);
    return NULL;
}

static void extract_caption_tracks_from_player_json(json_t *root, const char *video_id);

InnerTubeStatus innertube_watch_init(AuthSession *session,
                                     const char *video_id,
                                     int is_short,
                                     const char *hl,
                                     const char *gl,
                                     InnerTubeWatchSession *out_ws)
{
    if (!out_ws) return IT_ERR_JSON;
    memset(out_ws, 0, sizeof(InnerTubeWatchSession));
    if (!video_id || !video_id[0]) return IT_ERR_JSON;

    snprintf(out_ws->video_id, sizeof(out_ws->video_id), "%s", video_id);
    out_ws->is_short = is_short ? 1 : 0;

    if (!session || !session->logged_in) {
        return IT_OK;
    }

    auth_ensure_valid_token(session);
    generate_unique_cpn(out_ws->cpn, video_id);

    json_t *root = NULL;
    const char *play_status = NULL;
    int got_auth_tracking = 0;

    /*
     * CRITICO PARA HISTORIAL EN CUENTA DE GOOGLE:
     * Solo los clientes TV autenticados con `Authorization: Bearer <token>` (y SIN visitorData)
     * generan parametros `ei`, `vm`, `of` vinculados a la cuenta del usuario.
     * Probamos `TV_DOWNGRADED` (5.20260707, sin PoToken) -> `TV` moderno (7.20261214.16.00)
     * -> `TV_SAMSUNG` (5.20260707 Tizen), usando primero `/reel/reel_item_watch` en Shorts.
     */
    const char *play_reason = NULL;
    int used_mode = -1;

    if (is_short) {
        root = request_reel_item_watch_json(session, video_id, out_ws->cpn, hl, gl);
        if (root) {
            json_t *ps = json_object_get(root, "playabilityStatus");
            play_status = json_is_object(ps) ? json_string_value(json_object_get(ps, "status")) : NULL;
            play_reason = json_is_object(ps) ? json_string_value(json_object_get(ps, "reason")) : NULL;
            if (json_is_object(json_object_get(root, "playbackTracking"))) {
                got_auth_tracking = 1;
                used_mode = 99;
            }
        }
    }

    const int tv_modes[3] = { 6, 0, 7 };
    for (int m = 0; m < 3 && (!root || !got_auth_tracking || !play_status || strcmp(play_status, "OK") != 0); m++) {
        json_t *tv_root = request_player_tracking_json(session, video_id, out_ws->cpn, hl, gl, tv_modes[m]);
        if (tv_root) {
            json_t *ps = json_object_get(tv_root, "playabilityStatus");
            const char *st_str = json_is_object(ps) ? json_string_value(json_object_get(ps, "status")) : NULL;
            const char *rs_str = json_is_object(ps) ? json_string_value(json_object_get(ps, "reason")) : NULL;
            int has_pt = json_is_object(json_object_get(tv_root, "playbackTracking")) ? 1 : 0;
            if ((has_pt && (!got_auth_tracking || (st_str && strcmp(st_str, "OK") == 0))) || !root) {
                if (root) json_decref(root);
                root = tv_root;
                play_status = st_str;
                play_reason = rs_str;
                got_auth_tracking = has_pt;
                used_mode = tv_modes[m];
            } else {
                json_decref(tv_root);
            }
        }
    }

    if (!root) return IT_ERR_NETWORK;

    unsigned int len_sec = is_short ? 30 : 0;
    json_t *vd = json_object_get(root, "videoDetails");
    if (json_is_object(vd)) {
        const char *lstr = json_string_value(json_object_get(vd, "lengthSeconds"));
        if (lstr && atoi(lstr) > 0) {
            len_sec = (unsigned int)atoi(lstr);
        }
        if (json_is_true(json_object_get(vd, "isLive")) ||
            (json_is_true(json_object_get(vd, "isLiveContent")) && len_sec == 0)) {
            out_ws->is_live = 1;
            len_sec = 0;
        }
        const char *vtitle = json_string_value(json_object_get(vd, "title"));
        if (vtitle && vtitle[0]) {
            snprintf(out_ws->title, sizeof(out_ws->title), "%s", vtitle);
        }
        const char *vauth = json_string_value(json_object_get(vd, "author"));
        if (vauth && vauth[0]) {
            snprintf(out_ws->author, sizeof(out_ws->author), "%s", vauth);
        }
        const char *vcnt = json_string_value(json_object_get(vd, "viewCount"));
        if (vcnt && vcnt[0]) {
            out_ws->view_count = strtoul(vcnt, NULL, 10);
        }
    }
    out_ws->length_sec = len_sec;
    out_ws->auth_verified = got_auth_tracking;

    json_t *pt = json_object_get(root, "playbackTracking");
    if (json_is_object(pt)) {
        json_t *ptr_obj = json_object_get(pt, "ptrackingUrl");
        const char *ptr_base = json_is_object(ptr_obj)
            ? json_string_value(json_object_get(ptr_obj, "baseUrl")) : NULL;
        if (ptr_base && ptr_base[0]) {
            format_tracking_url_for_short(ptr_base, is_short,
                                          out_ws->ptracking_url, sizeof(out_ws->ptracking_url));
        }

        json_t *pb_obj = json_object_get(pt, "videostatsPlaybackUrl");
        const char *pb_base = json_is_object(pb_obj)
            ? json_string_value(json_object_get(pb_obj, "baseUrl")) : NULL;
        if (pb_base && pb_base[0]) {
            format_tracking_url_for_short(pb_base, is_short,
                                          out_ws->playback_url, sizeof(out_ws->playback_url));
            extract_url_query_param(pb_base, "ei", out_ws->ei, sizeof(out_ws->ei));
            extract_url_query_param(pb_base, "vm", out_ws->vm, sizeof(out_ws->vm));
            extract_url_query_param(pb_base, "of", out_ws->of, sizeof(out_ws->of));
        }

        json_t *wt_obj = json_object_get(pt, "videostatsWatchtimeUrl");
        const char *wt_base = json_is_object(wt_obj)
            ? json_string_value(json_object_get(wt_obj, "baseUrl")) : NULL;
        if (wt_base && wt_base[0]) {
            format_tracking_url_for_short(wt_base, is_short,
                                          out_ws->watchtime_url, sizeof(out_ws->watchtime_url));
            if (out_ws->ei[0] == '\0') extract_url_query_param(wt_base, "ei", out_ws->ei, sizeof(out_ws->ei));
            if (out_ws->vm[0] == '\0') extract_url_query_param(wt_base, "vm", out_ws->vm, sizeof(out_ws->vm));
            if (out_ws->of[0] == '\0') extract_url_query_param(wt_base, "of", out_ws->of, sizeof(out_ws->of));
        }
    }

    int has_core_params = (out_ws->ei[0] != '\0' && out_ws->vm[0] != '\0' && out_ws->of[0] != '\0');
    out_ws->valid = (got_auth_tracking && (has_core_params || out_ws->playback_url[0] != '\0' || out_ws->watchtime_url[0] != '\0')) ? 1 : 0;
    vt_log(VT_LOG_INFO,
           "[InnerTube] Tracking preparado video=%s short=%d live=%d modo=%d auth=%d playability=%s reason='%.64s' len=%us params=%d valid=%d",
           video_id, is_short, out_ws->is_live, used_mode, got_auth_tracking,
           play_status ? play_status : "?", play_reason ? play_reason : "",
           len_sec, has_core_params, out_ws->valid);
    extract_caption_tracks_from_player_json(root, video_id);
    json_decref(root);
    return IT_OK;
}

void innertube_watch_ping(AuthSession *session,
                          InnerTubeWatchSession *ws,
                          unsigned int start_sec,
                          unsigned int end_sec,
                          int is_final)
{
    if (!ws || !ws->valid || !session || !session->logged_in) return;
    auth_ensure_valid_token(session);

    unsigned int et = end_sec;
    if (!ws->is_live && ws->length_sec > 0 && et > ws->length_sec) {
        et = ws->length_sec;
    }
    unsigned int st = start_sec;
    if (st > et) st = et;

    const char *el_param = ws->is_short ? "shortspage" : "detailpage";
    long pb_code = 0, wt_code = 0;

    if (ws->ei[0] != '\0' && ws->vm[0] != '\0' && ws->of[0] != '\0') {
        /*
         * Usar los endpoints oficiales `www.youtube.com/api/stats/playback` y `watchtime`
         * con `Authorization: Bearer` y los tokens autenticados `ei`, `vm`, `of` de TVHTML5.
         * - `playback` SIN `final=1` crea el registro de historial sin marcarlo 100% visto.
         * - `watchtime` reporta exactamente el tramo visto (`st`..`et`) y la posicion real (`cmt`)
         *   para que otros dispositivos muestren el tiempo exacto visto y no altere el feed.
         */
        if (!ws->playback_sent) {
            char pb_url[1800];
            if (!ws->is_live && ws->length_sec > 0) {
                snprintf(pb_url, sizeof(pb_url),
                         "https://www.youtube.com/api/stats/playback?ns=yt&ver=2"
                         "&docid=%s&len=%u.0&cmt=%u.0&cpn=%s&ei=%s&vm=%s&of=%s&el=%s",
                         ws->video_id, ws->length_sec, st, ws->cpn,
                         ws->ei, ws->vm, ws->of, el_param);
            } else {
                snprintf(pb_url, sizeof(pb_url),
                         "https://www.youtube.com/api/stats/playback?ns=yt&ver=2"
                         "&docid=%s&cmt=%u.0&cpn=%s&ei=%s&vm=%s&of=%s&el=%s",
                         ws->video_id, st, ws->cpn,
                         ws->ei, ws->vm, ws->of, el_param);
            }
            pb_code = execute_authenticated_tracking_get(pb_url, session);
            ws->playback_sent = 1;
        }

        char wt_url[1800];
        if (!ws->is_live && ws->length_sec > 0) {
            snprintf(wt_url, sizeof(wt_url),
                     "https://www.youtube.com/api/stats/watchtime?ns=yt&ver=2"
                     "&docid=%s&len=%u.0&st=%u.0&et=%u.0&cmt=%u.0&cpn=%s&ei=%s&vm=%s&of=%s&el=%s&state=%s%s",
                     ws->video_id, ws->length_sec, st, et, et, ws->cpn,
                     ws->ei, ws->vm, ws->of, el_param,
                     is_final ? "paused" : "playing",
                     is_final ? "&final=1" : "");
        } else {
            snprintf(wt_url, sizeof(wt_url),
                     "https://www.youtube.com/api/stats/watchtime?ns=yt&ver=2"
                     "&docid=%s&st=%u.0&et=%u.0&cmt=%u.0&cpn=%s&ei=%s&vm=%s&of=%s&el=%s&live=1&state=%s%s",
                     ws->video_id, st, et, et, ws->cpn,
                     ws->ei, ws->vm, ws->of, el_param,
                     is_final ? "paused" : "playing",
                     is_final ? "&final=1" : "");
        }
        wt_code = execute_authenticated_tracking_get(wt_url, session);
        ws->last_reported_sec = et;
    } else {
        /* Respaldo directo si alguna respuesta no incluyo ei/vm/of parseables */
        if (!ws->playback_sent && ws->playback_url[0] != '\0') {
            char url[1800];
            snprintf(url, sizeof(url), "%s&ver=2&cpn=%s&cmt=%u.0",
                     ws->playback_url, ws->cpn, st);
            pb_code = execute_authenticated_tracking_get(url, session);
            ws->playback_sent = 1;
        }
        if (ws->watchtime_url[0] != '\0') {
            char url[1800];
            snprintf(url, sizeof(url),
                     "%s&ver=2&cpn=%s&st=%u.0&et=%u.0&cmt=%u.0&state=%s%s",
                     ws->watchtime_url, ws->cpn, st, et, et,
                     is_final ? "paused" : "playing",
                     is_final ? "&final=1" : "");
            wt_code = execute_authenticated_tracking_get(url, session);
            ws->last_reported_sec = et;
        }
    }

    vt_log(VT_LOG_INFO,
           "[InnerTube] Watchtime enviado video=%s short=%d live=%d st=%u et=%u len=%u final=%d pb=%ld wt=%ld",
           ws->video_id, ws->is_short, ws->is_live, st, et, ws->length_sec, is_final, pb_code, wt_code);
}

InnerTubeStatus innertube_report_watch(AuthSession *session,
                                       const char *video_id,
                                       const char *hl,
                                       const char *gl)
{
    if (!video_id || !video_id[0]) return IT_ERR_JSON;
    innertube_mark_video_watched(video_id);
    InnerTubeWatchSession ws;
    if (innertube_watch_init(session, video_id, 0, hl, gl, &ws) == IT_OK && ws.valid) {
        unsigned int sec = (ws.length_sec > 0 && ws.length_sec < 12) ? ws.length_sec : 10;
        innertube_watch_ping(session, &ws, 0, sec, 1);
    }
    return IT_OK;
}

static YoutubeCaptionTrack s_caption_tracks[YOUTUBE_MAX_CAPTION_TRACKS];
static volatile int s_caption_track_count = 0;
static char s_caption_video_id[32] = "";

void innertube_clear_caption_tracks(void)
{
    s_caption_track_count = 0;
    s_caption_video_id[0] = '\0';
}

int innertube_get_caption_tracks(YoutubeCaptionTrack *out, int max_count)
{
    int cnt = s_caption_track_count;
    if (cnt < 0) cnt = 0;
    if (cnt > YOUTUBE_MAX_CAPTION_TRACKS) cnt = YOUTUBE_MAX_CAPTION_TRACKS;
    if (out && max_count > 0) {
        if (cnt > max_count) cnt = max_count;
        for (int i = 0; i < cnt; i++) {
            out[i] = s_caption_tracks[i];
        }
    }
    return cnt;
}

static void extract_caption_name_text(json_t *name_obj, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!json_is_object(name_obj)) return;

    const char *st = json_string_value(json_object_get(name_obj, "simpleText"));
    if (st && st[0]) {
        snprintf(out, out_sz, "%s", st);
        return;
    }
    json_t *runs = json_object_get(name_obj, "runs");
    if (json_is_array(runs)) {
        size_t pos = 0;
        size_t idx;
        json_t *run;
        json_array_foreach(runs, idx, run) {
            const char *t = json_string_value(json_object_get(run, "text"));
            if (!t) continue;
            size_t tlen = strlen(t);
            if (pos + tlen >= out_sz) tlen = out_sz - 1 - pos;
            if (tlen > 0) {
                memcpy(out + pos, t, tlen);
                pos += tlen;
                out[pos] = '\0';
            }
        }
    }
}

static void extract_caption_tracks_from_player_json(json_t *root, const char *video_id)
{
    if (!root || !video_id || !video_id[0]) return;
    /* Si ya tenemos pistas para este mismo video, no sobrescribir */
    if (s_caption_track_count > 0 && strcmp(s_caption_video_id, video_id) == 0) {
        return;
    }

    json_t *caps = json_object_get(root, "captions");
    if (!json_is_object(caps)) return;
    json_t *pctl = json_object_get(caps, "playerCaptionsTracklistRenderer");
    if (!json_is_object(pctl)) return;
    json_t *tracks = json_object_get(pctl, "captionTracks");
    if (!json_is_array(tracks) || json_array_size(tracks) == 0) return;

    YoutubeCaptionTrack found[YOUTUBE_MAX_CAPTION_TRACKS];
    int found_cnt = 0;
    const char *pref_hl = i18n_get_hl();
    int has_pref_lang = 0;
    int first_translatable_idx = -1;

    size_t idx;
    json_t *tr;
    json_array_foreach(tracks, idx, tr) {
        if (!json_is_object(tr)) continue;
        const char *burl = json_string_value(json_object_get(tr, "baseUrl"));
        if (!burl || (strncmp(burl, "https://", 8) != 0 && strncmp(burl, "http://", 7) != 0)) {
            continue;
        }
        const char *lcode = json_string_value(json_object_get(tr, "languageCode"));
        if (!lcode || !lcode[0]) lcode = "und";

        const char *kind = json_string_value(json_object_get(tr, "kind"));
        const char *vssid = json_string_value(json_object_get(tr, "vssId"));
        int is_auto = ((kind && strcmp(kind, "asr") == 0) ||
                       (vssid && strncmp(vssid, "a.", 2) == 0)) ? 1 : 0;
        int is_trans = json_is_true(json_object_get(tr, "isTranslatable")) ? 1 : 0;

        char label[64] = {0};
        extract_caption_name_text(json_object_get(tr, "name"), label, sizeof(label));
        /* Si el nombre viene en un alfabeto que la fuente PGF no puede dibujar (ej. arabe/hindi/tailandes), usar codigo ISO */
        int non_latin = 0;
        for (const unsigned char *lp = (const unsigned char *)label; *lp; ) {
            if (*lp < 0x80) {
                lp++;
            } else if ((*lp & 0xE0) == 0xC0 && lp[1]) {
                unsigned int cp = ((unsigned int)(lp[0] & 0x1F) << 6) | (unsigned int)(lp[1] & 0x3F);
                if (cp >= 0x0370) { non_latin = 1; break; }
                lp += 2;
            } else {
                non_latin = 1;
                break;
            }
        }
        if (label[0] == '\0' || non_latin) {
            const char *es_l = http_lang_code_to_spanish(lcode);
            snprintf(label, sizeof(label), "%s%s",
                     es_l ? es_l : lcode,
                     is_auto ? " (auto)" : "");
        }

        int dup = 0;
        for (int i = 0; i < found_cnt; i++) {
            if (strcmp(found[i].lang, lcode) == 0 && found[i].is_auto == is_auto) {
                dup = 1;
                break;
            }
        }
        if (dup || found_cnt >= YOUTUBE_MAX_CAPTION_TRACKS - 1) continue;

        YoutubeCaptionTrack *dst = &found[found_cnt];
        memset(dst, 0, sizeof(*dst));
        snprintf(dst->lang, sizeof(dst->lang), "%s", lcode);
        snprintf(dst->label, sizeof(dst->label), "%s", label);
        snprintf(dst->base_url, sizeof(dst->base_url), "%s", burl);
        dst->is_auto = is_auto;
        dst->is_translatable = is_trans;

        if (strncmp(lcode, pref_hl, 2) == 0) has_pref_lang = 1;
        if (is_trans && first_translatable_idx < 0) first_translatable_idx = found_cnt;
        found_cnt++;
    }

    if (found_cnt == 0) return;

    /* Si no hay pista en el idioma activo pero alguna es traducible, agregar traduccion automatica */
    if (!has_pref_lang && first_translatable_idx >= 0 && found_cnt < YOUTUBE_MAX_CAPTION_TRACKS) {
        YoutubeCaptionTrack *dst = &found[found_cnt];
        memset(dst, 0, sizeof(*dst));
        snprintf(dst->lang, sizeof(dst->lang), "%s-tr", pref_hl);
        snprintf(dst->label, sizeof(dst->label), "%s (%s)",
                 i18n_lang_native_name(i18n_get_lang()), i18n_str(STR_TAG_TRANSLATED));
        const char *src_u = found[first_translatable_idx].base_url;
        snprintf(dst->base_url, sizeof(dst->base_url), "%s%stlang=%s",
                 src_u, strchr(src_u, '?') ? "&" : "?", pref_hl);
        dst->is_auto = 1;
        dst->is_translatable = 0;
        found_cnt++;
    }

    /* Ordenar: idioma activo primero, luego manuales antes que auto, luego alfabetico */
    for (int i = 0; i < found_cnt; i++) {
        for (int j = i + 1; j < found_cnt; j++) {
            int pref_i = (strncmp(found[i].lang, pref_hl, 2) == 0) ? 1 : 0;
            int pref_j = (strncmp(found[j].lang, pref_hl, 2) == 0) ? 1 : 0;
            int swap = 0;
            if (pref_j != pref_i) {
                swap = pref_j > pref_i;
            } else if (found[j].is_auto != found[i].is_auto) {
                swap = found[j].is_auto < found[i].is_auto;
            } else if (strcmp(found[j].label, found[i].label) < 0) {
                swap = 1;
            }
            if (swap) {
                YoutubeCaptionTrack tmp = found[i];
                found[i] = found[j];
                found[j] = tmp;
            }
        }
    }

    for (int i = 0; i < found_cnt; i++) {
        s_caption_tracks[i] = found[i];
    }
    snprintf(s_caption_video_id, sizeof(s_caption_video_id), "%s", video_id);
    s_caption_track_count = found_cnt;
    vt_log(VT_LOG_INFO, "[InnerTube] Subtitulos detectados para %s: %d pistas (primera='%s')",
           video_id, found_cnt, found[0].label);
}

static void append_cleaned_codepoint(unsigned int cp, char *out, size_t out_sz,
                                     size_t *pos, int *last_was_space)
{
    /* Ignorar caracteres de control, formato invisible, bidi y marcas zero-width
     * que la fuente PGF de PS Vita dibuja como guiones bajos '_' */
    if (cp == '\r') return;
    if (cp == '\n' || cp == 0x2028 || cp == 0x2029) {
        while (*pos > 0 && out[*pos - 1] == ' ') (*pos)--;
        if (*pos > 0 && out[*pos - 1] != '\n' && *pos + 1 < out_sz) {
            out[(*pos)++] = '\n';
        }
        *last_was_space = 1;
        return;
    }
    if (cp == ' ' || cp == '\t' || cp == 0x00A0 || cp == 0x1680 ||
        (cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F ||
        cp == 0x205F || cp == 0x3000) {
        if (!(*last_was_space) && *pos + 1 < out_sz) {
            out[(*pos)++] = ' ';
            *last_was_space = 1;
        }
        return;
    }
    if (cp < 32 || (cp >= 0x007F && cp <= 0x009F) || cp == 0x00AD ||
        cp == 0x034F || cp == 0x061C || cp == 0x180E ||
        (cp >= 0x200B && cp <= 0x200F) ||
        (cp >= 0x202A && cp <= 0x202E) ||
        (cp >= 0x2060 && cp <= 0x206F) ||
        cp == 0xFEFF || cp >= 0xFFF0) {
        return;
    }
    /* Normalizar signos tipograficos comunes a ASCII limpio para PGF */
    if (cp == 0x2018 || cp == 0x2019 || cp == 0x201A || cp == 0x201B) {
        cp = '\'';
    } else if (cp == 0x201C || cp == 0x201D || cp == 0x201E || cp == 0x201F) {
        cp = '"';
    } else if (cp == 0x2010 || cp == 0x2011 || cp == 0x2012 ||
               cp == 0x2013 || cp == 0x2014 || cp == 0x2015) {
        cp = '-';
    } else if (cp == 0x2026) {
        if (*pos + 3 < out_sz) {
            out[(*pos)++] = '.';
            out[(*pos)++] = '.';
            out[(*pos)++] = '.';
            *last_was_space = 0;
        }
        return;
    }

    if (cp < 0x80) {
        if (*pos + 1 < out_sz) {
            out[(*pos)++] = (char)cp;
            *last_was_space = 0;
        }
    } else if (cp <= 0x7FF) {
        if (*pos + 2 < out_sz) {
            out[(*pos)++] = (char)(0xC0 | (cp >> 6));
            out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
            *last_was_space = 0;
        }
    } else if (cp <= 0xFFFF) {
        if (*pos + 3 < out_sz) {
            out[(*pos)++] = (char)(0xE0 | (cp >> 12));
            out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
            *last_was_space = 0;
        }
    }
}

static void clean_caption_text(const char *in, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!in) return;

    size_t pos = 0;
    int in_tag = 0;
    int last_was_space = 1;
    const unsigned char *p = (const unsigned char *)in;

    while (*p && pos + 4 < out_sz) {
        if (*p == '<') {
            in_tag = 1;
            p++;
            continue;
        }
        if (in_tag) {
            if (*p == '>') in_tag = 0;
            p++;
            continue;
        }
        if (*p == '&') {
            const char *semi = strchr((const char *)p, ';');
            size_t elen = semi ? (size_t)(semi - (const char *)p) : 0;
            if (semi && elen > 1 && elen <= 10) {
                unsigned int cp = 0;
                int matched = 1;
                if (strncmp((const char *)p, "&amp;", 5) == 0) cp = '&';
                else if (strncmp((const char *)p, "&quot;", 6) == 0) cp = '"';
                else if (strncmp((const char *)p, "&apos;", 6) == 0) cp = '\'';
                else if (strncmp((const char *)p, "&lt;", 4) == 0) cp = '<';
                else if (strncmp((const char *)p, "&gt;", 4) == 0) cp = '>';
                else if (strncmp((const char *)p, "&nbsp;", 6) == 0) cp = ' ';
                else if (p[1] == '#') {
                    if (p[2] == 'x' || p[2] == 'X') cp = (unsigned int)strtoul((const char *)p + 3, NULL, 16);
                    else cp = (unsigned int)strtoul((const char *)p + 2, NULL, 10);
                } else {
                    matched = 0;
                }
                if (matched) {
                    append_cleaned_codepoint(cp, out, out_sz, &pos, &last_was_space);
                    p = (const unsigned char *)semi + 1;
                    continue;
                }
            }
        }

        unsigned int cp = 0;
        if (*p < 0x80) {
            cp = *p++;
        } else if ((*p & 0xE0) == 0xC0 && p[1]) {
            cp = ((unsigned int)(p[0] & 0x1F) << 6) | (unsigned int)(p[1] & 0x3F);
            p += 2;
        } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = ((unsigned int)(p[0] & 0x0F) << 12) |
                 ((unsigned int)(p[1] & 0x3F) << 6) |
                 (unsigned int)(p[2] & 0x3F);
            p += 3;
        } else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            cp = ((unsigned int)(p[0] & 0x07) << 18) |
                 ((unsigned int)(p[1] & 0x3F) << 12) |
                 ((unsigned int)(p[2] & 0x3F) << 6) |
                 (unsigned int)(p[3] & 0x3F);
            p += 4;
        } else {
            p++;
            continue;
        }

        append_cleaned_codepoint(cp, out, out_sz, &pos, &last_was_space);
    }

    while (pos > 0 && (out[pos - 1] == ' ' || out[pos - 1] == '\n')) {
        pos--;
    }
    out[pos] = '\0';
}

static int parse_vtt_timestamp_ms(const char *s, unsigned int *out_ms)
{
    if (!s || !out_ms) return -1;
    while (*s == ' ' || *s == '\t') s++;
    unsigned int a = 0, b = 0, c = 0, ms = 0;
    const char *p = s;
    if (!isdigit((unsigned char)*p)) return -1;
    a = (unsigned int)strtoul(p, (char **)&p, 10);
    if (*p != ':') return -1;
    p++;
    if (!isdigit((unsigned char)*p)) return -1;
    b = (unsigned int)strtoul(p, (char **)&p, 10);

    if (*p == ':') {
        /* HH:MM:SS.mmm */
        p++;
        if (!isdigit((unsigned char)*p)) return -1;
        c = (unsigned int)strtoul(p, (char **)&p, 10);
        if (*p == '.' || *p == ',') {
            p++;
            ms = (unsigned int)strtoul(p, NULL, 10);
            if (ms > 999) ms = 999;
        }
        *out_ms = ((a * 3600U) + (b * 60U) + c) * 1000U + ms;
        return 0;
    } else if (*p == '.' || *p == ',') {
        /* MM:SS.mmm */
        p++;
        ms = (unsigned int)strtoul(p, NULL, 10);
        if (ms > 999) ms = 999;
        *out_ms = ((a * 60U) + b) * 1000U + ms;
        return 0;
    }
    return -1;
}

static void append_subtitle_cue(YoutubeSubtitleCue *out_cues, unsigned int max_cues,
                                unsigned int *count, unsigned int start_ms,
                                unsigned int end_ms, const char *raw_text)
{
    if (!out_cues || !count || !raw_text) return;
    if (end_ms <= start_ms + 30) return;

    char cleaned[192];
    clean_caption_text(raw_text, cleaned, sizeof(cleaned));
    if (cleaned[0] == '\0') return;

    /* Eliminar linea duplicada superior tipica del modo rolling (ASR) de YouTube */
    if (*count > 0) {
        YoutubeSubtitleCue *prev = &out_cues[*count - 1];
        if (strcmp(prev->text, cleaned) == 0 && start_ms <= prev->end_ms + 500) {
            if (end_ms > prev->end_ms) prev->end_ms = end_ms;
            return;
        }
        char *nl = strchr(cleaned, '\n');
        if (nl) {
            size_t l1_len = (size_t)(nl - cleaned);
            size_t prev_len = strlen(prev->text);
            if (l1_len > 0 && l1_len <= prev_len &&
                strncmp(prev->text + (prev_len - l1_len), cleaned, l1_len) == 0 &&
                nl[1] != '\0') {
                char only_new[192];
                snprintf(only_new, sizeof(only_new), "%s", nl + 1);
                snprintf(cleaned, sizeof(cleaned), "%s", only_new);
            }
        }
    }

    if (*count >= max_cues) return;
    YoutubeSubtitleCue *cue = &out_cues[(*count)++];
    cue->start_ms = start_ms;
    cue->end_ms = end_ms;
    snprintf(cue->text, sizeof(cue->text), "%s", cleaned);
}

static unsigned int parse_webvtt_subtitles(const char *data, YoutubeSubtitleCue *out_cues,
                                           unsigned int max_cues)
{
    unsigned int count = 0;
    const char *p = data;
    while (*p && count < max_cues) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        const char *arrow = NULL;
        for (size_t i = 0; i + 3 <= len; i++) {
            if (p[i] == '-' && p[i + 1] == '-' && p[i + 2] == '>') {
                arrow = p + i;
                break;
            }
        }
        if (arrow) {
            unsigned int s_ms = 0, e_ms = 0;
            if (parse_vtt_timestamp_ms(p, &s_ms) == 0 &&
                parse_vtt_timestamp_ms(arrow + 3, &e_ms) == 0) {
                char block[512];
                size_t bpos = 0;
                block[0] = '\0';
                const char *q = eol ? (eol + 1) : (p + len);
                while (*q) {
                    const char *qeol = strchr(q, '\n');
                    size_t qlen = qeol ? (size_t)(qeol - q) : strlen(q);
                    size_t tlen = qlen;
                    while (tlen > 0 && (q[tlen - 1] == '\r' || q[tlen - 1] == ' ')) tlen--;
                    if (tlen == 0) {
                        p = qeol ? (qeol + 1) : (q + qlen);
                        break;
                    }
                    if (bpos > 0 && bpos + 1 < sizeof(block)) {
                        block[bpos++] = '\n';
                    }
                    if (bpos + tlen >= sizeof(block)) tlen = sizeof(block) - 1 - bpos;
                    if (tlen > 0) {
                        memcpy(block + bpos, q, tlen);
                        bpos += tlen;
                        block[bpos] = '\0';
                    }
                    q = qeol ? (qeol + 1) : (q + qlen);
                    p = q;
                }
                append_subtitle_cue(out_cues, max_cues, &count, s_ms, e_ms, block);
                continue;
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    return count;
}

static unsigned int parse_xml_subtitles(const char *data, YoutubeSubtitleCue *out_cues,
                                        unsigned int max_cues)
{
    unsigned int count = 0;
    const char *p = data;
    while (*p && count < max_cues) {
        const char *tag = strstr(p, "<text ");
        if (!tag) break;
        const char *gt = strchr(tag, '>');
        if (!gt) break;
        const char *close = strstr(gt + 1, "</text>");
        if (!close) break;

        double start_s = 0.0, dur_s = 3.0;
        const char *sp = strstr(tag, "start=\"");
        if (sp && sp < gt) start_s = strtod(sp + 7, NULL);
        const char *dp = strstr(tag, "dur=\"");
        if (dp && dp < gt) dur_s = strtod(dp + 5, NULL);
        if (dur_s <= 0.05) dur_s = 2.5;

        size_t inner_len = (size_t)(close - (gt + 1));
        char raw[512];
        if (inner_len >= sizeof(raw)) inner_len = sizeof(raw) - 1;
        memcpy(raw, gt + 1, inner_len);
        raw[inner_len] = '\0';

        unsigned int s_ms = (unsigned int)(start_s * 1000.0);
        unsigned int e_ms = s_ms + (unsigned int)(dur_s * 1000.0);
        append_subtitle_cue(out_cues, max_cues, &count, s_ms, e_ms, raw);
        p = close + 7;
    }
    return count;
}

static int fetch_caption_raw_curl(const char *url, InnerTubeBuffer *out_buf, long *out_http)
{
    if (!url || !out_buf) return -1;
    memset(out_buf, 0, sizeof(*out_buf));
    if (out_http) *out_http = 0;

    CURL *curl = curl_easy_init();
    if (!curl) return -1;

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_USERAGENT,
                     "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                     "(KHTML, like Gecko) Chrome/128.0.0.0 Safari/537.36");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, innertube_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, out_buf);
    vt_curl_verify(curl);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);

    CURLcode res = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(curl);
    if (out_http) *out_http = code;

    if (res != CURLE_OK || code < 200 || code >= 300 || !out_buf->data || out_buf->size == 0) {
        free(out_buf->data);
        out_buf->data = NULL;
        out_buf->size = 0;
        return -1;
    }
    return 0;
}

int innertube_fetch_subtitles(const char *base_url,
                              YoutubeSubtitleCue *out_cues,
                              unsigned int max_cues)
{
    if (!base_url || !base_url[0] || !out_cues || max_cues == 0) return -1;

    /* Construir URL solicitando formato WebVTT (muy compacto y limpio) */
    char vtt_url[1664];
    const char *fmt_pos = strstr(base_url, "fmt=");
    if (fmt_pos) {
        size_t prefix_len = (size_t)(fmt_pos - base_url);
        const char *after = strchr(fmt_pos, '&');
        if (prefix_len < sizeof(vtt_url) - 32) {
            memcpy(vtt_url, base_url, prefix_len);
            vtt_url[prefix_len] = '\0';
            snprintf(vtt_url + prefix_len, sizeof(vtt_url) - prefix_len,
                     "fmt=vtt%s", after ? after : "");
        } else {
            snprintf(vtt_url, sizeof(vtt_url), "%s", base_url);
        }
    } else {
        snprintf(vtt_url, sizeof(vtt_url), "%s%sfmt=vtt",
                 base_url, strchr(base_url, '?') ? "&" : "?");
    }

    InnerTubeBuffer buf;
    long http_code = 0;
    unsigned int count = 0;

    if (fetch_caption_raw_curl(vtt_url, &buf, &http_code) == 0 && buf.data) {
        count = parse_webvtt_subtitles(buf.data, out_cues, max_cues);
        if (count == 0 && strstr(buf.data, "<text ") != NULL) {
            count = parse_xml_subtitles(buf.data, out_cues, max_cues);
        }
        vt_log(VT_LOG_INFO, "[InnerTube] Subtitulos descargados (vtt): %u cues (http=%ld bytes=%u)",
               count, http_code, (unsigned int)buf.size);
        free(buf.data);
    }

    /* Respaldo: intentar base_url original (XML timedtext) si VTT devolvio 0 cues */
    if (count == 0 && strcmp(vtt_url, base_url) != 0) {
        if (fetch_caption_raw_curl(base_url, &buf, &http_code) == 0 && buf.data) {
            if (strstr(buf.data, "<text ") != NULL) {
                count = parse_xml_subtitles(buf.data, out_cues, max_cues);
            } else {
                count = parse_webvtt_subtitles(buf.data, out_cues, max_cues);
            }
            vt_log(VT_LOG_INFO, "[InnerTube] Subtitulos respaldo (xml): %u cues (http=%ld bytes=%u)",
                   count, http_code, (unsigned int)buf.size);
            free(buf.data);
        }
    }

    return (int)count;
}

static int pick_best_mp4_from_player_json(json_t *root, unsigned int max_quality,
                                          char *out_url, size_t out_size,
                                          char *out_audio_url, size_t audio_size,
                                          int *out_is_adaptive,
                                          unsigned int *out_selected_height)
{
    if (!root || !out_url || out_size == 0) return -1;
    out_url[0] = '\0';
    if (out_audio_url && audio_size > 0) out_audio_url[0] = '\0';
    if (out_is_adaptive) *out_is_adaptive = 0;
    if (out_selected_height) *out_selected_height = 0;

    json_t *sd = json_object_get(root, "streamingData");
    if (!json_is_object(sd)) return -1;

    /*
     * 1. Priorizar hlsManifestUrl (VISIONOS / IOS / directos):
     *    - En directos en vivo: segmentos MPEG-TS ya muxed (H.264 + AAC).
     *    - En videos/Shorts (VISIONOS): segmentos HLS sin throttling (~400-650 KB/s,
     *      sin 403 ni limite de 60s), que http.c muxea en tiempo real a un unico MPEG-TS.
     */
    const char *hls_url = json_string_value(json_object_get(sd, "hlsManifestUrl"));
    if (hls_url && strncmp(hls_url, "https://", 8) == 0) {
        snprintf(out_url, out_size, "%s", hls_url);
        if (out_selected_height) *out_selected_height = max_quality;
        return 0;
    }

    json_t *vd = json_object_get(root, "videoDetails");
    int is_live = (json_is_object(vd) && json_is_true(json_object_get(vd, "isLive")));
    if (is_live) {
        return -1;
    }

    /* 2. Respaldo: formatos progresivos combinados (formats: itag 18 / 22) */
    const char *best_prog_url = NULL;
    unsigned int best_prog_score = 0;
    unsigned int best_prog_height = 0;

    json_t *formats = json_object_get(sd, "formats");
    if (json_is_array(formats)) {
        size_t idx;
        json_t *fmt;
        json_array_foreach(formats, idx, fmt) {
            const char *url = json_string_value(json_object_get(fmt, "url"));
            if (!url || !url[0]) continue;

            const char *mime = json_string_value(json_object_get(fmt, "mimeType"));
            if (mime && strncmp(mime, "video/mp4", 9) != 0) continue;

            int itag = (int)json_integer_value(json_object_get(fmt, "itag"));
            unsigned int h = (unsigned int)json_integer_value(json_object_get(fmt, "height"));
            unsigned int w = (unsigned int)json_integer_value(json_object_get(fmt, "width"));
            unsigned int short_side = (w > 0 && h > 0) ? (w < h ? w : h) : h;
            if (short_side == 0) {
                short_side = (itag == 22) ? 720 : 360;
            }

            unsigned int score = short_side;
            if (short_side <= max_quality) {
                score += 1000;
            }
            if (score >= best_prog_score) {
                best_prog_score = score;
                best_prog_url = url;
                best_prog_height = short_side;
            }
        }
    }

    if (best_prog_url && best_prog_url[0]) {
        snprintf(out_url, out_size, "%s", best_prog_url);
        if (out_selected_height) *out_selected_height = best_prog_height;
        return 0;
    }

    return -1;
}

InnerTubeStatus innertube_extract_direct_stream(AuthSession *session,
                                                const char *video_id,
                                                unsigned int max_quality,
                                                const char *hl,
                                                const char *gl,
                                                char *out_url,
                                                size_t out_size,
                                                char *out_audio_url,
                                                size_t audio_size)
{
    if (!video_id || !video_id[0] || !out_url || out_size == 0) return IT_ERR_JSON;
    out_url[0] = '\0';
    if (out_audio_url && audio_size > 0) out_audio_url[0] = '\0';

    char cpn[20];
    generate_unique_cpn(cpn, video_id);

    /* Probar VISIONOS (5) primero (HTTP 200 directo sin PO token en DASH+HLS), luego IOS (2), ANDROID (4) y ANDROID_VR (1) */
    const int modes[4] = { 5, 2, 4, 1 };
    for (int i = 0; i < 4; i++) {
        json_t *root = request_player_tracking_json(session, video_id, cpn, hl, gl, modes[i]);
        if (root) {
            char pstat_buf[32] = "?";
            json_t *ps = json_object_get(root, "playabilityStatus");
            const char *pstat = json_is_object(ps) ? json_string_value(json_object_get(ps, "status")) : NULL;
            if (pstat && pstat[0]) {
                snprintf(pstat_buf, sizeof(pstat_buf), "%s", pstat);
            }
            /* Si YouTube rechazo el visitorData en cache con LOGIN_REQUIRED, refrescarlo una vez */
            if (modes[i] == 5 && strcmp(pstat_buf, "LOGIN_REQUIRED") == 0 && s_visitor_data[0] != '\0') {
                json_decref(root);
                s_visitor_data[0] = '\0';
                root = request_player_tracking_json(session, video_id, cpn, hl, gl, modes[i]);
                if (!root) continue;
                ps = json_object_get(root, "playabilityStatus");
                pstat = json_is_object(ps) ? json_string_value(json_object_get(ps, "status")) : NULL;
                snprintf(pstat_buf, sizeof(pstat_buf), "%s", (pstat && pstat[0]) ? pstat : "?");
            }
            int is_adaptive = 0;
            unsigned int sel_h = 0;
            extract_caption_tracks_from_player_json(root, video_id);
            int ok = pick_best_mp4_from_player_json(root, max_quality > 0 ? max_quality : 720,
                                                    out_url, out_size,
                                                    out_audio_url, audio_size,
                                                    &is_adaptive, &sel_h);
            json_decref(root);
            if (ok == 0 && out_url[0] != '\0') {
                vt_log(VT_LOG_INFO,
                       "[InnerTube] Stream directo %s extraido (modo=%d status=%s res=%up) para %s",
                       is_adaptive ? "DASH(V+A)" : "MP4/HLS",
                       modes[i], pstat_buf, sel_h, video_id);
                return IT_OK;
            }
            vt_log(VT_LOG_INFO, "[InnerTube] Directo modo=%d sin stream usable (status=%s) para %s",
                   modes[i], pstat_buf, video_id);
        }
    }

    return IT_ERR_NETWORK;
}
