/* Your own channels: a file you edit (assets/channels.ini, or the file SB_CHANNELS names), offered as an addon of this
   device only. Each source has a name, a url, a kind (video / audio: the Video and Audio tabs of All channels), whether
   it is live, and a poster. The file is looked at every few seconds; an edit shows in Live TV by itself. */
#ifndef SB_MYCHANNELS_H
#define SB_MYCHANNELS_H
#include "cJSON.h"

#define MYCH_ADDON_ID "local.mylivetv"

const cJSON *mych_addon(void);  /* the addon entry ({transportUrl, manifest, flags}) for the channels now, NULL when there is no file */
int  mych_pump(void);           /* call every frame: 1 when the file changed and the channels were made again */
#endif
