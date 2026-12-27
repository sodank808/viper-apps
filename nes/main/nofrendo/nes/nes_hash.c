/*
** nes_hash.c
**
** A 32-bit hash of the emulated machine, for netplay desync checks and the
** determinism tests (docs/design/multiplayer.md, "Emulator netplay"). Two
** units in step have the same hash after the same frame; the hash changes when
** anything a game can observe changes.
**
** What it covers: CPU registers, interrupt and cycle state, and which bank
** every CPU and PPU page shows (as an offset into the cartridge, not a
** pointer); 2 KB of RAM; battery RAM; CHR RAM; nametables, OAM and palette;
** PPU registers and the sprite 0 strike; APU channel state (length counters,
** DMC, and the sample accumulators that time them); frame IRQ and scanline
** timing; the latched pads and read positions; and the mapper's registers,
** for mappers with a save-state block (get_state). Mappers without one are
** covered through their bank mapping only, so a difference in, say, a mapper
** 64 IRQ counter shows up a frame or so later, once it has changed the CPU or
** memory.
**
** Not covered (local, not emulated): the picture, palette conversion,
** whether sprites are drawn, audio output and expansion audio.
**
** Cost: about 15 KB hashed a word at a time (2 KB RAM, 8 KB battery RAM,
** 4 KB nametables, CHR RAM when the cart has it, and under 1 KB of
** registers), all of it in the shared pool. Meant to run every N frames
** (InputSync checks every 60), not every frame.
*/

#include <string.h>
#include <noftypes.h>
#include "nes6502.h"
#include <nes.h>
#include <nes_ppu.h>
#include <nes_apu.h>
#include <nes_mmc.h>
#include <nes_rom.h>
#include <nesinput.h>
#include <event.h>
#include <libsnss.h>

#define  NES_RAMSIZE       0x800
#define  SRAM_BANK_LENGTH  0x400
#define  VRAM_LENGTH       0x2000

extern ppu_t *ppu;

static uint32 mix(uint32 hash, uint32 word)
{
   word *= 0xCC9E2D51;
   word = (word << 15) | (word >> 17);
   word *= 0x1B873593;
   hash ^= word;
   hash = (hash << 13) | (hash >> 19);
   return hash * 5 + 0xE6546B64;
}

static uint32 mix_bytes(uint32 hash, const void *data, uint32 length)
{
   const uint8 *bytes = (const uint8 *) data;
   uint32 word;

   hash = mix(hash, length);
   while (length >= 4)
   {
      memcpy(&word, bytes, 4);
      hash = mix(hash, word);
      bytes += 4;
      length -= 4;
   }
   if (length)
   {
      word = 0;
      memcpy(&word, bytes, length);
      hash = mix(hash, word);
   }
   return hash;
}

/* Where a page points, as a region tag and an offset, so the hash doesn't
** depend on where the pool happens to be. */
static uint32 region_id(const uint8 *ptr, const uint8 *base, uint32 length, uint32 tag)
{
   if (NULL != base && ptr >= base && ptr < base + length)
      return (tag << 24) | (uint32) (ptr - base);
   return 0;
}

static uint32 cpu_page_id(const rominfo_t *rom, const uint8 *ptr)
{
   uint32 id;

   if ((id = region_id(ptr, rom->rom, rom->rom_banks * 0x4000, 1)))
      return id;
   if ((id = region_id(ptr, rom->sram, rom->sram_banks * SRAM_BANK_LENGTH, 2)))
      return id;
   if ((id = region_id(ptr, nes_cpu->mem_page[0], NES_RAMSIZE, 3)))
      return id;
   if ((id = region_id(ptr, rom->vram, rom->vram_banks * VRAM_LENGTH, 4)))
      return id;
   return 0xFF000000; /* the dead page, or something a mapper paged in */
}

static uint32 ppu_page_id(const rominfo_t *rom, const uint8 *ptr)
{
   uint32 id;

   if ((id = region_id(ptr, rom->vrom, rom->vrom_banks * 0x2000, 5)))
      return id;
   if ((id = region_id(ptr, rom->vram, rom->vram_banks * VRAM_LENGTH, 4)))
      return id;
   if ((id = region_id(ptr, ppu->nametab, sizeof(ppu->nametab), 6)))
      return id;
   return 0xFF000000;
}

