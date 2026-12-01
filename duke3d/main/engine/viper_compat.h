/* Viper: the platform header (in place of esp32_compat.h, unix_compat.h and
 * the rest), for the device and the simulator alike. */
#ifndef VIPER_COMPAT_H
#define VIPER_COMPAT_H

#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <dirent.h>

#include "duke_attr.h"
#include "duke_libc.h"

#define HAVE_ASSERT_H 1
#define PLATFORM_SUPPORTS_SDL
#define kkfree(x) free(x)
#define kkmalloc(x) malloc(x)
#define kmalloc(x) malloc(x)
#define kfree(x) free(x)
#define strcmpi(x, y) strcasecmp(x, y)
#define stricmp strcasecmp
#define __int64 int64_t
#ifndef min
#define min(x,y) (((x) < (y)) ? (x) : (y))
#endif
#ifndef max
#define max(x,y) (((x) > (y)) ? (x) : (y))
#endif
/* A pointer as a number: intptr_t, so it holds a pointer on a 64-bit host
   (the simulator) as well as on the device (Viper: was int32_t) */
#define FP_OFF(x) ((intptr_t) (x))
#ifndef O_BINARY
#define O_BINARY 0
#endif

#define USER_DUMMY_NETWORK 1
#define STUB_NETWORKING 1

#define STUBBED(x) printf("STUB: %s (%s, %s:%d)\n",x,__FUNCTION__,__FILE__,__LINE__)

#define printchrasm(x,y,ch) printf("%c", (uint8_t ) (ch & 0xFF))

/* What the game's memory check sees (DOS's free memory) */
#define Z_AvailHeap() ((4 * 1024) * 1024)

#define mkdir(X) mkdir(X,0777)
#define PLATFORM_VIPER 1

#define MAX_PATH 255

struct find_t
{
    DIR *dir;
    char  pattern[MAX_PATH];
    char  name[MAX_PATH];
};
int _dos_findfirst(char  *filename, int x, struct find_t *f);
int _dos_findnext(struct find_t *f);

struct dosdate_t
{
    uint8_t  day;
    uint8_t  month;
    unsigned int year;
    uint8_t  dayofweek;
};

void _dos_getdate(struct dosdate_t *date);

#define PATH_SEP_CHAR '/'
#define PATH_SEP_STR  "/"
#define ROOTDIR       "/"
#define CURDIR        "./"

#endif
