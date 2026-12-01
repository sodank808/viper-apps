/*
 * Viper: the BUILD engine's display, input and timer driver.
 *
 * This was Ryan C. Gordon's SDL replacement for BUILD's VESA code
 * (sdl_driver.c), by way of Chocolate Duke3D and jkirsons' ESP32 port. On
 * Viper the SDL calls are gone: the screen, the palette, the keys and the
 * clock come from the app through duke_platform.h (../duke_app.cpp). What's
 * left is the engine's side: the video mode's variables, the 2D line drawing
 * and Ken's timer, kept as they were.
 *
 *  Written by Ryan C. Gordon. (icculus@clutteredmind.org)
 *
 * Please do NOT harrass Ken Silverman about any code modifications
 *  (including this file) to BUILD.
 */

/*
 * "Build Engine & Tools" Copyright (c) 1993-1997 Ken Silverman
 * Ken Silverman's official web site: "http://www.advsys.net/ken"
 * See the included license file "BUILDLIC.TXT" for license info.
 * This file IS NOT A PART OF Ken Silverman's original release
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <assert.h>
#include <string.h>
#include "platform.h"

#include "build.h"
#include "display.h"
#include "fixedPoint_math.h"
#include "engine.h"
#include "network.h"

#include "mmulti_unstable.h"
#include "draw.h"
#include "cache.h"

#include "duke_platform.h"

int TIMER_GetPlatformTicksInOneSecond(int64_t* t);
void TIMER_GetPlatformTicks(int64_t* t);

    /* !!! move these elsewhere? */
int _argc; /* Viper: defined here, not in display.h */
char  **_argv;

int32_t xres, yres, bytesperline, imageSize, maxpages;
uint8_t* frameplace;

//The frambuffer address
uint8_t* frameoffset;
uint8_t  *screen, vesachecked;
int32_t buffermode, origbuffermode, linearmode;
uint8_t  permanentupdate = 0, vgacompatible;

/* Viper: the screen the engine draws into, from the app (was an SDL surface) */
static uint8_t *screen_pixels = NULL;
static int32_t screen_w = 0, screen_h = 0;

static unsigned int lastkey = 0;
/* so we can make use of setcolor16()... - DDOI */
static uint8_t  drawpixel_color=0;

static int32_t last_render_ticks = 0;
int32_t total_render_time = 1;
int32_t total_rendered_frames = 0;

void* get_framebuffer(void){
    return screen_pixels;
}


static uint8_t  screenalloctype = 255;
static void init_new_res_vars(int32_t davidoption)
{
    int i = 0;
    int j = 0;

    setupmouse();

    xdim = xres = screen_w;
    ydim = yres = screen_h;

    bytesperline = screen_w;
    vesachecked = 1;
    vgacompatible = 1;
    linearmode = 1;
	qsetmode = screen_h;
    activepage = visualpage = 0;

    frameoffset = frameplace = screen_pixels;

  	if (screen != NULL)
   	{
       	if (screenalloctype == 0) kkfree((void *)screen);
   	    if (screenalloctype == 1) suckcache((int32_t *)screen);
   		screen = NULL;
   	} /* if */


    	switch(vidoption)
    	{
    		case 1:i = xdim*ydim; break;
    		case 2: xdim = 320; ydim = 200; i = xdim*ydim; break;

    		default: assert(0);
    	}
    	j = ydim*4*sizeof(int32_t);  /* Leave room for horizlookup&horizlookup2 */

		if(horizlookup)
			free(horizlookup);

		if(horizlookup2)
			free(horizlookup2);

		horizlookup = (int32_t*)malloc(j);
		horizlookup2 = (int32_t*)malloc(j);

    j = 0;

    //Build lookup table (X screespace -> frambuffer offset.
  	for(i = 0; i <= ydim; i++)
    {
        ylookup[i] = j;
        j += bytesperline;
    }

   	horizycent = ((ydim*4)>>1);

    /* Force drawrooms to call dosetaspect & recalculate stuff */
	oxyaspect = oxdimen = oviewingrange = -1;

    //Let the Assembly module how many pixels to skip when drawing a column
	setBytesPerLine(bytesperline);


    setview(0L,0L,xdim-1,ydim-1);

	setbrightness(curbrightness, palette);

	if (searchx < 0) {
        searchx = halfxdimen;
        searchy = (ydimen>>1);
    }

}


