#ifndef __HW_H__
#define __HW_H__


#include "gnuboy/defs.h"


#define PAD_RIGHT  0x01
#define PAD_LEFT   0x02
#define PAD_UP     0x04
#define PAD_DOWN   0x08
#define PAD_A      0x10
#define PAD_B      0x20
#define PAD_SELECT 0x40
#define PAD_START  0x80

#define IF_VBLANK 0x01
#define IF_STAT   0x02
#define IF_TIMER  0x04
#define IF_SERIAL 0x08
#define IF_PAD    0x10

struct hw
{
	byte ilines;
	byte pad;
	int cgb, gba;
	int hdma;
	/* Serial port (link cable). link: a cable is connected
	** (set_gameboy_link_cable()); without one SC keeps gnuboy's old stub,
	** an instant 0xFF. serial: double-speed cycles left in a transfer this
	** machine clocks, 0 for none, -1 when its time is up and it waits for
	** the other side's byte (serial_complete()). */
	int link;
	int serial;
};


extern struct hw hw;

void hw_hdma();
void hw_dma(byte b);
void hw_hdma_cmd(byte c);
void hw_reset();
void pad_set(byte k, int st);
void pad_refresh();
void serial_start(byte sc);
/* A transfer ends: SB is the byte that came in, SC bit 7 clears and the
** serial interrupt is raised. For a transfer either side clocked. */
void serial_complete(byte received);
/* With a cable, called after every write to SC or SB (gameboy.cpp) */
extern void (*serial_write_hook)(byte sc, byte sb);

#endif