uint32 nes_statehash(void)
{
   const rominfo_t *rom = nes_context->rominfo;
   const apu_t *apu = nes_context->apu;
   mapintf_t *intf = nes_context->mmc->intf;
   uint32 hash = 0x4E455321; /* "NES!" */
   int i;

   /* CPU (nes_cpu is the live context; nes_context->cpu is a stale copy) */
   hash = mix(hash, nes_cpu->pc_reg);
   hash = mix(hash, nes_cpu->a_reg | (nes_cpu->p_reg << 8) | (nes_cpu->x_reg << 16)
                    | ((uint32) nes_cpu->y_reg << 24));
   hash = mix(hash, nes_cpu->s_reg | (nes_cpu->jammed << 8) | (nes_cpu->int_pending << 16)
                    | ((uint32) nes_cpu->int_latency << 24));
   hash = mix(hash, (uint32) nes_cpu->total_cycles);
   hash = mix(hash, (uint32) nes_cpu->burn_cycles);
   for (i = 0; i < NES6502_NUMBANKS; i++)
      hash = mix(hash, cpu_page_id(rom, nes_cpu->mem_page[i]));

   /* memory */
   hash = mix_bytes(hash, nes_cpu->mem_page[0], NES_RAMSIZE);
   if (rom->sram)
      hash = mix_bytes(hash, rom->sram, rom->sram_banks * SRAM_BANK_LENGTH);
   if (rom->vram)
      hash = mix_bytes(hash, rom->vram, rom->vram_banks * VRAM_LENGTH);

   /* PPU */
   hash = mix_bytes(hash, ppu->nametab, sizeof(ppu->nametab));
   hash = mix_bytes(hash, ppu->oam, sizeof(ppu->oam));
   hash = mix_bytes(hash, ppu->palette, sizeof(ppu->palette));
   for (i = 0; i < 16; i++)
      hash = mix(hash, ppu->page[i] ? ppu_page_id(rom, ppu->page[i] + (i << 10)) : 0);
   hash = mix(hash, ppu->ctrl0 | (ppu->ctrl1 << 8) | (ppu->stat << 16)
                    | ((uint32) ppu->oam_addr << 24));
   hash = mix(hash, ppu->vaddr);
   hash = mix(hash, ppu->vaddr_latch);
   hash = mix(hash, (uint32) ppu->tile_xofs | ((uint32) ppu->flipflop << 8)
                    | ((uint32) ppu->vaddr_inc << 16));
   hash = mix(hash, ppu->latch | (ppu->vdata_latch << 8) | (ppu->strobe << 16)
                    | ((uint32) ppu->vram_accessible << 24));
   hash = mix(hash, ppu->strikeflag);
   hash = mix(hash, ppu->strike_cycle);

   /* APU: channel structs hold no pointers, so hash them whole */
   hash = mix_bytes(hash, apu->rectangle, sizeof(apu->rectangle));
   hash = mix_bytes(hash, &apu->triangle, sizeof(apu->triangle));
   hash = mix_bytes(hash, &apu->noise, sizeof(apu->noise));
   hash = mix_bytes(hash, &apu->dmc, sizeof(apu->dmc));
   hash = mix(hash, apu->enable_reg);

   /* frame IRQ and timing */
   hash = mix(hash, nes_context->fiq_occurred | (nes_context->fiq_state << 8));
   hash = mix(hash, (uint32) nes_context->fiq_cycles);
   hash = mix(hash, (uint32) nes_context->scanline);
   hash = mix(hash, (uint32) nes_context->scanline_cycles);

   /* input */
   hash = event_hashpads(hash);
   hash = input_hashstate(hash);

   /* mapper registers */
   if (intf->get_state)
   {
      SnssMapperBlock block;
      memset(&block, 0, sizeof(block));
      intf->get_state(&block);
      hash = mix_bytes(hash, &block, sizeof(block));
   }

   return hash;
}