static void go_to_new_vid_mode(int davidoption, int w, int h)
{
    getvalidvesamodes();
    /* Viper: the app's buffer, in place of SDL_SetVideoMode() */
    screen_pixels = duke_video_mode(w, h);
    if (screen_pixels == NULL)
		Error(EXIT_FAILURE, "Failed to set %dx%d video mode!\n", w, h);
    screen_w = w;
    screen_h = h;

    init_new_res_vars(davidoption); // dont be confused between vidoption (global) and davidoption
}

/*
 * Viper: the keys come from the app as DOS scan codes (0xE0xx for the
 * extended ones), already mapped from the buttons; keyhandler() reads them
 * one at a time through _readlastkeyhit(), with 128 added for a release.
 */
static void handle_events(void)
{
    int code, down, extended;

    while (duke_next_key(&code, &down))
    {
        extended = (code >> 8) & 0xFF;
        if (extended != 0)
        {
            lastkey = extended;
            keyhandler();
        }
        lastkey = code & 0xFF;
        if (!down)
            lastkey += 128;  /* +128 signifies that the key is released in DOS. */
        keyhandler();
    }
} /* handle_events */


/* bleh...public version... */
void _handle_events(void)
{
    handle_events();
} /* _handle_events */


/* Viper: no joystick; the buttons arrive as keys (handle_events()) */
void _joystick_init(void)
{
}

void _joystick_deinit(void)
{
}

int _joystick_update(void)
{
    return(0);
}

int _joystick_axis(int axis)
{
    return(0);
}

int _joystick_hat(int hat)
{
    return(-1);
}

int _joystick_button(int button)
{
    return(0);
}


uint8_t  _readlastkeyhit(void)
{
    return(lastkey);
} /* _readlastkeyhit */


void _platform_init(int argc, char  **argv, const char  *title, const char  *iconName)
{
	int64_t timeElapsed;

	// FIX_00061: "ERROR: Two players have the same random ID" too frequent cuz of internet windows times
    TIMER_GetPlatformTicks(&timeElapsed);
	srand(timeElapsed&0xFFFFFFFF);

	Setup_UnstableNetworking();
}

// Capture BMP of the current frame
int screencapture(char  *filename, uint8_t  inverseit)
{
	/* Viper: no screenshots from the game (the OS takes them) */
	return 0;
} /* screencapture */


void setvmode(int mode)
{
    /* Viper: text mode (0x3) and the others are the app's to show */
}

int32_t _setgamemode(uint8_t  davidoption, int32_t daxdim, int32_t daydim)
{
	int validated, i;

	getvalidvesamodes();

	validated = 0;
	for(i=0; i<validmodecnt; i++){
		if(validmodexdim[i] == daxdim && validmodeydim[i] == daydim)
			validated = 1;
	}

	/* Viper: the modes are the ones getvalidvesamodes() lists */
	if(!validated){
		printf("Resolution %dx%d unsupported. Changed to %dx%d\n", daxdim, daydim,
		       validmodexdim[0], validmodeydim[0]);
	    daxdim = validmodexdim[0];
	    daydim = validmodeydim[0];
    }

    go_to_new_vid_mode((int) davidoption, daxdim, daydim);

    qsetmode = 200;
    last_render_ticks = getticks();

    return(0);
} /* setgamemode */


static void add_vesa_mode(int w, int h)
{
    validmode[validmodecnt] = validmodecnt;
    validmodexdim[validmodecnt] = w;
    validmodeydim[validmodecnt] = h;
    validmodecnt++;
}

void getvalidvesamodes(void)
{
    /* Viper: the screen modes the app can show (the first is the default) */
    if (validmodecnt > 0)
        return;

    vidoption = 1;  /* !!! tmp */
    add_vesa_mode(320, 200);
    add_vesa_mode(320, 240);
}

uint8_t lastPalette[768];

/* Viper: the engine's debug dumps of the palette, not kept */
void WriteTranslucToFile(void){
}

void WriteLastPaletteToFile(){
}

int VBE_setPalette(uint8_t  *palettebuffer)
/*
 * (From Ken's docs:)
 *   Set (num) palette palette entries starting at (start)
 *   palette entries are in a 4-byte format in this order:
 *       0: Blue (0-63)
 *       1: Green (0-63)
 *       2: Red (0-63)
 *       3: Reserved
 *
 * Viper: the app takes 8-bit RGB, so this converts.
 */
{
    uint8_t rgb[768];
    uint8_t  *p = palettebuffer;
    int i;

    memcpy(lastPalette, palettebuffer, 768);

    for (i = 0; i < 256; i++){
        rgb[i * 3 + 2] = (uint8_t) ((p[0] * 255) / 63);
        rgb[i * 3 + 1] = (uint8_t) ((p[1] * 255) / 63);
        rgb[i * 3 + 0] = (uint8_t) ((p[2] * 255) / 63);
        p += 4;
    }

    duke_video_set_palette(rgb);
    return(1);
}


