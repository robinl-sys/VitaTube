#include "stream_ring.h"

#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>

#include <string.h>

#ifndef RING_SIZE
#define RING_SIZE (32U * 1024U * 1024U)
#endif

static SceUID s_block = -1;
static SceUID s_mutex = -1;
static uint8_t *s_memory;
static uint64_t s_written;          /* since the start of the stream */
static uint64_t s_read;
static unsigned int s_reader = 1;

static void lock(void)
{
    sceKernelLockMutex(s_mutex, 1, NULL);
}

static void unlock(void)
{
    sceKernelUnlockMutex(s_mutex, 1);
}

static uint64_t oldest(void)
{
    return s_written > RING_SIZE ? s_written - RING_SIZE : 0;
}

int stream_ring_init(void)
{
    void *base = NULL;
    if (s_memory) return 0;
    if (s_mutex < 0) s_mutex = sceKernelCreateMutex("VitaTubeRing", 0, 0, NULL);
    if (s_mutex < 0) return -1;
    if (s_block < 0) {
        s_block = sceKernelAllocMemBlock("VitaTubeRing", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, RING_SIZE, NULL);
    }
    if (s_block < 0 || sceKernelGetMemBlockBase(s_block, &base) < 0) return -1;
    s_memory = base;
    return 0;
}

void stream_ring_shutdown(void)
{
    s_memory = NULL;
    if (s_block >= 0) sceKernelFreeMemBlock(s_block);
    if (s_mutex >= 0) sceKernelDeleteMutex(s_mutex);
    s_block = s_mutex = -1;
}

void stream_ring_reset(void)
{
    if (!s_memory) return;
    lock();
    s_written = s_read = 0;
    ++s_reader;
    unlock();
}

size_t stream_ring_write(const void *data, size_t length, volatile int *stop)
{
    size_t done = 0;
    if (!s_memory) return 0;
    while (done < length && !(stop && *stop)) {
        lock();
        /* in pieces, so that the reader does not have to wait for long */
        size_t at = (size_t)(s_written % RING_SIZE);
        size_t room = RING_SIZE - (size_t)(s_written - s_read);
        size_t n = length - done;
        if (n > 64 * 1024) n = 64 * 1024;
        if (n > room) n = room;
        if (n > RING_SIZE - at) n = RING_SIZE - at;
        memcpy(s_memory + at, (const uint8_t *)data + done, n);
        s_written += n;
        unlock();
        done += n;
        if (n == 0) sceKernelDelayThread(20 * 1000);
    }
    return done;
}

unsigned int stream_ring_reader(void)
{
    return s_reader;
}

int64_t stream_ring_read(unsigned int reader, uint64_t position, void *data, size_t length)
{
    int64_t result = -1;
    if (!s_memory) return -1;
    lock();
    if (reader == s_reader && position >= oldest() && position <= s_written) {
        size_t at = (size_t)(position % RING_SIZE);
        if (length > s_written - position) length = (size_t)(s_written - position);
        if (length > RING_SIZE - at) length = RING_SIZE - at;
        memcpy(data, s_memory + at, length);
        s_read = position + length;
        result = (int64_t)length;
    }
    unlock();
    return result;
}

int stream_ring_rewind(void)
{
    int possible;
    if (!s_memory) return 0;
    lock();
    possible = oldest() == 0;
    if (possible) {
        s_read = 0;
        ++s_reader;
    }
    unlock();
    return possible;
}

int stream_ring_holds(uint64_t position)
{
    int holds;
    if (!s_memory) return 0;
    lock();
    holds = position >= oldest() && position <= s_written;
    unlock();
    return holds;
}

uint64_t stream_ring_written(void)
{
    uint64_t written;
    if (!s_memory) return 0;
    lock();
    written = s_written;
    unlock();
    return written;
}
