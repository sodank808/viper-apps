// nofrendo's allocations (_my_malloc()). In the firmware they came from the
// emulators' shared pool in internal RAM and were all let go at once when a
// game ended; here they're malloc()ed (the heap gives small blocks from
// internal RAM, as the pool did) and kept on a list, which
// nes_free_shared_memory() frees in one go. nofrendo never frees them itself
// (_my_free() does nothing).

#include "nes_external.h"
#include "nes_shared_memory.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

nes_t *nes_context;

typedef struct block {
    struct block *next;
    max_align_t align_[]; // the allocation, aligned for anything
} block_t;

static block_t *blocks = NULL;
static size_t bytes_allocated = 0;

/* allocates memory and clears it */
void *_my_malloc(int size) {
    if (size < 0) {
        return NULL;
    }
    block_t *b = (block_t *)calloc(1, sizeof(block_t) + (size_t)size);
    if (!b) {
        return NULL;
    }
    b->next = blocks;
    blocks = b;
    bytes_allocated += (size_t)size;
    return b->align_;
}

/* free a pointer allocated with my_malloc: they all go at the end */
void _my_free(void **data) { (void)data; }

size_t nes_bytes_allocated(void) { return bytes_allocated; }

#ifdef ESP_PLATFORM
#include <stdio.h>
// abort(), which the firmware doesn't export to apps (main/CMakeLists.txt)
#undef abort
void nes_abort(void) {
    printf("NES: the core stopped (out of memory?)\n");
    exit(1);
}
#endif

extern int32 *decay_lut;   // 16
extern int *vbl_lut;       // [32];
extern int *trilength_lut; // [128];
#ifndef REALTIME_NOISE
extern int8 *noise_long_lut;  // [APU_NOISE_32K];
extern int8 *noise_short_lut; // [APU_NOISE_93];
#endif
extern int32 *mmc5_decay_lut; // [16];
extern int *mmc5_vbl_lut;     // [32];
extern mmc5_t *mmc5;

void nes_init_shared_memory(void) {
    nes_palette = (rgb_t *)_my_malloc(sizeof(rgb_t) * 256);
    decay_lut = (int32 *)_my_malloc(sizeof(int32) * 16);
    vbl_lut = (int *)_my_malloc(sizeof(int) * 32);
    trilength_lut = (int *)_my_malloc(sizeof(int) * 128);
#ifndef REALTIME_NOISE
    noise_long_lut = (int8 *)_my_malloc(sizeof(int8) * APU_NOISE_32K);
    noise_short_lut = (int8 *)_my_malloc(sizeof(int8) * APU_NOISE_93);
#endif
    mmc5_decay_lut = (int32 *)_my_malloc(sizeof(int32) * 16);
    mmc5_vbl_lut = (int *)_my_malloc(sizeof(int) * 32);
    mmc5 = (mmc5_t *)_my_malloc(sizeof(mmc5_t));
    nes_cpu = (nes6502_context *)_my_malloc(sizeof(nes6502_context));
}

// nofrendo keeps these pointers across sessions and only allocates them when
// they're NULL. Clear them along with the blocks, or the next session would
// use freed memory.
extern ppu_t *ppu;

void nes_free_shared_memory(void) {
    ppu = NULL;
    nes6502_forget_shared_memory();
    while (blocks) {
        block_t *next = blocks->next;
        free(blocks);
        blocks = next;
    }
    bytes_allocated = 0;
}
