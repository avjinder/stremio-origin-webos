/* The memory bar: a slim strip of the app's memory and its trend (Settings > About, or SB_MEMBAR=1) */
#ifndef SB_MEMBAR_H
#define SB_MEMBAR_H
int  membar_on(void);
void membar_draw(void);   /* over everything, when on (it samples itself every 2 s) */
#endif