int VBE_getPalette(int32_t start, int32_t num, uint8_t  *palettebuffer)
{
    /* Viper: lastPalette is the 4-byte format VBE_setPalette() was given */
    memcpy(palettebuffer + (start * 4), lastPalette + (start * 4), num * 4);
    return(1);
}


void _uninitengine(void)
{
} /* _uninitengine */


/* Viper: no mouse */
int setupmouse(void)
{
    moustat = 1;
    return(1);
} /* setupmouse */


void readmousexy(short *x, short *y)
{
    if (x)
        *x = 0;
    if (y)
        *y = 0;
} /* readmousexy */


void readmousebstatus(short *bstatus)
{
    if (bstatus)
        *bstatus = 0;
} /* readmousebstatus */


void _updateScreenRect(int32_t x, int32_t y, int32_t w, int32_t h)
{
    /* Viper: the whole screen goes out at the next _nextpage() */
}

void _nextpage(void)
{
    uint32_t ticks;

    _handle_events();

    /* Viper: the frame is ready; the app shows it and the engine waits */
    duke_video_present();

    ticks = getticks();
    total_render_time = (ticks - last_render_ticks);
    if (total_render_time > 1000){
        total_rendered_frames = 0;
        total_render_time = 1;
        last_render_ticks = ticks;
    }
    total_rendered_frames++;
}


uint8_t  readpixel(uint8_t  * offset)
{
    return *offset;
}

void drawpixel(uint8_t  * location, uint8_t  pixel)
{
    *location = pixel;
}

/* Fix this up The Right Way (TM) - DDOI */
void setcolor16(uint8_t col)
{
	drawpixel_color = col;
}

void drawpixel16(int32_t offset)
{
    drawpixel(screen_pixels + offset, drawpixel_color);
} /* drawpixel16 */


void fillscreen16(int32_t offset, int32_t color, int32_t blocksize)
{
    uint8_t *surface_end;
    uint8_t *wanted_end;
    uint8_t *pixels;

    pixels = get_framebuffer();

    /* Make this function pageoffset aware - DDOI */
    if (!pageoffset) {
	    offset = offset << 3;
	    offset += 640*336;
    }

    surface_end = (pixels + (screen_w * screen_h)) - 1;
    wanted_end = (pixels + offset) + blocksize;

    if (offset < 0)
        offset = 0;

    /* Viper: pointer difference, not pointers cast to 32 bits */
    if (wanted_end > surface_end)
        blocksize = (int32_t) (surface_end - (pixels + offset));

    memset(pixels + offset, (int) color, blocksize);

    _nextpage();
} /* fillscreen16 */


/* Most of this line code is taken from Abrash's "Graphics Programming Blackbook".
Remember, sharing code is A Good Thing. AH */
static __inline void DrawHorizontalRun (uint8_t  **ScreenPtr, int XAdvance, int RunLength, uint8_t  Color)
{
    int i;
    uint8_t  *WorkingScreenPtr = *ScreenPtr;

    for (i=0; i<RunLength; i++)
    {
        *WorkingScreenPtr = Color;
        WorkingScreenPtr += XAdvance;
    }
    WorkingScreenPtr += screen_w;
    *ScreenPtr = WorkingScreenPtr;
}

static __inline void DrawVerticalRun (uint8_t  **ScreenPtr, int XAdvance, int RunLength, uint8_t  Color)
{
    int i;
    uint8_t  *WorkingScreenPtr = *ScreenPtr;

    for (i=0; i<RunLength; i++)
    {
      	*WorkingScreenPtr = Color;
    	WorkingScreenPtr += screen_w;
    }
    WorkingScreenPtr += XAdvance;
    *ScreenPtr = WorkingScreenPtr;
}

