/* log.h - plain-text app log, same discipline as Rich's other apps:
 * one line per event, opened/closed per write so a crash or a PS
 * button exit never loses the tail, and a hard size cap so the log
 * can never eat the disk (oldest content is dropped by rotation). */
#ifndef BS_LOG_H
#define BS_LOG_H

/* Set the log file path. On PS3 main() points this at
 * BS_LOG_PATH; on host the tests point it at a temp file.
 * Default (never called): log lines are dropped. */
void bs_log_init(const char *path);

/* Append one timestamped line. Safe to call from any thread:
 * each call is a self-contained open/write/close. */
void bs_log(const char *fmt, ...);

/* Rotate if the file passed the cap: rename to <path>.old
 * (replacing any previous .old). Called once at startup. */
void bs_log_rotate(void);

#define BS_LOG_MAX_BYTES (256 * 1024)

#endif
