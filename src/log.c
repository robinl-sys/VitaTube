#include "log.h"
#include <debugnet.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/rtc.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>

static int log_ready = 0;
static FILE *s_log_file = NULL;
static SceUID s_log_mutex = -1;

#define LOG_DIR "ux0:data/VitaTube/"

/* Writes "2026-12-25 14:03:09.512 " (console local time) to the log file. */
static void write_timestamp(FILE *file)
{
    SceDateTime t;
    if (sceRtcGetCurrentClockLocalTime(&t) < 0) return;
    fprintf(file, "%04u-%02u-%02u %02u:%02u:%02u.%03u ",
            (unsigned)t.year, (unsigned)t.month, (unsigned)t.day,
            (unsigned)t.hour, (unsigned)t.minute, (unsigned)t.second,
            (unsigned)(t.microsecond / 1000));
}

/* Keep three runs: vitatube.log (this one), .1.log and .2.log (older). */
static void rotate_logs(void)
{
    remove(LOG_DIR "vitatube.2.log");
    rename(LOG_DIR "vitatube.1.log", LOG_DIR "vitatube.2.log");
    rename(LOG_DIR "vitatube.log", LOG_DIR "vitatube.1.log");
}

int vt_log_init(void)
{
    if (s_log_mutex < 0) {
        s_log_mutex = sceKernelCreateMutex("VitaTubeLogMutex", 0, 0, NULL);
    }

    int result = debugNetInit("192.168.31.8", 18194, DEBUG);
    log_ready = (result >= 0);

    mkdir("ux0:data", 0777);
    mkdir("ux0:data/VitaTube", 0777);
    rotate_logs();
    s_log_file = fopen(LOG_DIR "vitatube.log", "w");
    if (s_log_file) {
        write_timestamp(s_log_file);
        fprintf(s_log_file, "=== VitaTube Log Iniciado === build " __DATE__ " " __TIME__ "\n");
        fflush(s_log_file);
    }

    return 0;
}

void vt_log(int level, const char *format, ...)
{
    char message[512];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);

    if (s_log_mutex >= 0) {
        sceKernelLockMutex(s_log_mutex, 1, NULL);
    }

    if (log_ready) {
        debugNetPrintf(level, "%s\n", message);
    }

    if (s_log_file) {
        write_timestamp(s_log_file);
        fprintf(s_log_file, "%s\n", message);
        fflush(s_log_file);
    }

    if (s_log_mutex >= 0) {
        sceKernelUnlockMutex(s_log_mutex, 1);
    }
}

void vt_log_finish(void)
{
    if (s_log_mutex >= 0) {
        sceKernelLockMutex(s_log_mutex, 1, NULL);
    }
    if (s_log_file) {
        write_timestamp(s_log_file);
        fprintf(s_log_file, "=== VitaTube Log Finalizado ===\n");
        fclose(s_log_file);
        s_log_file = NULL;
    }
    if (log_ready) {
        debugNetFinish();
        log_ready = 0;
    }
    if (s_log_mutex >= 0) {
        sceKernelUnlockMutex(s_log_mutex, 1);
        sceKernelDeleteMutex(s_log_mutex);
        s_log_mutex = -1;
    }
}
