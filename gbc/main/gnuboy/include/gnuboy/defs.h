


#ifndef __DEFS_H__
#define __DEFS_H__

/* Viper: the ESP32-S3 and the simulator's hosts are little-endian. Here
   rather than on the compiler's command line, which the simulator doesn't
   take from the app's CMakeLists.txt. */
#ifndef IS_LITTLE_ENDIAN
#define IS_LITTLE_ENDIAN
#endif



#ifdef IS_LITTLE_ENDIAN
#define LO 0
#define HI 1
#else
#define LO 1
#define HI 0
#endif


typedef unsigned char byte;

typedef unsigned char un8;
typedef unsigned short un16;
typedef unsigned int un32;

typedef signed char n8;
typedef signed short n16;
typedef signed int n32;

typedef un16 word;
typedef word addr;





#endif

