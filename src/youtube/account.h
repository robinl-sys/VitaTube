#ifndef VITATUBE_ACCOUNT_H
#define VITATUBE_ACCOUNT_H

#include "youtube.h"

/* What belongs to the signed-in YouTube account: subscriptions, likes, name and
 * picture. Requests run in the background; changes are shown at once and taken
 * back if YouTube does not accept them. */

/* The channels the signed-in account is subscribed to. The list comes along
 * with every load of the subscriptions feed and is kept on the memory card, so
 * that buttons show the right state from the start. */

void account_init(void);
/* After signing in or out: another account has other subscriptions. */
void account_forget(void);

/* Looks for the ID, or for the name if the ID is not known. */
int account_subs_contains(const char *channel_id, const char *name);
/* ID of a subscribed channel by its name, "" if there is none. */
void account_subs_find_id(const char *name, char out[25]);

/* When a list is requested, and when it has arrived from YouTube. */
unsigned int account_subs_request_time(void);
void account_subs_update(const YoutubeVideo *channels, unsigned int count,
                         unsigned int requested_at);

/* Subscribe or unsubscribe. Shown at once, sent in the background, and taken
 * back if YouTube does not accept it. Returns 0 if it could not be started. */
int account_subs_change(const char *channel_id, const char *name, int subscribe);

/* 1 liked, -1 disliked, 0 neither (or not known yet). */
int account_rating(const char *video_id);
/* Asks YouTube for the rating of the video being watched. */
void account_want_rating(const char *video_id);
void account_rate(const char *video_id, int rating);

/* Name of the account, "" if not known. */
void account_name(char *out, unsigned int size);
#define ACCOUNT_PICTURE_SIZE 65536
/* The picture as JPEG: its bytes if there is a new one since the last call, 0 if
 * there is none any more, -1 if nothing has changed. */
int account_take_picture(void *buffer);

/* Fetches channel list, name and picture, once per start and account. */
void account_refresh_once(void);

/* Counts up with every change of subscriptions or ratings. */
unsigned int account_version(void);
/* Whether a change was turned down since the last call. */
#define ACCOUNT_FAILED_SUBSCRIPTION 1
#define ACCOUNT_FAILED_RATING 2
int account_take_failure(void);

void account_shutdown(void);

#endif
