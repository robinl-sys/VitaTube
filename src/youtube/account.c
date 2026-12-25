#include "account.h"
#include "../innertube/innertube.h"
#include "../network/http.h"
#include "log.h"
#include "i18n.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#define SUBS_PATH "ux0:data/VitaTube/account_channels.txt"
#define PROFILE_PATH "ux0:data/VitaTube/account_profile.txt"
#define PICTURE_PATH "ux0:data/VitaTube/account_picture.jpg"
#define MAX_ACCOUNT_SUBS 1500
#define MAX_RATINGS 64
/* so that swiping through Shorts does not ask for every one of them */
#define RATING_DELAY_US 1500000ULL
#define MAX_CHANGES 32
/* YouTube can take a moment to include a change in the list it sends. */
#define CHANGE_SETTLE_SECONDS 60

typedef struct {
    char id[25];
    char name[71];
} Channel;

typedef struct {
    Channel channel;
    int subscribe;
    int pending;            /* still to be sent */
    unsigned int time;      /* of the answer, or of the request before it */
} Change;

typedef struct {
    char id[16];
    int rating;             /* what is shown */
    int confirmed;          /* what YouTube has */
    int known;              /* YouTube was asked or told */
    int pending;            /* still to be sent */
    unsigned int time;      /* of the last change made here */
    unsigned int used;
} Rating;

static Rating s_ratings[MAX_RATINGS];
static unsigned int s_rating_count, s_rating_use;
static char s_rating_wanted[16];
static unsigned long long s_rating_wanted_at;

static char s_name[96];
static char s_picture_url[256];
static unsigned char s_picture[ACCOUNT_PICTURE_SIZE];
static int s_picture_bytes, s_picture_changed;

static Channel s_channels[MAX_ACCOUNT_SUBS];
static unsigned int s_channel_count;
static Change s_changes[MAX_CHANGES];
static unsigned int s_change_count;
static volatile unsigned int s_version;
static volatile int s_failed;
static volatile int s_refresh_wanted, s_started;
static volatile unsigned int s_account;     /* counts sign-ins and sign-outs */
static volatile int s_stop;
static SceUID s_mutex = -1, s_thread = -1;

static void lock(void)
{
    if (s_mutex >= 0) sceKernelLockMutex(s_mutex, 1, NULL);
}

static void unlock(void)
{
    if (s_mutex >= 0) sceKernelUnlockMutex(s_mutex, 1);
}

unsigned int account_subs_request_time(void)
{
    return (unsigned int)(sceKernelGetProcessTimeWide() / 1000000ULL) + 1;
}

