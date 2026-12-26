#include "youtube.h"
#include "account.h"
#include "../innertube/innertube.h"
#include "log.h"
#include "i18n.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/rtc.h>


static char region_code[3] = "US";
static int region_auto = 1;
static char auth_username[64];
static AuthSession s_oauth_session;
static unsigned int max_quality = 720;
static int autoplay_enabled = 1;
static int left_handed = 0;
static int left_keyboard = 0;
static int rear_touch_enabled = 1;
static int clock_24h = -1;       /* -1: as the console is set */

#define MAX_LOCAL_SUBS 32
#define MAX_LOCAL_RATINGS 64

static char s_sub_channels[MAX_LOCAL_SUBS][96];
static unsigned int s_sub_count = 0;

typedef struct {
    char video_id[32];
    int rating; /* 1=like, -1=dislike, 0=none */
} VideoRatingEntry;

static VideoRatingEntry s_ratings[MAX_LOCAL_RATINGS];
static unsigned int s_rating_count = 0;

static void load_local_subscriptions(void)
{
    s_sub_count = 0;
    FILE *f = fopen("ux0:data/VitaTube/subscriptions.txt", "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f) && s_sub_count < MAX_LOCAL_SUBS) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] != '\0') {
            snprintf(s_sub_channels[s_sub_count], sizeof(s_sub_channels[0]), "%s", line);
            s_sub_count++;
        }
    }
    fclose(f);
}

static void save_local_subscriptions(void)
{
    mkdir("ux0:data/VitaTube", 0777);
    FILE *f = fopen("ux0:data/VitaTube/subscriptions.txt", "w");
    if (!f) return;
    for (unsigned int i = 0; i < s_sub_count; i++) {
        fprintf(f, "%s\n", s_sub_channels[i]);
    }
    fclose(f);
}

static int is_local_subscription(const char *channel)
{
    if (!channel || !channel[0]) return 0;
    for (unsigned int i = 0; i < s_sub_count; i++) {
        if (strcasecmp(s_sub_channels[i], channel) == 0) {
            return 1;
        }
    }
    return 0;
}

static int toggle_local_subscription(const char *channel)
{
    if (!channel || !channel[0]) return 0;
    for (unsigned int i = 0; i < s_sub_count; i++) {
        if (strcasecmp(s_sub_channels[i], channel) == 0) {
            /* Eliminar suscripcion */
            for (unsigned int j = i; j + 1 < s_sub_count; j++) {
                strcpy(s_sub_channels[j], s_sub_channels[j + 1]);
            }
            s_sub_count--;
            save_local_subscriptions();
            return 0;
        }
    }
    /* Agregar nueva suscripcion al inicio */
    if (s_sub_count < MAX_LOCAL_SUBS) {
        for (unsigned int j = s_sub_count; j > 0; j--) {
            strcpy(s_sub_channels[j], s_sub_channels[j - 1]);
        }
        snprintf(s_sub_channels[0], sizeof(s_sub_channels[0]), "%s", channel);
        s_sub_count++;
    } else {
        for (unsigned int j = MAX_LOCAL_SUBS - 1; j > 0; j--) {
            strcpy(s_sub_channels[j], s_sub_channels[j - 1]);
        }
        snprintf(s_sub_channels[0], sizeof(s_sub_channels[0]), "%s", channel);
    }
    save_local_subscriptions();
    return 1;
}

int youtube_is_channel_subscribed(const char *channel_id, const char *channel)
{
    if (!s_oauth_session.logged_in) return is_local_subscription(channel);
    return account_subs_contains(channel_id, channel);
}

int youtube_toggle_channel_subscription(const char *channel_id, const char *channel)
{
    if (!s_oauth_session.logged_in) return toggle_local_subscription(channel);

    char known_id[25];
    if (!channel_id || !channel_id[0]) {
        account_subs_find_id(channel, known_id);
        channel_id = known_id;
    }
    int subscribe = !account_subs_contains(channel_id, NULL);
    if (!account_subs_change(channel_id, channel, subscribe)) return -1;
    /* the account takes over from an entry made before signing in */
    if (is_local_subscription(channel)) toggle_local_subscription(channel);
    return subscribe;
}

int youtube_has_subscriptions(void)
{
    return (s_sub_count > 0) || youtube_is_logged_in();
}

int youtube_get_video_rating(const char *video_id)
{
    if (!video_id || !video_id[0]) return 0;
    if (s_oauth_session.logged_in) return account_rating(video_id);
    for (unsigned int i = 0; i < s_rating_count; i++) {
        if (strcmp(s_ratings[i].video_id, video_id) == 0) {
            return s_ratings[i].rating;
        }
    }
    return 0;
}

void youtube_want_video_marks(const char *video_id)
{
    if (video_id && s_oauth_session.logged_in) account_want_marks(video_id);
}

void youtube_set_video_rating(const char *video_id, int rating)
{
    if (!video_id || !video_id[0]) return;
    if (s_oauth_session.logged_in) {
        account_rate(video_id, rating);
        return;
    }
    for (unsigned int i = 0; i < s_rating_count; i++) {
        if (strcmp(s_ratings[i].video_id, video_id) == 0) {
            s_ratings[i].rating = rating;
            return;
        }
    }
    if (s_rating_count < MAX_LOCAL_RATINGS) {
        snprintf(s_ratings[s_rating_count].video_id, sizeof(s_ratings[0].video_id), "%s", video_id);
        s_ratings[s_rating_count].rating = rating;
        s_rating_count++;
    } else {
        for (unsigned int j = 0; j + 1 < MAX_LOCAL_RATINGS; j++) {
            s_ratings[j] = s_ratings[j + 1];
        }
        snprintf(s_ratings[MAX_LOCAL_RATINGS - 1].video_id, sizeof(s_ratings[0].video_id), "%s", video_id);
        s_ratings[MAX_LOCAL_RATINGS - 1].rating = rating;
    }
}

static int parse_hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static unsigned int parse_hex_4(const char *s)
{
    int d0 = parse_hex_digit(s[0]);
    int d1 = parse_hex_digit(s[1]);
    int d2 = parse_hex_digit(s[2]);
    int d3 = parse_hex_digit(s[3]);
    if (d0 < 0 || d1 < 0 || d2 < 0 || d3 < 0) return 0;
    return (unsigned int)((d0 << 12) | (d1 << 8) | (d2 << 4) | d3);
}

