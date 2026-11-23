// The C library calls the engine and game make that the firmware doesn't
// export to apps (duke_libc.h routes them here): POSIX file numbers over
// FILE *, rand(), the clock, atof(), and exit(), which leaves the engine for
// the app instead of ending the program.
#define DUKE_LIBC_IMPL 1
#include "duke_libc.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "viper_app.h"

// ---- files by number ----------------------------------------------------------

// The engine keeps a few open at once: the GRP, and a save or the config
// while it's written. 0 to 2 are left alone (stdin, stdout, stderr).
#define DUKE_MAX_FILES 16
#define DUKE_FIRST_FD 3

static FILE *files[DUKE_MAX_FILES];

int duke_open(const char *path, int flags, ...) {
    const char *mode;
    int fd;
    FILE *f;

    switch (flags & O_ACCMODE) {
    case O_WRONLY:
        mode = (flags & O_APPEND) ? "ab" : "wb";
        break;
    case O_RDWR:
        mode = (flags & O_TRUNC) ? "w+b" : "r+b";
        break;
    default:
        mode = "rb";
        break;
    }
    for (fd = DUKE_FIRST_FD; fd < DUKE_MAX_FILES; fd++) {
        if (!files[fd]) {
            break;
        }
    }
    if (fd == DUKE_MAX_FILES) {
        return -1;
    }
    f = fopen(path, mode);
    if (!f && (flags & O_ACCMODE) == O_RDWR && (flags & O_CREAT)) {
        f = fopen(path, "w+b");
    }
    if (!f) {
        return -1;
    }
    files[fd] = f;
    return fd;
}

static FILE *file(int fd) {
    return (fd >= DUKE_FIRST_FD && fd < DUKE_MAX_FILES) ? files[fd] : NULL;
}

int duke_close(int fd) {
    FILE *f = file(fd);
    if (!f) {
        return -1;
    }
    files[fd] = NULL;
    return fclose(f);
}

int duke_read(int fd, void *buf, unsigned int count) {
    FILE *f = file(fd);
    return f ? (int)fread(buf, 1, count, f) : -1;
}

int duke_write(int fd, const void *buf, unsigned int count) {
    FILE *f = file(fd);
    return f ? (int)fwrite(buf, 1, count, f) : -1;
}

long duke_lseek(int fd, long offset, int whence) {
    FILE *f = file(fd);
    if (!f || fseek(f, offset, whence) != 0) {
        return -1;
    }
    return ftell(f);
}

int duke_fstat(int fd, struct stat *st) {
    FILE *f = file(fd);
    long here, size;
    if (!f) {
        return -1;
    }
    here = ftell(f);
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, here, SEEK_SET);
    memset(st, 0, sizeof(*st));
    st->st_size = size;
    st->st_mode = S_IFREG;
    return 0;
}

int duke_unlink(const char *path) { return remove(path); }

// ---- memory ------------------------------------------------------------------------

// A block the engine allocated: kept in a list, so that closing the app frees
// them all, wherever the engine was. Four words, so what follows is as aligned
// as malloc()'s (16 bytes on a device, 32 on a 64-bit host)
typedef struct Block {
    struct Block *prev;
    struct Block *next;
    size_t size;
    size_t unused;
} Block;

// (Linked up at the first allocation: a static initializer that points the
// list at itself makes the device's linker assert, in an app's shared object)
static Block blocks;
static size_t heap_used, heap_peak;

void *duke_malloc(size_t size) {
    Block *b = (Block *)malloc(sizeof(Block) + size);
    if (!b) {
        return NULL;
    }
    if (!blocks.next) {
        blocks.next = blocks.prev = &blocks;
    }
    b->size = size;
    b->next = blocks.next;
    b->prev = &blocks;
    blocks.next->prev = b;
    blocks.next = b;
    heap_used += size;
    if (heap_used > heap_peak) {
        heap_peak = heap_used;
    }
    return b + 1;
}

void duke_free(void *ptr) {
    Block *b;
    if (!ptr) {
        return;
    }
    b = (Block *)ptr - 1;
    b->prev->next = b->next;
    b->next->prev = b->prev;
    heap_used -= b->size;
    free(b);
}

void *duke_calloc(size_t count, size_t size) {
    void *p;
    if (size && count > SIZE_MAX / size) {
        return NULL;
    }
    p = duke_malloc(count * size);
    if (p) {
        memset(p, 0, count * size);
    }
    return p;
}

