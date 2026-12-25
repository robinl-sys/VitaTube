#ifndef HISTORY_H
#define HISTORY_H

#include "youtube.h"

#define HISTORY_MAX 48

int history_init(void);
void history_shutdown(void);
int history_add(const YoutubeVideo *video);
unsigned int history_count(void);
const YoutubeVideo *history_get(unsigned int index);
void history_clear(void);

/* Where playback of a video was left, in seconds; 0 if unknown. Setting 0
 * forgets the video. */
unsigned int history_position_get(const char *video_id);
void history_position_set(const char *video_id, unsigned int seconds);

#endif