static int extract_country_code(const char *json, char *out_code)
{
    if (!json || !out_code) return 0;

    /* 1. Buscar "countryCode":"XX" (ip-api.com) */
    const char *p = strstr(json, "\"countryCode\":\"");
    if (p) {
        p += 15;
        if (p[0] >= 'A' && p[0] <= 'Z' && p[1] >= 'A' && p[1] <= 'Z') {
            out_code[0] = p[0];
            out_code[1] = p[1];
            out_code[2] = '\0';
            return 1;
        }
    }

    /* 2. Buscar "country_code":"XX" (ipapi.co / ipwho.is) */
    p = strstr(json, "\"country_code\":\"");
    if (p) {
        p += 16;
        if (p[0] >= 'A' && p[0] <= 'Z' && p[1] >= 'A' && p[1] <= 'Z') {
            out_code[0] = p[0];
            out_code[1] = p[1];
            out_code[2] = '\0';
            return 1;
        }
    }

    /* 3. Buscar "country":"XX" (country.is) */
    p = strstr(json, "\"country\":\"");
    if (p) {
        p += 11;
        if (p[0] >= 'A' && p[0] <= 'Z' && p[1] >= 'A' && p[1] <= 'Z' && (p[2] == '"' || p[2] == '\0' || p[2] == ',')) {
            out_code[0] = p[0];
            out_code[1] = p[1];
            out_code[2] = '\0';
            return 1;
        }
    }

    return 0;
}

static int json_field(const char *start, const char *key, char *output,
                      unsigned int output_size)
{
    char marker[32];
    const char *value;
    unsigned int out_len = 0;
    unsigned int in_idx = 0;
    int written = snprintf(marker, sizeof(marker), "\"%s\":\"", key);

    if (written < 0 || written >= (int)sizeof(marker)) return -1;
    value = strstr(start, marker);
    if (!value) return -1;
    value += written;

    while (value[in_idx] && value[in_idx] != '"' && out_len + 1 < output_size) {
        if (value[in_idx] == '\\' && value[in_idx + 1]) {
            char esc = value[in_idx + 1];
            if (esc == 'u' && value[in_idx + 2] && value[in_idx + 3] &&
                value[in_idx + 4] && value[in_idx + 5]) {
                unsigned int u1 = parse_hex_4(value + in_idx + 2);
                unsigned int codepoint = u1;
                in_idx += 6;

                /* Check for UTF-16 surrogate pair (common for emojis) */
                if (u1 >= 0xD800 && u1 <= 0xDBFF &&
                    value[in_idx] == '\\' && value[in_idx + 1] == 'u' &&
                    value[in_idx + 2] && value[in_idx + 3] &&
                    value[in_idx + 4] && value[in_idx + 5]) {
                    unsigned int u2 = parse_hex_4(value + in_idx + 2);
                    if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                        codepoint = 0x10000 + ((u1 - 0xD800) << 10) + (u2 - 0xDC00);
                        in_idx += 6;
                    }
                }

                /* Encode codepoint to valid UTF-8 */
                if (codepoint < 0x80) {
                    if (out_len + 1 < output_size) {
                        output[out_len++] = (char)codepoint;
                    }
                } else if (codepoint < 0x800) {
                    if (out_len + 2 < output_size) {
                        output[out_len++] = (char)(0xC0 | (codepoint >> 6));
                        output[out_len++] = (char)(0x80 | (codepoint & 0x3F));
                    }
                } else if (codepoint < 0x10000) {
                    if (out_len + 3 < output_size) {
                        output[out_len++] = (char)(0xE0 | (codepoint >> 12));
                        output[out_len++] = (char)(0x80 | ((codepoint >> 6) & 0x3F));
                        output[out_len++] = (char)(0x80 | (codepoint & 0x3F));
                    }
                } else if (codepoint <= 0x10FFFF) {
                    if (out_len + 4 < output_size) {
                        output[out_len++] = (char)(0xF0 | (codepoint >> 18));
                        output[out_len++] = (char)(0x80 | ((codepoint >> 12) & 0x3F));
                        output[out_len++] = (char)(0x80 | ((codepoint >> 6) & 0x3F));
                        output[out_len++] = (char)(0x80 | (codepoint & 0x3F));
                    }
                }
                continue;
            } else if (esc == 'n') {
                output[out_len++] = ' ';
                in_idx += 2;
                continue;
            } else if (esc == 'r') {
                in_idx += 2;
                continue;
            } else if (esc == 't') {
                output[out_len++] = ' ';
                in_idx += 2;
                continue;
            } else if (esc == '"' || esc == '\\' || esc == '/') {
                output[out_len++] = esc;
                in_idx += 2;
                continue;
            }
        }
        output[out_len++] = value[in_idx++];
    }

    output[out_len] = 0;
    return value[in_idx] == '"' ? (int)out_len : -1;
}

static unsigned long json_number(const char *start, const char *key)
{
    char marker[32];
    const char *value;
    int written = snprintf(marker, sizeof(marker), "\"%s\":", key);

    if (written < 0 || written >= (int)sizeof(marker)) return 0;
    value = strstr(start, marker);
    if (!value) return 0;
    value += written;
    while (*value == ' ') value++;
    if (*value == '-') return 0;
    return strtoul(value, NULL, 10);
}

static int json_boolean(const char *start, const char *key)
{
    char marker[32];
    const char *value;
    int written = snprintf(marker, sizeof(marker), "\"%s\":", key);

    if (written < 0 || written >= (int)sizeof(marker)) return 0;
    value = strstr(start, marker);
    return value && strncmp(value + written, "true", 4) == 0;
}

static int json_live_value(const char *start)
{
    const char *dur = strstr(start, "\"duration\":");
    if (dur && (dur[11] == '-' || (dur[11] == ' ' && dur[12] == '-'))) {
        return 1;
    }
    const char *upl = strstr(start, "\"uploaded\":");
    if (upl && (upl[11] == '-' || (upl[11] == ' ' && upl[12] == '-'))) {
        return 1;
    }
    return json_boolean(start, "isLive") ||
           json_boolean(start, "isLiveNow") ||
           json_boolean(start, "liveNow");
}

