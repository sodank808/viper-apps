/* Viper: the C library calls the engine and game make that the firmware
 * doesn't export to apps, routed to the app's versions (duke_libc.c). They're
 * function-like macros, so only calls are renamed, not a variable or member
 * of the same name. viper_compat.h includes this after the system headers. */
#ifndef DUKE_LIBC_H
#define DUKE_LIBC_H

#include <stdarg.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Files by number (the engine's GRP and its saves), over FILE * */
int duke_open(const char *path, int flags, ...);
int duke_close(int fd);
int duke_read(int fd, void *buf, unsigned int count);
int duke_write(int fd, const void *buf, unsigned int count);
long duke_lseek(int fd, long offset, int whence);
int duke_fstat(int fd, struct stat *st);
int duke_unlink(const char *path);

int duke_rand(void);
void duke_srand(unsigned int seed);
time_t duke_time(time_t *t);
struct tm *duke_localtime(const time_t *t);
clock_t duke_clock(void);

double duke_atof(const char *s);
int duke_getch(void);
int duke_vprintf(const char *format, va_list args);

/* Leaves the engine for the app: an error's message (or NULL), back to the
 * engine thread's start (duke_app.cpp) */
void duke_quit(int code, const char *message) __attribute__((noreturn));
void duke_exit(int code) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

#ifndef DUKE_LIBC_IMPL
#define open(...) duke_open(__VA_ARGS__)
#define close(fd) duke_close(fd)
#define read(fd, buf, n) duke_read(fd, buf, n)
#define write(fd, buf, n) duke_write(fd, buf, n)
#define lseek(fd, off, whence) duke_lseek(fd, off, whence)
#define fstat(fd, st) duke_fstat(fd, st)
#define unlink(path) duke_unlink(path)
#define rand() duke_rand()
#define srand(seed) duke_srand(seed)
#define time(t) duke_time(t)
#define localtime(t) duke_localtime(t)
#define clock() duke_clock()
#define atof(s) duke_atof(s)
#define atol(s) ((long)atoi(s))
#define getch() duke_getch()
#define getchar() duke_getch()
#define vprintf(f, a) duke_vprintf(f, a)
#define exit(code) duke_exit(code)
#endif

#endif
