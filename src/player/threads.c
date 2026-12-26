/* Where the threads of the player run.
 *
 * The Vita gives an app three cores. The screen is drawn on the first one, by
 * the main thread; downloads are kept to the third (http.c, video_player.c).
 * libmpv and FFmpeg start their threads with no such choice, so that they can
 * get in the way of either. The linker sends their calls through here
 * (--wrap in CMakeLists.txt). A lower number is a higher priority; the main
 * thread has 160 and downloads have 170 and more. */
#include <psp2/audioout.h>
#include <psp2/kernel/threadmgr.h>

#include <pthread.h>
#include <stdlib.h>

#define PLAYER_PRIORITY 154
#define SOUND_PRIORITY 138

int __real_pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*run)(void *), void *arg);
int __real_sceAudioOutOutput(int port, const void *data);
int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*run)(void *), void *arg);
int __wrap_sceAudioOutOutput(int port, const void *data);

typedef struct {
    void *(*run)(void *);
    void *arg;
} Start;

static void *run_in_place(void *data)
{
    const Start start = *(Start *)data;
    const SceUID self = sceKernelGetThreadId();
    free(data);
    sceKernelChangeThreadPriority(self, PLAYER_PRIORITY);
    sceKernelChangeThreadCpuAffinityMask(self, SCE_KERNEL_CPU_MASK_USER_1 | SCE_KERNEL_CPU_MASK_USER_2);
    return start.run(start.arg);
}

int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*run)(void *), void *arg)
{
    Start *start = malloc(sizeof(*start));
    int result;
    if (!start) return __real_pthread_create(thread, attr, run, arg);
    start->run = run;
    start->arg = arg;
    result = __real_pthread_create(thread, attr, run_in_place, start);
    if (result != 0) free(start);
    return result;
}

/* The thread that hands the sound to the console needs little time, but needs
 * it at once: a late block can be heard. */
int __wrap_sceAudioOutOutput(int port, const void *data)
{
    static volatile SceUID done = -1;
    const SceUID self = sceKernelGetThreadId();
    if (self != done) {
        done = self;
        sceKernelChangeThreadPriority(self, SOUND_PRIORITY);
        sceKernelChangeThreadCpuAffinityMask(self, SCE_KERNEL_CPU_MASK_USER_1);
    }
    return __real_sceAudioOutOutput(port, data);
}