static int is_safe_query_char(char value)
{
    return (value >= 'a' && value <= 'z') ||
           (value >= 'A' && value <= 'Z') ||
           (value >= '0' && value <= '9') ||
           value == '-' || value == '_' || value == '.' || value == '~';
}

static int encode_query(const char *source, char *target, unsigned int size)
{
    static const char hex[] = "0123456789ABCDEF";
    unsigned int used = 0;

    while (*source && used + 4 < size) {
        unsigned char value = (unsigned char)*source++;
        if (is_safe_query_char((char)value)) {
            target[used++] = (char)value;
        } else if (value == ' ') {
            target[used++] = '+';
        } else {
            target[used++] = '%';
            target[used++] = hex[value >> 4];
            target[used++] = hex[value & 15];
        }
    }
    if (*source != 0 || used + 1 >= size) return -1;
    target[used] = 0;
    return 0;
}

static void load_config(void)
{
    FILE *file = fopen("ux0:data/VitaTube/config.ini", "r");
    char line[192];

    if (!file) {
        mkdir("ux0:data/VitaTube", 0777);
        file = fopen("ux0:data/VitaTube/config.ini", "w");
        if (file) {
            fprintf(file, "region=auto\nmax_quality=480\nautoplay=1\nlang=auto\n");
            fclose(file);
        }
        return;
    }
    while (fgets(line, sizeof(line), file)) {
        if (strncmp(line, "region=", 7) == 0 &&
                   strncmp(line + 7, "auto", 4) != 0) {
            if (sscanf(line + 7, "%2[A-Za-z]", region_code) != 1) {
                strcpy(region_code, "US");
            } else {
                region_auto = 0;
            }
        } else if (strncmp(line, "max_quality=", 12) == 0) {
            unsigned int q = 720;
            if (sscanf(line + 12, "%u", &q) == 1) {
                if (q == 360 || q == 480 || q == 720) {
                    max_quality = q;
                }
            }
        } else if (strncmp(line, "autoplay=", 9) == 0) {
            int a = 1;
            if (sscanf(line + 9, "%d", &a) == 1) {
                autoplay_enabled = (a != 0);
            }
        } else if (strncmp(line, "left_handed=", 12) == 0) {
            int l = 0;
            if (sscanf(line + 12, "%d", &l) == 1) {
                left_handed = (l != 0);
            }
        } else if (strncmp(line, "left_keyboard=", 14) == 0) {
            left_keyboard = atoi(line + 14) != 0;
        } else if (strncmp(line, "clock=", 6) == 0) {
            int hours = 0;
            if (sscanf(line + 6, "%d", &hours) == 1 && (hours == 12 || hours == 24)) {
                clock_24h = hours == 24;
            }
        } else if (strncmp(line, "rear_touch=", 11) == 0) {
            int r = 1;
            if (sscanf(line + 11, "%d", &r) == 1) {
                rear_touch_enabled = (r != 0);
            }
        } else if (strncmp(line, "lang=", 5) == 0) {
            char lbuf[16];
            if (sscanf(line + 5, "%15s", lbuf) == 1) {
                i18n_set_mode_code(lbuf);
            }
        }
    }
    fclose(file);
}

static char detected_region[3] = "US";

static void detect_region(void)
{
    char detected_buf[1024];
    int detected_ok = 0;

    /* Intento 1: ip-api.com (HTTP directo sin problemas de certificados TLS, devuelve JSON) */
    int r = http_get("http://ip-api.com/json/?fields=countryCode", detected_buf, sizeof(detected_buf));
    if (r > 0 && extract_country_code(detected_buf, detected_region)) {
        detected_ok = 1;
    }

    /* Intento 2: api.country.is (HTTP formato JSON) */
    if (!detected_ok) {
        r = http_get("http://api.country.is/", detected_buf, sizeof(detected_buf));
        if (r > 0 && extract_country_code(detected_buf, detected_region)) {
            detected_ok = 1;
        }
    }

    /* Intento 3: ipwho.is (HTTP formato JSON) */
    if (!detected_ok) {
        r = http_get("http://ipwho.is/?fields=country_code", detected_buf, sizeof(detected_buf));
        if (r > 0 && extract_country_code(detected_buf, detected_region)) {
            detected_ok = 1;
        }
    }

    /* Intento 4: ipapi.co con endpoint /json/ (compatible con Accept: application/json) */
    if (!detected_ok) {
        r = http_get("https://ipapi.co/json/", detected_buf, sizeof(detected_buf));
        if (r > 0 && extract_country_code(detected_buf, detected_region)) {
            detected_ok = 1;
        }
    }

    if (!detected_ok ||
        strcmp(detected_region, "CU") == 0 ||
        strcmp(detected_region, "XX") == 0 ||
        strcmp(detected_region, "ZZ") == 0 ||
        strcmp(detected_region, "UN") == 0) {
        strcpy(detected_region, "US");
        vt_log(VT_LOG_WARN, "[YouTube] Usando region compatible US para InnerTube");
    } else {
        vt_log(VT_LOG_INFO, "[YouTube] Region detectada exitosamente por IP: %s", detected_region);
    }
}

static void thumb_cache_start_prune(void);
static void thumb_cache_stop_prune(void);

int youtube_init(void)
{
    thumb_cache_start_prune();

    load_config();
    auth_username[0] = 0;

    /* Inicializar sesion OAuth 2.0 Device Flow desde ux0:data/vitatube/auth.json */
    if (auth_init(&s_oauth_session) == 0 && s_oauth_session.logged_in) {
        snprintf(auth_username, sizeof(auth_username), "Google OAuth");
        auth_ensure_valid_token(&s_oauth_session);
    }

    load_local_subscriptions();
    account_init();
    if (!s_oauth_session.logged_in) account_forget();

    /* detected even with a manual region, so "Auto" can be chosen later */
    detect_region();
    if (region_auto) strcpy(region_code, detected_region);
    vt_log(VT_LOG_INFO, "[YouTube] Inicializado region=%s oauth=%d",
           region_code, youtube_is_logged_in());
    return 0;
}

