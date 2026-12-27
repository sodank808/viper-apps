#pragma once

/* Viper: what gnuboy took from ESP-IDF's esp_attr.h and the firmware's
   emu_color.h. An ELF app runs from PSRAM and has no IRAM or DRAM sections of
   its own, so the placement attributes are empty. */

#include <stdint.h>

#ifndef DRAM_ATTR
#define DRAM_ATTR
#endif
#ifndef IRAM_ATTR
#define IRAM_ATTR
#endif

static inline uint16_t emu_rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