void *duke_realloc(void *ptr, size_t size) {
    size_t old;
    void *p;
    if (!ptr) {
        return duke_malloc(size);
    }
    if (size == 0) {
        duke_free(ptr);
        return NULL;
    }
    old = ((Block *)ptr - 1)->size;
    p = duke_malloc(size);
    if (p) {
        memcpy(p, ptr, old < size ? old : size);
        duke_free(ptr);
    }
    return p;
}

size_t duke_heap_used(void) { return heap_used; }

size_t duke_heap_peak(void) { return heap_peak; }

void duke_libc_release(void) {
    int fd;
    Block *b = blocks.next;
    while (b && b != &blocks) {
        Block *next = b->next;
        free(b);
        b = next;
    }
    blocks.next = blocks.prev = &blocks;
    heap_used = 0;
    heap_peak = 0;
    for (fd = DUKE_FIRST_FD; fd < DUKE_MAX_FILES; fd++) {
        if (files[fd]) {
            fclose(files[fd]);
            files[fd] = NULL;
        }
    }
}

// ---- numbers, the clock ---------------------------------------------------------

// rand() as newlib's: the same sequence for a seed, 0 to 0x7fffffff
static uint64_t rand_state = 1;

int duke_rand(void) {
    rand_state = rand_state * 6364136223846793005ULL + 1;
    return (int)((rand_state >> 32) & 0x7fffffff);
}

void duke_srand(unsigned int seed) { rand_state = seed; }

time_t duke_time(time_t *t) {
    int64_t now = 0;
    viper_time_local(&now);
    if (t) {
        *t = (time_t)now;
    }
    return (time_t)now;
}

// viper_time_local()'s seconds (local time counted as UTC) as a date
struct tm *duke_localtime(const time_t *t) {
    static struct tm tm;
    int64_t s = *t;
    int64_t days = s / 86400;
    int64_t rem = s % 86400;
    int64_t era, doe, yoe, doy, mp, y;
    if (rem < 0) {
        rem += 86400;
        days--;
    }
    memset(&tm, 0, sizeof(tm));
    tm.tm_hour = (int)(rem / 3600);
    tm.tm_min = (int)(rem / 60 % 60);
    tm.tm_sec = (int)(rem % 60);
    tm.tm_wday = (int)((days + 4) % 7 + 7) % 7; // 1970-01-01 was a Thursday
    // Howard Hinnant's civil_from_days()
    days += 719468;
    era = (days >= 0 ? days : days - 146096) / 146097;
    doe = days - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    tm.tm_mday = (int)(doy - (153 * mp + 2) / 5 + 1);
    tm.tm_mon = (int)(mp < 10 ? mp + 2 : mp - 10);
    tm.tm_year = (int)(y + (tm.tm_mon <= 1) - 1900);
    return &tm;
}

clock_t duke_clock(void) { return (clock_t)(viper_time_us() * CLOCKS_PER_SEC / 1000000); }

// ---- text ------------------------------------------------------------------------

// atof() for the config's numbers: a sign, digits, a fraction and an exponent
double duke_atof(const char *s) {
    double value = 0, scale = 1;
    int sign = 1, exp = 0, exp_sign = 1;
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    if (*s == '-' || *s == '+') {
        sign = *s++ == '-' ? -1 : 1;
    }
    while (*s >= '0' && *s <= '9') {
        value = value * 10 + (*s++ - '0');
    }
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') {
            scale /= 10;
            value += (*s++ - '0') * scale;
        }
    }
    if (*s == 'e' || *s == 'E') {
        s++;
        if (*s == '-' || *s == '+') {
            exp_sign = *s++ == '-' ? -1 : 1;
        }
        while (*s >= '0' && *s <= '9') {
            exp = exp * 10 + (*s++ - '0');
        }
        while (exp-- > 0) {
            value = exp_sign > 0 ? value * 10 : value / 10;
        }
    }
    return sign * value;
}

// The console's keys: the game asks on the console only to confirm (Y/N), or
// waits for a key after an error, and there's no console to answer from
int duke_getch(void) { return 'y'; }

int duke_vprintf(const char *format, va_list args) {
    char line[256];
    int n = vsnprintf(line, sizeof(line), format, args);
    viper_log("duke3d: %s", line);
    return n;
}

// ---- leaving --------------------------------------------------------------------

void duke_exit(int code) { duke_quit(code, NULL); }
