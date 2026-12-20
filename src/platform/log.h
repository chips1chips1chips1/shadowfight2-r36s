#ifndef SF_LOG_H
#define SF_LOG_H

/* Logging to stderr and <data>/debug.log (rewritten on every launch).
 * The launcher also copies stderr to log.txt next to the game. */

#include <stdarg.h>

void sf_log_init(void);
void sf_log_shutdown(void);
void sf_log_write(const char *level, const char *file, int line, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

/* Flush pending output. Call before anything that might abort the process. */
void sf_log_flush(void);

#define LOGI(...) sf_log_write("I", __FILE__, __LINE__, __VA_ARGS__)
#define LOGW(...) sf_log_write("W", __FILE__, __LINE__, __VA_ARGS__)
#define LOGE(...) sf_log_write("E", __FILE__, __LINE__, __VA_ARGS__)

/* Chatty per-frame logging. Compiled out unless -DSF_VERBOSE_LOG=1. */
#if SF_VERBOSE_LOG
#define LOGV(...) sf_log_write("V", __FILE__, __LINE__, __VA_ARGS__)
#else
#define LOGV(...) ((void)0)
#endif

#endif /* SF_LOG_H */