void drawline16(int32_t XStart, int32_t YStart, int32_t XEnd, int32_t YEnd, uint8_t  Color)
{
    int Temp, AdjUp, AdjDown, ErrorTerm, XAdvance, XDelta, YDelta;
    int WholeStep, InitialPixelCount, FinalPixelCount, i, RunLength;
    uint8_t  *ScreenPtr;
    int32_t dx, dy;

	dx = XEnd-XStart;
    dy = YEnd-YStart;

    //Analyse the slope
	if (dx >= 0)
	{
		if ((XStart > 639) || (XEnd < 0)) return;
		if (XStart < 0) { if (dy) YStart += scale(0-XStart,dy,dx); XStart = 0; }
		if (XEnd > 639) { if (dy) YEnd += scale(639-XEnd,dy,dx); XEnd = 639; }
	}
	else
	{
		if ((XEnd > 639) || (XStart < 0)) return;
		if (XEnd < 0) { if (dy) YEnd += scale(0-XEnd,dy,dx); XEnd = 0; }
		if (XStart > 639) { if (dy) YStart += scale(639-XStart,dy,dx); XStart = 639; }
	}
	if (dy >= 0)
	{
		if ((YStart >= ydim16) || (YEnd < 0)) return;
		if (YStart < 0) { if (dx) XStart += scale(0-YStart,dx,dy); YStart = 0; }
		if (YEnd >= ydim16) { if (dx) XEnd += scale(ydim16-1-YEnd,dx,dy); YEnd = ydim16-1; }
	}
	else
	{
		if ((YEnd >= ydim16) || (YStart < 0)) return;
		if (YEnd < 0) { if (dx) XEnd += scale(0-YEnd,dx,dy); YEnd = 0; }
		if (YStart >= ydim16) { if (dx) XStart += scale(ydim16-1-YStart,dx,dy); YStart = ydim16-1; }
	}

	/* Make sure the status bar border draws correctly - DDOI */
	if (!pageoffset) { YStart += 336; YEnd += 336; }

    /* We'll always draw top to bottom */
    if (YStart > YEnd) {
        Temp = YStart;
        YStart = YEnd;
        YEnd = Temp;
        Temp = XStart;
        XStart = XEnd;
        XEnd = Temp;
    }

    /* Point to the bitmap address first pixel to draw */
    ScreenPtr = (uint8_t  *) (get_framebuffer()) + XStart + (screen_w * YStart);

    /* Figure out whether we're going left or right, and how far we're going horizontally */
    if ((XDelta = XEnd - XStart) < 0)
    {
        XAdvance = (-1);
        XDelta = -XDelta;
    } else {
        XAdvance = 1;
    }

    /* Figure out how far we're going vertically */
    YDelta = YEnd - YStart;

    /* Special cases: Horizontal, vertical, and diagonal lines */
    if (XDelta == 0)
    {
        for (i=0; i <= YDelta; i++)
        {
            *ScreenPtr = Color;
            ScreenPtr += screen_w;
        }
        return;
    }
    if (YDelta == 0)
    {
    	for (i=0; i <= XDelta; i++)
    	{
      	    *ScreenPtr = Color;
    	    ScreenPtr += XAdvance;
    	}
        return;
    }
    if (XDelta == YDelta)
    {
    	for (i=0; i <= XDelta; i++)
        {
            *ScreenPtr = Color;
            ScreenPtr += XAdvance + screen_w;
        }
        return;
    }

    /* Determine whether the line is X or Y major, and handle accordingly */
    if (XDelta >= YDelta) /* X major line */
    {
        WholeStep = XDelta / YDelta;
        AdjUp = (XDelta % YDelta) * 2;
        AdjDown = YDelta * 2;
        ErrorTerm = (XDelta % YDelta) - (YDelta * 2);

        InitialPixelCount = (WholeStep / 2) + 1;
        FinalPixelCount = InitialPixelCount;

        if ((AdjUp == 0) && ((WholeStep & 0x01) == 0)) InitialPixelCount--;
        if ((WholeStep & 0x01) != 0) ErrorTerm += YDelta;

        DrawHorizontalRun(&ScreenPtr, XAdvance, InitialPixelCount, Color);

        for (i=0; i<(YDelta-1); i++)
        {
            RunLength = WholeStep;
            if ((ErrorTerm += AdjUp) > 0)
            {
        	RunLength ++;
        	ErrorTerm -= AdjDown;
            }

            DrawHorizontalRun(&ScreenPtr, XAdvance, RunLength, Color);
         }

         DrawHorizontalRun(&ScreenPtr, XAdvance, FinalPixelCount, Color);
    } else {	/* Y major line */
    	WholeStep = YDelta / XDelta;
    	AdjUp = (YDelta % XDelta) * 2;
    	AdjDown = XDelta * 2;
        ErrorTerm = (YDelta % XDelta) - (XDelta * 2);
        InitialPixelCount = (WholeStep / 2) + 1;
        FinalPixelCount = InitialPixelCount;

        if ((AdjUp == 0) && ((WholeStep & 0x01) == 0)) InitialPixelCount --;
        if ((WholeStep & 0x01) != 0) ErrorTerm += XDelta;

        DrawVerticalRun(&ScreenPtr, XAdvance, InitialPixelCount, Color);

        for (i=0; i<(XDelta-1); i++)
        {
            RunLength = WholeStep;
            if ((ErrorTerm += AdjUp) > 0)
            {
            	RunLength ++;
            	ErrorTerm -= AdjDown;
            }

            DrawVerticalRun(&ScreenPtr, XAdvance, RunLength, Color);
        }

        DrawVerticalRun(&ScreenPtr, XAdvance, FinalPixelCount, Color);
     }
} /* drawline16 */