void youtube_shutdown(void)
{
    thumb_cache_stop_prune();
    account_shutdown();
}

AuthSession *youtube_auth_session(void)
{
    return &s_oauth_session;
}

int youtube_oauth_start(AuthDeviceCode *out_code)
{
    return (auth_request_device_code(out_code) == AUTH_OK) ? 0 : -1;
}

int youtube_oauth_poll(const AuthDeviceCode *code, volatile int *cancel_flag)
{
    AuthStatus st = auth_poll_for_token(code, &s_oauth_session, cancel_flag);
    if (st == AUTH_OK && s_oauth_session.logged_in) {
        snprintf(auth_username, sizeof(auth_username), "Google OAuth");
        innertube_reset_shorts_feed();
        account_forget();
        return 0;
    }
    return (int)st;
}

int youtube_is_logged_in(void)
{
    return s_oauth_session.logged_in;
}

void youtube_logout(void)
{
    auth_clear_session(&s_oauth_session);
    innertube_reset_shorts_feed();
    account_forget();
    auth_username[0] = 0;
}

static const struct { const char *code; const char *name; } s_regions[] = {
    {"DE", "Deutschland"}, {"AT", "Österreich"}, {"CH", "Schweiz"},
    {"US", "United States"}, {"GB", "United Kingdom"}, {"FR", "France"},
    {"ES", "España"}, {"IT", "Italia"}, {"PT", "Portugal"}, {"BR", "Brasil"},
    {"MX", "México"}, {"AR", "Argentina"}, {"JP", "日本 (Japan)"}, {"RU", "Россия"}
};
#define REGION_COUNT (sizeof(s_regions) / sizeof(s_regions[0]))

unsigned int youtube_region_count(void)
{
    return REGION_COUNT + 1;
}

const char *youtube_region_option_label(unsigned int option)
{
    static char label[32];
    if (option == 0) {
        snprintf(label, sizeof(label), "Auto (%s)", detected_region);
        return label;
    }
    return option <= REGION_COUNT ? s_regions[option - 1].name : "";
}

unsigned int youtube_region_selected(void)
{
    if (region_auto) return 0;
    for (unsigned int i = 0; i < REGION_COUNT; i++) {
        if (strcmp(s_regions[i].code, region_code) == 0) return i + 1;
    }
    return 0;
}

void youtube_select_region(unsigned int option)
{
    if (option > REGION_COUNT) return;
    region_auto = option == 0;
    strcpy(region_code, region_auto ? detected_region : s_regions[option - 1].code);
    innertube_reset_feed_cache();
}

const char *youtube_region_setting_label(void)
{
    static char label[32];
    if (region_auto) {
        snprintf(label, sizeof(label), "Auto (%s)", region_code);
        return label;
    }
    for (unsigned int i = 0; i < REGION_COUNT; i++) {
        if (strcmp(s_regions[i].code, region_code) == 0) return s_regions[i].name;
    }
    return region_code;
}

const char *youtube_region(void)
{
    return region_code;
}

const char *youtube_username(void)
{
    if (s_oauth_session.logged_in && auth_username[0] == 0) {
        return "Google OAuth";
    }
    return auth_username;
}

int youtube_search_videos(const char *query, YoutubeVideo *videos, unsigned int capacity)
{
    if (!query || !query[0] || !videos || capacity == 0) return -1;

    unsigned int count = 0;
    InnerTubeClientType client = s_oauth_session.logged_in ? IT_CLIENT_TV : IT_CLIENT_WEB;
    InnerTubeStatus st = innertube_search(&s_oauth_session, client, query,
                                          i18n_get_hl(), region_code, videos, capacity, &count);
    if ((st != IT_OK || count == 0) && client == IT_CLIENT_TV) {
        st = innertube_search(&s_oauth_session, IT_CLIENT_WEB, query,
                              i18n_get_hl(), region_code, videos, capacity, &count);
    }
    return (count > 0) ? (int)count : -1;
}

int youtube_search_shorts(const char *query, YoutubeVideo *videos, unsigned int capacity)
{
    if (!query || !query[0] || !videos || capacity == 0) return -1;

    unsigned int count = 0;
    InnerTubeStatus st = innertube_search_shorts(&s_oauth_session, query,
                                                 i18n_get_hl(), region_code,
                                                 videos, capacity, &count);
    return (st == IT_OK && count > 0) ? (int)count : 0;
}

int youtube_parse_suggestions(const char *json, char suggestions[][64], unsigned int max_count)
{
    if (!json) return 0;
    /* Soporta formato Google Suggest: ["query", ["sug1", "sug2", ...]] y array simple ["sug1", ...] */
    const char *p = strchr(json, '[');
    if (!p) return 0;
    p++;
    const char *inner_arr = strchr(p, '[');
    if (inner_arr) {
        p = inner_arr + 1;
    }

    unsigned int count = 0;
    while (*p && *p != ']' && count < max_count) {
        while (*p && (*p == ' ' || *p == ',' || *p == '\r' || *p == '\n' || *p == '\t')) p++;
        if (*p == '"') {
            p++;
            char item[64];
            unsigned int len = 0;
            while (*p && *p != '"' && len + 1 < sizeof(item)) {
                if (*p == '\\' && *(p + 1)) {
                    p++;
                }
                item[len++] = *p++;
            }
            item[len] = 0;
            if (*p == '"') p++;
            if (len > 0) {
                strncpy(suggestions[count], item, sizeof(suggestions[0]) - 1);
                suggestions[count][sizeof(suggestions[0]) - 1] = 0;
                count++;
            }
        } else {
            p++;
        }
    }
    return (int)count;
}

int youtube_suggestions(const char *query, char suggestions[][64], unsigned int max_count)
{
    char url[512];
    char encoded_query[256];
    char response[4096];
    int written;
    int result;

    if (!query || !query[0]) return 0;

    if (encode_query(query, encoded_query, sizeof(encoded_query)) < 0) {
        return -1;
    }

    /* Endpoint oficial de autocompletado de Google/YouTube */
    written = snprintf(url, sizeof(url),
                       "http://suggestqueries.google.com/complete/search?client=firefox&ds=yt&hl=%s&q=%s",
                       i18n_get_hl(), encoded_query);
    if (written < 0 || written >= (int)sizeof(url)) return -1;

    result = http_get(url, response, sizeof(response));
    if (result <= 0) return 0;

    return youtube_parse_suggestions(response, suggestions, max_count);
}

