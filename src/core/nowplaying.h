/* What a radio station is playing now: the title its stream carries (Shoutcast / Icecast "StreamTitle", usually
   "Artist - Title"), read in the background while an audio channel plays. */
#ifndef SB_NOWPLAYING_H
#define SB_NOWPLAYING_H
#include <stddef.h>
void np_watch(const char *url);           /* every frame from the drawing thread: the stream to follow, NULL for none */
int  np_title(char *out, size_t cap);     /* 1 with the title now (UTF-8), 0 when the station gives none (yet) */
int  np_cover(char *out, size_t cap);     /* 1 with the song's album art (an image address: Deezer, else iTunes), 0 when none was found */
#endif