void clear2dscreen(void)
{
    int32_t h = screen_h;

	if (qsetmode == 350)
        h = 350;
	else if (qsetmode == 480)
	{
		if (ydim16 <= 336)
            h = 336;
        else
            h = 480;
	} /* else if */

    /* Viper: no taller than the screen */
    if (h > screen_h)
        h = screen_h;
    memset(screen_pixels, 0, screen_w * h);
} /* clear2dscreen */


void _idle(void)
{
    /* Viper: give the app the turn (the engine is waiting for something) */
    duke_idle();
    _handle_events();
} /* _idle */

void *_getVideoBase(void)
{
    return screen_pixels;
}


//-------------------------------------------------------------------------------------------------
//  TIMER
//=================================================================================================


// FIX_00007: game speed corrected. The game speed is now as the real
// DOS duke3d. Unloading a full 200 bullet pistol must take 45.1 sec.
// SDL timer was not fast/accurate enough and was slowing down the gameplay,
// so bad


static int64_t timerfreq=0;
static int32_t timerlastsample=0;
static int timerticspersec=0;
static void (*usertimercallback)(void) = NULL;

//  This timer stuff is all Ken's idea.

//
// installusertimercallback() -- set up a callback function to be called when the timer is fired
//
void (*installusertimercallback(void (*callback)(void)))(void)
{
	void (*oldtimercallback)(void);

	oldtimercallback = usertimercallback;
	usertimercallback = callback;

	return oldtimercallback;
}


/*
 inittimer() -- initialise timer
 FCS: The tickspersecond parameter is a ratio value that helps replicating
      oldschool DOS tick per seconds.

      The way the timer work is:
      float newSystemTickPerSecond = [0,1]
      tickPerSecond on a DOS system = tickspersecond * newSystemTickPerSecond ;
*/

int inittimer(int tickspersecond)
{
	int64_t t;


	if (timerfreq) return 0;	// already installed

	if (!TIMER_GetPlatformTicksInOneSecond(&t)) {
		printf("Failed fetching timer frequency\n");
		return -1;
	}
	timerfreq = t;
	timerticspersec = tickspersecond;
	TIMER_GetPlatformTicks(&t);
	timerlastsample = (int32_t)(t*timerticspersec / timerfreq);

	usertimercallback = NULL;

	return 0;
}

//
// uninittimer() -- shut down timer
//
void uninittimer(void)
{
	if (!timerfreq) return;

	timerfreq=0;
	timerticspersec = 0;
}

//
// sampletimer() -- update totalclock
//
void sampletimer(void)
{
	int64_t i;
	int32_t n;

	if (!timerfreq) return;

	TIMER_GetPlatformTicks(&i);


	n = (int32_t)(i*timerticspersec / timerfreq) - timerlastsample;
	if (n>0) {
		totalclock += n;
		timerlastsample += n;
	}

	if (usertimercallback) for (; n>0; n--) usertimercallback();
}


/*
   getticks() -- returns the windows ticks count
   FCS: This seeems to be only used in the multiplayer code
*/
uint32_t getticks(void)
{
	/* Viper: milliseconds, so timerfreq needn't be set up yet */
	return duke_ticks_ms();
}


//
// gettimerfreq() -- returns the number of ticks per second the timer is configured to generate
//
int gettimerfreq(void)
{
	return timerticspersec;
}



void initkeys(void)
{
    /* does nothing in SDL. Key input handling is set up elsewhere. */
    /* !!! why not here? */
}

void uninitkeys(void)
{
    /* does nothing in SDL. Key input handling is set up elsewhere. */
}


/* Viper: the app's millisecond clock */
int TIMER_GetPlatformTicksInOneSecond(int64_t* t)
{
    *t = 1000;
    return 1;
}

void TIMER_GetPlatformTicks(int64_t* t)
{
    *t = duke_ticks_ms();
}
/* end of display.c ... */