int youtube_select_stream(const char *json, char *url, unsigned int size,
                          unsigned int *quality)
{
    const char *cursor;
    const char *best_url = NULL;
    unsigned int best_quality = 0;
    size_t length;

    if (!json || !url || size == 0) return -1;
    cursor = strstr(json, "\"videoStreams\":[");
    if (!cursor) return -1;
    while ((cursor = strstr(cursor, "\"url\":\"")) != NULL) {
        const char *end = strchr(cursor, '}');
        const char *height;
        unsigned int candidate_quality = 0;
        if (!end) break;
        if (strstr(cursor, "\"videoOnly\":false") &&
            (height = strstr(cursor, "\"height\":")) != NULL &&
            height < end) {
            sscanf(height + 9, "%u", &candidate_quality);
            if (candidate_quality <= max_quality &&
                candidate_quality >= best_quality) {
                best_url = cursor + 7;
                best_quality = candidate_quality;
            }
        }
        cursor = end + 1;
    }
    if (!best_url) return -1;
    length = 0;
    while (best_url[length] && best_url[length] != '"' &&
           length + 1 < size) {
        url[length] = best_url[length];
        ++length;
    }
    if (best_url[length] != '"') return -1;
    url[length] = 0;
    if (quality) *quality = best_quality;
    return (int)length;
}

int youtube_get_stream_urls(const char *video_id,
                            char *video_url, unsigned int video_size,
                            char *audio_url, unsigned int audio_size)
{
    if (!video_id || !video_url || video_size == 0) return -1;
    video_url[0] = '\0';
    if (audio_url && audio_size > 0) audio_url[0] = '\0';

    unsigned int q = max_quality > 0 ? max_quality : 720;
    http_set_preferred_quality(q);
    http_set_preferred_fps(youtube_preferred_fps());
    if (innertube_extract_direct_stream(&s_oauth_session, video_id, q,
                                        i18n_get_hl(), region_code,
                                        video_url, (size_t)video_size,
                                        audio_url, (size_t)audio_size) == IT_OK &&
        video_url[0] != '\0') {
        if (audio_url && audio_url[0] != '\0') {
            vt_log(VT_LOG_INFO, "[YouTube] Modo Directo: Stream DASH (Video+Audio) obtenido directo de YouTube");
        } else {
            vt_log(VT_LOG_INFO, "[YouTube] Modo Directo: Stream MP4/HLS obtenido directo de YouTube");
        }
        return 0;
    }

    vt_log(VT_LOG_ERROR, "[YouTube] No se pudo obtener el stream directo de YouTube para %s", video_id);
    return -1;
}

int youtube_get_direct_stream_url(const char *video_id, char *url, unsigned int size)
{
    return youtube_get_stream_urls(video_id, url, size, NULL, 0);
}

int youtube_get_stream_url(const char *video_id, char *url, unsigned int size)
{
    return youtube_get_stream_urls(video_id, url, size, NULL, 0);
}

int youtube_parse_videos(const char *json, YoutubeVideo *videos,
                         unsigned int capacity)
{
    const char *cursor = json;
    unsigned int count = 0;

    while (count < capacity) {
        const char *item = strstr(cursor, "\"url\":\"/watch?v=");
        const char *video_id;
        if (!item) break;
        video_id = strstr(item, "?v=");
        if (!video_id) break;
        video_id += 3;
        sscanf(video_id, "%31[^\"]", videos[count].id);
        if (json_field(item, "title", videos[count].title,
                       sizeof(videos[count].title)) < 0) break;
        if (json_field(item, "thumbnail", videos[count].thumbnail,
                       sizeof(videos[count].thumbnail)) < 0) {
            videos[count].thumbnail[0] = 0;
        }
        if (json_field(item, "uploaderName", videos[count].channel,
                       sizeof(videos[count].channel)) < 0) {
            videos[count].channel[0] = 0;
        }
        unsigned long dur = json_number(item, "duration");
        if (dur == 0) dur = json_number(item, "lengthSeconds");
        videos[count].duration = (unsigned int)dur;
        videos[count].views = json_number(item, "views");
        videos[count].is_live = json_live_value(item);
        if (videos[count].is_live) {
            videos[count].duration = 0;
        }
        ++count;
        cursor = item + 1;
    }
    return (int)count;
}

int youtube_home(YoutubeVideo *videos, unsigned int capacity)
{
    unsigned int count = 0;
    InnerTubeClientType client = s_oauth_session.logged_in ? IT_CLIENT_TV : IT_CLIENT_WEB;
    InnerTubeStatus st = innertube_browse(&s_oauth_session, client,
                                          INNERTUBE_BROWSE_HOME,
                                          i18n_get_hl(), region_code,
                                          videos, capacity, &count);
    if (st == IT_OK && count > 0) {
        return (int)count;
    }

    /* Signed out there is no personal home feed: show what is popular in the
     * region, which is what the trending request fetches. */
    st = innertube_browse(&s_oauth_session, IT_CLIENT_WEB,
                          INNERTUBE_BROWSE_TRENDING,
                          i18n_get_hl(), region_code,
                          videos, capacity, &count);
    return (st == IT_OK && count > 0) ? (int)count : -1;
}

int youtube_more_home(YoutubeVideo *videos, unsigned int capacity)
{
    unsigned int count = 0;
    InnerTubeStatus st = innertube_fetch_more_home(&s_oauth_session,
                                                   i18n_get_hl(), region_code,
                                                   videos, capacity, &count);
    return (st == IT_OK && count > 0) ? (int)count : -1;
}

int youtube_shorts(YoutubeVideo *videos, unsigned int capacity)
{
    unsigned int count = 0;
    InnerTubeStatus st = innertube_browse(&s_oauth_session, IT_CLIENT_WEB,
                                          INNERTUBE_BROWSE_SHORTS,
                                          i18n_get_hl(), region_code,
                                          videos, capacity, &count);
    return (st == IT_OK && count > 0) ? (int)count : -1;
}