static int find(const char *id, const char *name)
{
    int by_id = id && id[0];
    if (!by_id && (!name || !name[0])) return -1;
    for (unsigned int i = 0; i < s_channel_count; ++i) {
        if (by_id ? strcmp(s_channels[i].id, id) == 0
                  : strncasecmp(s_channels[i].name, name, sizeof(s_channels[i].name) - 1) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void set(const Channel *channel, int subscribed)
{
    int at = find(channel->id, NULL);
    if (subscribed && at < 0 && s_channel_count < MAX_ACCOUNT_SUBS) {
        s_channels[s_channel_count++] = *channel;
    } else if (!subscribed && at >= 0) {
        s_channels[at] = s_channels[--s_channel_count];
    }
}

static void save(void)
{
    mkdir("ux0:data/VitaTube", 0777);
    FILE *file = fopen(SUBS_PATH, "w");
    if (!file) return;
    for (unsigned int i = 0; i < s_channel_count; ++i) {
        fprintf(file, "%s %s\n", s_channels[i].id, s_channels[i].name);
    }
    fclose(file);
}

static void load_profile(void)
{
    s_name[0] = s_picture_url[0] = '\0';
    s_picture_bytes = 0;
    FILE *file = fopen(PROFILE_PATH, "r");
    if (!file) return;
    if (fgets(s_name, sizeof(s_name), file)) s_name[strcspn(s_name, "\r\n")] = '\0';
    if (fgets(s_picture_url, sizeof(s_picture_url), file)) {
        s_picture_url[strcspn(s_picture_url, "\r\n")] = '\0';
    }
    fclose(file);
    file = fopen(PICTURE_PATH, "rb");
    if (!file) return;
    s_picture_bytes = (int)fread(s_picture, 1, sizeof(s_picture), file);
    s_picture_changed = 1;
    fclose(file);
}

void account_init(void)
{
    load_profile();
    if (s_mutex < 0) s_mutex = sceKernelCreateMutex("VitaTubeSubsMutex", 0, 0, NULL);
    s_channel_count = 0;
    FILE *file = fopen(SUBS_PATH, "r");
    if (!file) return;
    char line[128];
    while (s_channel_count < MAX_ACCOUNT_SUBS && fgets(line, sizeof(line), file)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (strlen(line) < 26 || line[24] != ' ') continue;
        line[24] = '\0';
        Channel *channel = &s_channels[s_channel_count++];
        snprintf(channel->id, sizeof(channel->id), "%s", line);
        snprintf(channel->name, sizeof(channel->name), "%.70s", line + 25);
    }
    fclose(file);
}

void account_forget(void)
{
    lock();
    ++s_account;
    s_channel_count = 0;
    s_change_count = 0;
    s_refresh_wanted = s_started = 0;
    s_failed = 0;
    s_rating_count = 0;
    s_rating_wanted[0] = '\0';
    s_name[0] = s_picture_url[0] = '\0';
    s_picture_bytes = 0;
    s_picture_changed = 1;
    ++s_version;
    remove(SUBS_PATH);
    remove(PROFILE_PATH);
    remove(PICTURE_PATH);
    unlock();
}

int account_subs_contains(const char *channel_id, const char *name)
{
    lock();
    int found = find(channel_id, name) >= 0;
    unlock();
    return found;
}

void account_subs_find_id(const char *name, char out[25])
{
    lock();
    int at = find(NULL, name);
    snprintf(out, 25, "%s", at >= 0 ? s_channels[at].id : "");
    unlock();
}

void account_subs_update(const YoutubeVideo *channels, unsigned int count,
                         unsigned int requested_at)
{
    if (count == 0) return;   /* more likely an answer not understood */
    lock();
    s_channel_count = 0;
    for (unsigned int i = 0; i < count && s_channel_count < MAX_ACCOUNT_SUBS; ++i) {
        if (strlen(channels[i].id) != 24) continue;
        Channel *channel = &s_channels[s_channel_count++];
        snprintf(channel->id, sizeof(channel->id), "%.24s", channels[i].id);
        snprintf(channel->name, sizeof(channel->name), "%.70s", channels[i].title);
    }
    /* what was just changed here may not be in there yet */
    for (unsigned int i = 0; i < s_change_count; ++i) {
        const Change *change = &s_changes[i];
        if (change->pending || requested_at < change->time + CHANGE_SETTLE_SECONDS) {
            set(&change->channel, change->subscribe);
        }
    }
    ++s_version;
    save();
    unlock();
}

static void refresh(void)
{
    AuthSession *session = youtube_auth_session();
    YoutubeVideo *channels = malloc(MAX_ACCOUNT_SUBS * sizeof(*channels));
    if (!channels) return;
    unsigned int count = 0, account = s_account, time = account_subs_request_time();
    if (innertube_subscribed_channels(session, i18n_get_hl(), youtube_region(),
                                      channels, MAX_ACCOUNT_SUBS, &count) == IT_OK &&
        account == s_account) {
        account_subs_update(channels, count, time);
    }
    free(channels);
}

static void refresh_profile(void)
{
    char name[sizeof(s_name)], url[sizeof(s_picture_url)];
    unsigned int account = s_account;
    if (innertube_account_profile(youtube_auth_session(), i18n_get_hl(), youtube_region(),
                                  name, sizeof(name), url, sizeof(url)) != IT_OK) return;

    lock();
    int have_picture = s_picture_bytes > 0 && strcmp(url, s_picture_url) == 0;
    unlock();
    unsigned char *picture = NULL;
    int bytes = 0;
    if (!have_picture && url[0] && (picture = malloc(ACCOUNT_PICTURE_SIZE)) != NULL) {
        bytes = http_get_binary(url, picture, ACCOUNT_PICTURE_SIZE);
        /* a full buffer means that it was probably cut off */
        if (bytes < 64 || bytes >= ACCOUNT_PICTURE_SIZE) bytes = 0;
        vt_log(VT_LOG_INFO, "[Account] picture: %d bytes", bytes);
    }

    lock();
    if (account == s_account) {
        snprintf(s_name, sizeof(s_name), "%s", name);
        if (bytes > 0) {
            snprintf(s_picture_url, sizeof(s_picture_url), "%s", url);
            memcpy(s_picture, picture, (size_t)bytes);
            s_picture_bytes = bytes;
            s_picture_changed = 1;
            FILE *file = fopen(PICTURE_PATH, "wb");
            if (file) {
                fwrite(picture, 1, (size_t)bytes, file);
                fclose(file);
            }
        }
        FILE *file = fopen(PROFILE_PATH, "w");
        if (file) {
            fprintf(file, "%s\n%s\n", s_name, s_picture_url);
            fclose(file);
        }
    }
    unlock();
    free(picture);
}

void account_name(char *out, unsigned int size)
{
    lock();
    snprintf(out, size, "%s", s_name);
    unlock();
}

int account_take_picture(void *buffer)
{
    if (!s_picture_changed) return -1;
    lock();
    int bytes = s_picture_bytes;
    memcpy(buffer, s_picture, (size_t)bytes);
    s_picture_changed = 0;
    unlock();
    return bytes;
}

/* The entry of a video, a new one if need be; NULL if all are being sent. */
static Rating *rating_entry(const char *video_id)
{
    Rating *entry = NULL;
    for (unsigned int i = 0; i < s_rating_count; ++i) {
        if (strcmp(s_ratings[i].id, video_id) == 0) {
            s_ratings[i].used = ++s_rating_use;
            return &s_ratings[i];
        }
        if (!s_ratings[i].pending && (!entry || s_ratings[i].used < entry->used)) {
            entry = &s_ratings[i];
        }
    }
    if (s_rating_count < MAX_RATINGS) entry = &s_ratings[s_rating_count++];
    if (!entry) return NULL;
    memset(entry, 0, sizeof(*entry));
    snprintf(entry->id, sizeof(entry->id), "%s", video_id);
    entry->used = ++s_rating_use;
    return entry;
}

int account_rating(const char *video_id)
{
    int rating = 0;
    lock();
    for (unsigned int i = 0; i < s_rating_count; ++i) {
        if (strcmp(s_ratings[i].id, video_id) == 0) rating = s_ratings[i].rating;
    }
    unlock();
    return rating;
}

static int start_worker(void);

void account_want_rating(const char *video_id)
{
    if (strlen(video_id) != 11 || !start_worker()) return;
    lock();
    snprintf(s_rating_wanted, sizeof(s_rating_wanted), "%s", video_id);
    s_rating_wanted_at = sceKernelGetProcessTimeWide();
    unlock();
}

void account_rate(const char *video_id, int rating)
{
    lock();
    Rating *entry = strlen(video_id) == 11 ? rating_entry(video_id) : NULL;
    if (!entry || !start_worker()) {
        s_failed = ACCOUNT_FAILED_RATING;
    } else if (entry->rating != rating || !entry->known) {
        entry->rating = rating;
        entry->pending = 1;
        entry->time = account_subs_request_time();
    }
    ++s_version;
    unlock();
}

/* Sends one rating. Returns 0 if there is none to send. */
static int send_rating(void)
{
    char id[16] = "";
    int rating = 0;
    lock();
    unsigned int account = s_account;
    for (unsigned int i = 0; i < s_rating_count && !id[0]; ++i) {
        if (!s_ratings[i].pending) continue;
        snprintf(id, sizeof(id), "%s", s_ratings[i].id);
        rating = s_ratings[i].rating;
    }
    unlock();
    if (!id[0]) return 0;

    InnerTubeStatus status = innertube_rate_video(youtube_auth_session(), id, rating,
                                                  i18n_get_hl(), youtube_region());
    vt_log(status == IT_OK ? VT_LOG_INFO : VT_LOG_WARN, "[Account] rating %d for %s: %s",
           rating, id, status == IT_OK ? "done" : "failed");
    lock();
    if (account == s_account) {
        Rating *entry = rating_entry(id);
        if (entry && status == IT_OK) {
            entry->confirmed = rating;
            entry->known = 1;
        }
        /* pressed again in the meantime: the later wish is sent next */
        if (entry && entry->rating == rating) {
            entry->pending = 0;
            entry->time = account_subs_request_time();
            if (status != IT_OK) {
                entry->rating = entry->confirmed;
                s_failed = ACCOUNT_FAILED_RATING;
            }
        }
        ++s_version;
    }
    unlock();
    return 1;
}

static int fetch_rating(void)
{
    char id[16] = "";
    lock();
    unsigned int account = s_account, time = account_subs_request_time();
    if (s_rating_wanted[0] &&
        sceKernelGetProcessTimeWide() - s_rating_wanted_at >= RATING_DELAY_US) {
        snprintf(id, sizeof(id), "%s", s_rating_wanted);
        s_rating_wanted[0] = '\0';
    }
    unlock();
    if (!id[0]) return 0;

    int rating = 0;
    InnerTubeStatus status = innertube_video_rating(youtube_auth_session(), id,
                                                    i18n_get_hl(), youtube_region(), &rating);
    vt_log(VT_LOG_INFO, "[Account] rating of %s: %d (status %d)", id, rating, (int)status);
    lock();
    Rating *entry = status == IT_OK && account == s_account ? rating_entry(id) : NULL;
    /* what was just changed here may not be in the answer yet */
    if (entry && !entry->pending &&
        (!entry->time || time >= entry->time + CHANGE_SETTLE_SECONDS)) {
        entry->rating = entry->confirmed = rating;
        entry->known = 1;
        ++s_version;
    }
    unlock();
    return 1;
}

/* Sends what is to be changed, one after the other, and fetches the rest. */
static int worker(SceSize args, void *arg)
{
    (void)args;
    (void)arg;
    while (!s_stop) {
        Change job;
        int have = 0;
        unsigned int account;
        lock();
        account = s_account;
        for (unsigned int i = 0; i < s_change_count && !have; ++i) {
            if (s_changes[i].pending) {
                job = s_changes[i];
                have = 1;
            }
        }
        unlock();

        if (have) {
            InnerTubeStatus status = innertube_set_subscription(youtube_auth_session(),
                                                                job.channel.id, job.subscribe,
                                                                i18n_get_hl(), youtube_region());
            vt_log(status == IT_OK ? VT_LOG_INFO : VT_LOG_WARN, "[Subs] %s %s: %s",
                   job.subscribe ? "subscribe" : "unsubscribe", job.channel.id,
                   status == IT_OK ? "done" : "failed");
            lock();
            for (unsigned int i = 0; i < s_change_count && account == s_account; ++i) {
                Change *change = &s_changes[i];
                /* pressed again in the meantime: the later wish is sent next */
                if (strcmp(change->channel.id, job.channel.id) != 0 ||
                    change->subscribe != job.subscribe) continue;
                change->time = account_subs_request_time();
                change->pending = 0;
                if (status != IT_OK) {
                    set(&change->channel, !change->subscribe);
                    s_changes[i] = s_changes[--s_change_count];
                    s_failed = ACCOUNT_FAILED_SUBSCRIPTION;
                }
                ++s_version;
                save();
                break;
            }
            unlock();
        } else if (send_rating() || fetch_rating()) {
            continue;
        } else if (s_refresh_wanted) {
            s_refresh_wanted = 0;
            refresh_profile();
            refresh();
        } else {
            sceKernelDelayThread(100000);
        }
    }
    return 0;
}

static int start_worker(void)
{
    if (s_thread >= 0) return 1;
    s_stop = 0;
    s_thread = sceKernelCreateThread("VitaTubeAccount", worker, 0x10000100, 256 * 1024, 0, 0, NULL);
    if (s_thread >= 0 && sceKernelStartThread(s_thread, 0, NULL) < 0) {
        sceKernelDeleteThread(s_thread);
        s_thread = -1;
    }
    return s_thread >= 0;
}

int account_subs_change(const char *channel_id, const char *name, int subscribe)
{
    if (!channel_id || strlen(channel_id) != 24 || !start_worker()) return 0;
    lock();
    unsigned int i = 0;
    while (i < s_change_count && strcmp(s_changes[i].channel.id, channel_id) != 0) ++i;
    if (i == MAX_CHANGES) {
        /* full: give up the memory of one that is done */
        for (i = 0; i < MAX_CHANGES && s_changes[i].pending; ++i) {}
        if (i == MAX_CHANGES) {
            unlock();
            return 0;
        }
    } else if (i == s_change_count) {
        ++s_change_count;
    }
    Change *change = &s_changes[i];
    snprintf(change->channel.id, sizeof(change->channel.id), "%s", channel_id);
    snprintf(change->channel.name, sizeof(change->channel.name), "%.70s", name ? name : "");
    change->subscribe = subscribe;
    change->time = account_subs_request_time();
    change->pending = 1;
    set(&change->channel, subscribe);
    ++s_version;
    unlock();
    return 1;
}

void account_refresh_once(void)
{
    if (s_started) return;
    s_started = 1;
    if (start_worker()) s_refresh_wanted = 1;
}

unsigned int account_version(void)
{
    return s_version;
}

int account_take_failure(void)
{
    int failed = s_failed;
    s_failed = 0;
    return failed;
}

void account_shutdown(void)
{
    if (s_thread < 0) return;
    s_stop = 1;
    sceKernelWaitThreadEnd(s_thread, NULL, NULL);
    sceKernelDeleteThread(s_thread);
    s_thread = -1;
}
