#ifndef STREAM_RING_H
#define STREAM_RING_H

#include <stddef.h>
#include <stdint.h>

/* The video that is being streamed, in memory. One thread writes it from start
 * to end and one reads. Only what has been read is ever overwritten: a writer
 * that is too far ahead waits. What the reader is past stays for as long as
 * there is room, so that a short video can be played again. */

/* Reserves the memory, once. */
int stream_ring_init(void);
void stream_ring_shutdown(void);

/* Empties it for a new stream. Neither thread may be running. */
void stream_ring_reset(void);

/* Gives up and returns less than `length` once *stop is set. */
size_t stream_ring_write(const void *data, size_t length, volatile int *stop);

/* A reader is known by the number it got when it began; an older one gets
 * nothing any more. */
unsigned int stream_ring_reader(void);

/* The number of bytes read, 0 if there are none yet, or -1 if they are gone. */
int64_t stream_ring_read(unsigned int reader, uint64_t position, void *data, size_t length);

/* Prepares for a reader that begins at the start again. Returns 0 if the start
 * is not there any more. */
int stream_ring_rewind(void);

int stream_ring_holds(uint64_t position);
uint64_t stream_ring_written(void);

#endif