int youtube_more_shorts(YoutubeVideo *videos, unsigned int capacity)
{
    unsigned int count = 0;
    InnerTubeStatus st = innertube_fetch_more_shorts(&s_oauth_session,
                                                     i18n_get_hl(), region_code,
                                                     videos, capacity, &count);
    return (st == IT_OK && count > 0) ? (int)count : -1;
}

int youtube_trending(YoutubeVideo *videos, unsigned int capacity)
{
    unsigned int count = 0;

    InnerTubeStatus st = innertube_browse(&s_oauth_session, IT_CLIENT_WEB,
                                          INNERTUBE_BROWSE_TRENDING,
                                          i18n_get_hl(), region_code,
                                          videos, capacity, &count);
    if (st == IT_OK && count > 0) {
        vt_log(VT_LOG_INFO, "[YouTube] InnerTube Tendencias cargadas (%u videos)", count);
        return (int)count;
    }

    return -1;
}

int youtube_subscribed_channels(YoutubeVideo *items, unsigned int capacity)
{
    unsigned int count = 0;
    InnerTubeStatus st = IT_OK;
    if (s_oauth_session.logged_in) {
        unsigned int time = account_subs_request_time();
        st = innertube_subscribed_channels(&s_oauth_session, i18n_get_hl(), region_code,
                                           items, capacity, &count);
        if (st == IT_OK && count < capacity) account_subs_update(items, count, time);
    }
    /* and those subscribed to on this console only */
    for (unsigned int i = 0; i < s_sub_count && count < capacity; ++i) {
        unsigned int k = 0;
        while (k < count && strcasecmp(items[k].title, s_sub_channels[i]) != 0) ++k;
        if (k < count) continue;
        YoutubeVideo *item = &items[count++];
        memset(item, 0, sizeof(*item));
        item->is_channel = YT_ITEM_CHANNEL;
        snprintf(item->title, sizeof(item->title), "%s", s_sub_channels[i]);
    }
    return (st == IT_OK || count > 0) ? (int)count : -1;
}

static void add_own_playlist(YoutubeVideo *item, const char *id, const char *title)
{
    memset(item, 0, sizeof(*item));
    item->is_channel = YT_ITEM_PLAYLIST;
    snprintf(item->id, sizeof(item->id), "%s", id);
    snprintf(item->channel, sizeof(item->channel), "%s", id);
    snprintf(item->title, sizeof(item->title), "%s", title);
}

int youtube_playlists(YoutubeVideo *items, unsigned int count, unsigned int capacity,
                      char more[YOUTUBE_MORE_SIZE])
{
    if (!s_oauth_session.logged_in) return -1;
    unsigned int total = count;
    if (count == 0 && capacity >= 2) {
        /* every account has these two, and YouTube does not always list them */
        add_own_playlist(&items[total++], "WL", i18n_str(STR_WATCH_LATER));
        add_own_playlist(&items[total++], "LL", i18n_str(STR_LIKED_VIDEOS));
    }
    innertube_playlists(&s_oauth_session, i18n_get_hl(), region_code,
                        items, capacity, &total, more, YOUTUBE_MORE_SIZE);
    return (int)(total - count);
}

int youtube_playlist_videos(const char *playlist_id, YoutubeVideo *items,
                            unsigned int count, unsigned int capacity,
                            char more[YOUTUBE_MORE_SIZE])
{
    unsigned int total = count;
    InnerTubeStatus st = innertube_playlist_videos(&s_oauth_session, playlist_id,
                                                   i18n_get_hl(), region_code,
                                                   items, capacity, &total, more, YOUTUBE_MORE_SIZE);
    return st == IT_OK ? (int)(total - count) : -1;
}

/* Channels that fit next to the feed, for the state of the buttons. */
#define FEED_CHANNELS 1500

int youtube_subscriptions(YoutubeVideo *videos, unsigned int count, unsigned int capacity,
                          char more[YOUTUBE_MORE_SIZE])
{
    if (!videos || count >= capacity) return -1;
    unsigned int total_count = count;

    if (s_oauth_session.logged_in) {
        int first = more[0] == '\0';
        unsigned int channel_count = 0, time = account_subs_request_time();
        YoutubeVideo *channels = first ? malloc(FEED_CHANNELS * sizeof(*channels)) : NULL;
        InnerTubeStatus st = innertube_subscription_videos(&s_oauth_session, i18n_get_hl(), region_code,
                                                           videos, capacity, &total_count,
                                                           more, YOUTUBE_MORE_SIZE,
                                                           channels, FEED_CHANNELS, &channel_count);
        if (st == IT_OK && channels) account_subs_update(channels, channel_count, time);
        free(channels);
        return st == IT_OK ? (int)(total_count - count) : -1;
    }

    /* Not signed in: the latest videos of the channels kept on this console */
    for (unsigned int c = 0; c < s_sub_count && total_count < capacity; c++) {
        YoutubeVideo ch_vids[12];
        unsigned int ch_cnt = 0;
        if (innertube_search(&s_oauth_session, IT_CLIENT_WEB,
                             s_sub_channels[c], i18n_get_hl(), region_code,
                             ch_vids, 8, &ch_cnt) == IT_OK && ch_cnt > 0) {
            unsigned int added_for_channel = 0;
            for (unsigned int i = 0; i < ch_cnt && total_count < capacity && added_for_channel < 4; i++) {
                int dup = 0;
                for (unsigned int k = 0; k < total_count; k++) {
                    if (strcmp(videos[k].id, ch_vids[i].id) == 0) {
                        dup = 1;
                        break;
                    }
                }
                if (!dup) {
                    videos[total_count++] = ch_vids[i];
                    added_for_channel++;
                }
            }
        }
    }

    return (total_count > 0) ? (int)total_count : -1;
}

int youtube_get_comments(const char *video_id,
                         char *out_channel, unsigned int channel_sz,
                         char *out_avatar_url, unsigned int avatar_sz,
                         YoutubeComment *out_comments, unsigned int max_comments)
{
    if (!video_id || !video_id[0] || !out_comments || max_comments == 0) return 0;

    unsigned int count = 0;
    innertube_get_comments(&s_oauth_session, video_id, i18n_get_hl(), region_code,
                           out_channel, (size_t)channel_sz,
                           out_avatar_url, (size_t)avatar_sz,
                           out_comments, max_comments, &count);

    return (int)count;
}

