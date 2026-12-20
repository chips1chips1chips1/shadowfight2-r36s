#include "log.h"
#include "platform/platform.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define LINE_MAX_LEN 1024

extern char sf_data_dir[256];

static FILE *s_file;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

void sf_log_init(void)
{
    char path[300];

    snprintf(path, sizeof(path), "%s/debug.log", sf_data_dir);
    s_file = fopen(path, "w");
    LOGI("=== Shadow Fight 2 R36S ===");
    LOGI("build %s %s", __DATE__, __TIME__);
    LOGI("log file %s (%s)", path, s_file ? "open" : "cannot open");
}

void sf_log_write(const char *level, const char *file, int line, const char *fmt, ...)
{
    char body[LINE_MAX_LEN], out[LINE_MAX_LEN + 128];
    const char *base;
    va_list ap;
    int n;

    va_start(ap, fmt);
    vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);
    base = strrchr(file, '/');
    base = base ? base + 1 : file;
    n = snprintf(out, sizeof(out), "[%8u][%s] %s:%d: %s\n",
                 (unsigned)(sf_plat_time_us() / 1000), level, base, line, body);
    if (n < 0)
        return;
    if (n > (int)sizeof(out) - 1)
        n = (int)sizeof(out) - 1;
    pthread_mutex_lock(&s_lock);
    fwrite(out, 1, (size_t)n, stderr);
    if (s_file) {
        fwrite(out, 1, (size_t)n, s_file);
        fflush(s_file);
    }
    pthread_mutex_unlock(&s_lock);
}

void sf_log_flush(void)
{
    pthread_mutex_lock(&s_lock);
    fflush(stderr);
    if (s_file) {
        fflush(s_file);
        fsync(fileno(s_file));
    }
    pthread_mutex_unlock(&s_lock);
}

void sf_log_shutdown(void)
{
    sf_log_flush();
    pthread_mutex_lock(&s_lock);
    if (s_file)
        fclose(s_file);
    s_file = NULL;
    pthread_mutex_unlock(&s_lock);
}
