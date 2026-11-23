/* Viper: in place of ESP-IDF's esp_attr.h. The ESP32 port placed big tables
 * in PSRAM (EXT_RAM_ATTR) and hot code in IRAM (IRAM_ATTR); an ELF app runs
 * from PSRAM already, so both mean nothing here. */
#ifndef DUKE_ATTR_H
#define DUKE_ATTR_H
#define EXT_RAM_ATTR
#define IRAM_ATTR
#endif