void youtube_get_last_video_channel(YoutubeChannelBrief *out)
{
    innertube_get_last_video_channel(out);
}

void youtube_get_last_counts(YoutubeCounts *out)
{
    innertube_get_last_counts(out);
}

int youtube_get_channel_page(const char *channel_id, const char *channel_name,
                             YoutubeChannelPage *out_page)
{
    if (!out_page) return -1;
    InnerTubeStatus st = innertube_fetch_channel(&s_oauth_session, channel_id, channel_name,
                                                 i18n_get_hl(), region_code, out_page);
    return (st == IT_OK) ? 0 : -1;
}

void youtube_mark_video_watched(const char *video_id)
{
    innertube_mark_video_watched(video_id);
}

int youtube_is_video_watched(const char *video_id)
{
    return innertube_is_video_watched(video_id);
}

void youtube_report_watch(const char *video_id)
{
    innertube_report_watch(&s_oauth_session, video_id, i18n_get_hl(), region_code);
}

/* Thumbnails are kept on the memory card so lists don't fetch them again.
 * Titles and lists are not cached; they are always requested fresh. */
#define THUMB_DIR "ux0:data/VitaTube/thumbs"
#define THUMB_MAX_AGE (7 * 24 * 60 * 60)  /* creators do change thumbnails */
#define THUMB_TMP_MAX_AGE (60 * 60)       /* left over from a crash */
#define THUMB_MAX_FILES 1500              /* roughly 25 MB */

static int is_image(const unsigned char *b, int bytes)
{
    if (bytes < 64) return 0;
    return (b[0] == 0xFF && b[1] == 0xD8) ||
           (b[0] == 0x89 && b[1] == 0x50 && b[2] == 0x4E && b[3] == 0x47);
}

/* Returns 0 if the id is not safe to use as a file name. */
static int thumb_path(const char *id, char *path, size_t size)
{
    for (const char *c = id; *c; ++c) {
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
              (*c >= '0' && *c <= '9') || *c == '-' || *c == '_')) return 0;
    }
    return snprintf(path, size, THUMB_DIR "/%s", id) < (int)size;
}

static int thumb_cache_read(const char *path, void *buffer, unsigned int size)
{
    FILE *file = fopen(path, "rb");
    if (!file) return -1;
    size_t bytes = fread(buffer, 1, size, file);
    int complete = fgetc(file) == EOF && !ferror(file);
    fclose(file);
    if (!complete || !is_image(buffer, (int)bytes)) return -1;
    return (int)bytes;
}

static void thumb_cache_write(const char *path, const void *buffer, int bytes)
{
    char temp[192];
    /* several loader threads may fetch the same video at once */
    snprintf(temp, sizeof(temp), "%s.%x.tmp", path, (unsigned)sceKernelGetThreadId());
    FILE *file = fopen(temp, "wb");
    if (!file) return;
    int ok = fwrite(buffer, 1, (size_t)bytes, file) == (size_t)bytes;
    ok = (fclose(file) == 0) && ok;
    if (ok) {
        remove(path);
        ok = rename(temp, path) == 0;
    }
    if (!ok) remove(temp);
}

static int s_prune_thread = -1;
static volatile int s_prune_cancel;

/* Removes expired files, and everything if the folder still grew too large.
 * The dates come with the directory listing: asking for each file by its name
 * makes the console search the folder every time, half a minute for 800 files. */
static int thumb_cache_prune(SceSize args, void *arg)
{
    (void)args;
    (void)arg;
    time_t now = time(NULL);
    unsigned int kept = 0, removed = 0;

    for (int pass = 0; pass < 2 && !s_prune_cancel; ++pass) {
        DIR *dir = opendir(THUMB_DIR);
        if (!dir) return 0;
        int remove_all = pass == 1;
        struct dirent *entry;
        while (!s_prune_cancel && (entry = readdir(dir)) != NULL) {
            char path[192];
            time_t modified;
            if (entry->d_name[0] == '.') continue;
            if (snprintf(path, sizeof(path), THUMB_DIR "/%s", entry->d_name) >= (int)sizeof(path)) continue;
            time_t age = sceRtcGetTime_t(&entry->d_stat.st_mtime, &modified) >= 0 ? now - modified : 0;
            /* a fresh .tmp may be a thumbnail that is being saved right now */
            int expired = strstr(entry->d_name, ".tmp") ? age > THUMB_TMP_MAX_AGE
                                                        : remove_all || age > THUMB_MAX_AGE;
            if (expired) {
                if (remove(path) == 0) ++removed;
            } else {
                ++kept;
            }
        }
        closedir(dir);
        if (kept <= THUMB_MAX_FILES) break;
        kept = 0;
    }
    vt_log(VT_LOG_INFO, "[Thumbs] Cache: %u kept, %u removed%s", kept, removed,
           s_prune_cancel ? " (stopped early)" : "");
    return 0;
}

/* In the background and behind everything else: nothing waits for it. */
static void thumb_cache_start_prune(void)
{
    mkdir("ux0:data/VitaTube", 0777);
    mkdir(THUMB_DIR, 0777);
    s_prune_cancel = 0;
    s_prune_thread = sceKernelCreateThread("VitaTubeThumbPrune", thumb_cache_prune,
                                           0x10000110, 32 * 1024, 0, 0, NULL);
    if (s_prune_thread >= 0) sceKernelStartThread(s_prune_thread, 0, NULL);
}

static void thumb_cache_stop_prune(void)
{
    if (s_prune_thread < 0) return;
    s_prune_cancel = 1;
    sceKernelWaitThreadEnd(s_prune_thread, NULL, NULL);
    sceKernelDeleteThread(s_prune_thread);
    s_prune_thread = -1;
}

