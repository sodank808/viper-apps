#ifndef _GAME_H_
#define _GAME_H_


//extern uint8_t  game_dir[512];
char * getgamedir();
int gametextpal(int x,int y,char  *t,uint8_t  s,uint8_t  p);
/* Viper: the game's main(), which the app runs on a thread of its own */
int duke_main(int argc,char  **argv);

#endif  // include-once header.