static int fetch_thumbnail(const YoutubeVideo *video, void *buffer,
                           unsigned int size)
{
    char url[128];

    if (!video || !video->id[0] || !buffer || size < 16) return -1;

    /* Canales en resultados de busqueda: descargar avatar directamente desde thumbnail URL */
    if (video->is_channel == YT_ITEM_PLAYLIST && video->thumbnail[0] == '\0') return -1;
    if (video->is_channel && video->thumbnail[0] != '\0') {
        int cbytes = http_get_binary(video->thumbnail, buffer, size);
        const unsigned char *cb = (const unsigned char *)buffer;
        if (cbytes >= 64 &&
            ((cb[0] == 0xFF && cb[1] == 0xD8) ||
             (cb[0] == 0x89 && cb[1] == 0x50 && cb[2] == 0x4E && cb[3] == 0x47))) {
            return cbytes;
        }
        return -1;
    }

    /* Usar mqdefault.jpg (320x180, ~8 KB, 16:9 sin barras negras) para carga ultrarrapida y minimo consumo de VRAM */
    if (snprintf(url, sizeof(url),
                 "https://i.ytimg.com/vi/%s/mqdefault.jpg", video->id) < 0) {
        return -1;
    }
    int bytes = http_get_binary(url, buffer, size);
    const unsigned char *b = (const unsigned char *)buffer;
    if (bytes < 64 || b[0] != 0xFF || b[1] != 0xD8) {
        if (snprintf(url, sizeof(url),
                     "https://i.ytimg.com/vi/%s/hqdefault.jpg", video->id) >= 0) {
            bytes = http_get_binary(url, buffer, size);
        }
    }
    if (bytes < 64 || b[0] != 0xFF || b[1] != 0xD8) {
        return -1;
    }
    return bytes;
}

int youtube_download_thumbnail(const YoutubeVideo *video, void *buffer,
                               unsigned int size)
{
    char path[160];

    if (!video || !video->id[0] || !buffer || size < 64) return -1;
    int cacheable = thumb_path(video->id, path, sizeof(path));
    if (cacheable) {
        int bytes = thumb_cache_read(path, buffer, size);
        if (bytes > 0) return bytes;
    }
    int bytes = fetch_thumbnail(video, buffer, size);
    /* a full buffer means the image was probably cut off */
    if (cacheable && bytes > 0 && (unsigned int)bytes < size) {
        thumb_cache_write(path, buffer, bytes);
    }
    return bytes;
}

static unsigned int preferred_fps = 30;

unsigned int youtube_max_quality(void)
{
    return max_quality;
}

void youtube_set_max_quality(unsigned int quality)
{
    if (quality == 144 || quality == 240 || quality == 360 ||
        quality == 480 || quality == 720) {
        max_quality = quality;
        http_set_preferred_quality(quality);
    }
}

unsigned int youtube_preferred_fps(void)
{
    return preferred_fps;
}

void youtube_set_preferred_fps(unsigned int fps)
{
    preferred_fps = (fps >= 45) ? 60 : 30;
    http_set_preferred_fps(preferred_fps);
}

const char *youtube_quality_label(void)
{
    if (max_quality == 144) return "144p";
    if (max_quality == 240) return "240p";
    if (max_quality == 360) return "360p";
    if (max_quality == 480) return "480p";
    if (preferred_fps >= 60) return "720p 60fps";
    return "720p";
}

void youtube_cycle_quality(void)
{
    if (max_quality == 720 && preferred_fps >= 60) {
        preferred_fps = 30;
    } else if (max_quality == 720) {
        max_quality = 480;
        preferred_fps = 30;
    } else if (max_quality == 480) {
        max_quality = 360;
        preferred_fps = 30;
    } else if (max_quality == 360) {
        max_quality = 240;
        preferred_fps = 30;
    } else if (max_quality == 240) {
        max_quality = 144;
        preferred_fps = 30;
    } else {
        max_quality = 720;
        preferred_fps = 60;
    }
    http_set_preferred_quality(max_quality);
    http_set_preferred_fps(preferred_fps);
}

int youtube_autoplay(void)
{
    return autoplay_enabled;
}

void youtube_toggle_autoplay(void)
{
    autoplay_enabled = !autoplay_enabled;
}

int youtube_rear_touch(void)
{
    return rear_touch_enabled;
}

void youtube_toggle_rear_touch(void)
{
    rear_touch_enabled = !rear_touch_enabled;
}

int youtube_clock_24h(void)
{
    return clock_24h < 0 ? i18n_clock_is_24h() : clock_24h;
}

void youtube_toggle_clock(void)
{
    clock_24h = !youtube_clock_24h();
}

int youtube_left_handed(void)
{
    return left_handed;
}

void youtube_toggle_left_handed(void)
{
    left_handed = !left_handed;
}

int youtube_left_keyboard(void)
{
    return left_keyboard;
}

void youtube_toggle_left_keyboard(void)
{
    left_keyboard = !left_keyboard;
}

unsigned int youtube_get_related(YoutubeVideo *out, unsigned int capacity)
{
    return innertube_get_last_related(out, capacity);
}

void youtube_save_config(void)
{
    mkdir("ux0:data/VitaTube", 0777);
    FILE *file = fopen("ux0:data/VitaTube/config.ini", "w");
    if (!file) return;

    if (region_auto) {
        fprintf(file, "region=auto\n");
    } else {
        fprintf(file, "region=%s\n", region_code);
    }
    fprintf(file, "max_quality=%u\n", max_quality);
    fprintf(file, "autoplay=%d\n", autoplay_enabled ? 1 : 0);
    fprintf(file, "rear_touch=%d\n", rear_touch_enabled);
    fprintf(file, "left_handed=%d\n", left_handed);
    fprintf(file, "left_keyboard=%d\n", left_keyboard);
    if (clock_24h >= 0) fprintf(file, "clock=%d\n", clock_24h ? 24 : 12);
    fprintf(file, "lang=%s\n", i18n_get_mode_code());
    fclose(file);
    vt_log(VT_LOG_INFO, "[Config] Guardado quality=%up autoplay=%d lang=%s",
           max_quality, autoplay_enabled, i18n_get_mode_code());
}

void youtube_clear_caption_tracks(void)
{
    innertube_clear_caption_tracks();
}

int youtube_get_caption_tracks(YoutubeCaptionTrack *out, int max_count)
{
    return innertube_get_caption_tracks(out, max_count);
}

int youtube_fetch_subtitles(const char *base_url,
                            YoutubeSubtitleCue *out_cues,
                            unsigned int max_cues)
{
    return innertube_fetch_subtitles(base_url, out_cues, max_cues);
}
