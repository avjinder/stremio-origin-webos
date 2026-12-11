/* What a radio station is playing now (see nowplaying.h).

   Neither the TV's media pipeline nor the Mac's player hands over a stream's own metadata, so it is read here, apart:
   a station that carries titles answers "Icy-MetaData: 1" with an "icy-metaint: N" header, and then puts a block after
   every N bytes of audio: one byte (its length / 16), then "StreamTitle='Artist - Title';StreamUrl='...';".

   Light on purpose: every 20 s one request reads up to the first block (N is typically 8-32 KB: under a second of
   audio), takes the title and closes; nothing runs while no audio channel plays, and a station that answers without
   icy-metaint is not asked again. HLS radio (an .m3u8) carries its titles in ID3 tags inside its segments: not read. */
#include "core/nowplaying.h"
#include "core/net.h"
#include "core/addons.h"
#include "cJSON.h"
#include <ctype.h>
#include "platform/plat.h"
#include <SDL2/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define EVERY_MS 20000
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static char curUrl[2048], title[256], cover[512]; /* cover: the song's album art, "" while none is known */
static volatile unsigned gen;      /* bumps when the stream followed changes: a reader of an older one stops */
static int running;

typedef struct { long metaint, got; int len, want; unsigned char meta[4081]; int done; } Rd;

static void on_hdr(const char *line, void *ud) { Rd *r = ud;
  if (!strncmp(line, "HTTP/", 5)) r->metaint = 0; /* (a new hop of a redirect: its own headers) */
  else if (!strncasecmp(line, "icy-metaint:", 12)) r->metaint = atol(line + 12); }
static int on_body(const unsigned char *p, size_t n, void *ud) { Rd *r = ud;
  if (!p) return 1; if (r->metaint <= 0) return 0; /* (no titles in this stream) */
  for (size_t i = 0; i < n; i++) {
    if (r->got < r->metaint) { size_t skip = (size_t)(r->metaint - r->got); if (skip > n - i) skip = n - i; r->got += (long)skip; i += skip - 1; continue; }
    if (r->want < 0) { r->want = p[i] * 16; r->len = 0; if (!r->want) { r->done = 1; return 0; } continue; } /* (an empty block: the title has not changed, nothing to say) */
    if (r->len < r->want && r->len < (int)sizeof r->meta - 1) r->meta[r->len++] = p[i];
    if (r->len >= r->want) { r->meta[r->len] = 0; r->done = 1; return 0; } }
  return 1; }

/* the title as UTF-8: most stations send UTF-8, some Latin-1 (taken byte for byte into UTF-8 then) */
static int valid_utf8(const unsigned char *s) { while (*s) { int n = *s < 0x80 ? 0 : (*s >> 5) == 6 ? 1 : (*s >> 4) == 14 ? 2 : (*s >> 3) == 30 ? 3 : -1; if (n < 0) return 0; s++; while (n--) { if ((*s & 0xc0) != 0x80) return 0; s++; } } return 1; }
static void to_utf8(const char *in, char *out, size_t cap) {
  if (valid_utf8((const unsigned char *)in)) { snprintf(out, cap, "%s", in); return; }
  size_t k = 0; for (const unsigned char *p = (const unsigned char *)in; *p && k + 3 < cap; p++) { if (*p < 0x80) out[k++] = (char)*p; else { out[k++] = (char)(0xc0 | (*p >> 6)); out[k++] = (char)(0x80 | (*p & 0x3f)); } } out[k] = 0; }

/* one look: 1 a title (out), 0 the stream had one but empty this time, -1 it carries none (never asked again) */
static int look(const char *url, char *out, size_t cap) {
  Rd *r = calloc(1, sizeof *r); if (!r) return 0; r->want = -1;
  net_pipe_sync(url, "Icy-MetaData: 1", 0, on_hdr, on_body, r, 8);
  int res = r->metaint <= 0 ? -1 : 0;
  if (r->done && r->len) { const char *s = strstr((const char *)r->meta, "StreamTitle='");
    if (s) { s += 13; while (*s == ' ' || *s == '-') s++; /* (" Bush of Ghosts", "- Title": no artist, the title alone) */ const char *e = strstr(s, "';"); if (!e) e = s + strlen(s); char raw[256]; size_t n = (size_t)(e - s); if (n >= sizeof raw) n = sizeof raw - 1; memcpy(raw, s, n); raw[n] = 0;
      while (n && (raw[n - 1] == ' ' || raw[n - 1] == '-')) raw[--n] = 0; /* ("Artist - " with no title) */
      if (raw[0]) { to_utf8(raw, out, cap); res = 1; } } }
  free(r); return res;
}

/* ---- the song's cover: Deezer first (no key, covers up to 1000 px), iTunes Search as the fallback. Taken only when the
   answer's artist is the one the station named: a station's own words ("BBC World Service Online", "MANGORADIO -
   Nachrichten") find nothing rather than someone else's record. Kept in memory: a song that comes back costs nothing */
static void norm(const char *in, char *out, size_t cap) { size_t k = 0; for (const unsigned char *p = (const unsigned char *)in; *p && k + 1 < cap; p++) if (isalnum(*p) || *p >= 0x80) out[k++] = (char)tolower(*p); out[k] = 0; }
/* the station's artist and the answer's are the same: one holds the other, or the answer holds the station's first named
   artist ("Astrality, MNRT, S:NE" on the station, "Astrality" on Deezer) */
static int same_artist(const char *station, const char *found) {
  char a[160], b[160], first[160]; norm(station, a, sizeof a); norm(found, b, sizeof b); if (!a[0] || !b[0]) return 0;
  if (strstr(a, b) || strstr(b, a)) return 1;
  char f[160]; snprintf(f, sizeof f, "%s", station); char *cut = f + strcspn(f, ",&/"); *cut = 0; char *ft = strcasestr(f, " feat"); if (ft) *ft = 0; norm(f, first, sizeof first);
  return strlen(first) >= 3 && strstr(b, first) != NULL; }
static cJSON *get_json(const char *url) { size_t n = 0; int st = 0; unsigned char *b = net_fetch_sync(url, &n, &st, 8000); cJSON *j = st == 200 && b ? cJSON_ParseWithLength((const char *)b, n) : NULL; free(b); return j; }
static int deezer(const char *artist, const char *track, char *out, size_t cap) {
  char q[600], e[1800], url[2000]; snprintf(q, sizeof q, "artist:\"%s\" track:\"%s\"", artist, track); addon_urlenc(q, e, sizeof e);
  snprintf(url, sizeof url, "https://api.deezer.com/search?limit=5&q=%s", e); cJSON *j = get_json(url); int ok = 0; const cJSON *it;
  cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(j, "data")) { const cJSON *ar = cJSON_GetObjectItemCaseSensitive(it, "artist"), *al = cJSON_GetObjectItemCaseSensitive(it, "album");
    const char *an = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(ar, "name")), *cv = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(al, "cover_xl"));
    if (an && cv && *cv && same_artist(artist, an)) { snprintf(out, cap, "%s", cv); ok = 1; break; } }
  cJSON_Delete(j); return ok; }
static int itunes(const char *artist, const char *track, char *out, size_t cap) {
  char q[600], e[1800], url[2000]; snprintf(q, sizeof q, "%s %s", artist, track); addon_urlenc(q, e, sizeof e);
  snprintf(url, sizeof url, "https://itunes.apple.com/search?entity=song&limit=5&term=%s", e); cJSON *j = get_json(url); int ok = 0; const cJSON *it;
  cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(j, "results")) { const char *an = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it, "artistName")), *cv = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it, "artworkUrl100"));
    if (an && cv && *cv && same_artist(artist, an)) { const char *sz = strstr(cv, "100x100bb"); /* (the same picture at 600 px: the size is in its address) */
      if (sz) snprintf(out, cap, "%.*s600x600bb%s", (int)(sz - cv), cv, sz + 9); else snprintf(out, cap, "%s", cv); ok = 1; break; } }
  cJSON_Delete(j); return ok; }
static struct { char key[256], url[512]; } seen[64]; static int seenAt;
static void find_cover(const char *t, char *out, size_t cap) {
  out[0] = 0; const char *sep = strstr(t, " - "); if (!sep) return; /* ("Artist - Title" only: a station's own words have no cover) */
  for (int i = 0; i < 64; i++) if (seen[i].key[0] && !strcmp(seen[i].key, t)) { snprintf(out, cap, "%s", seen[i].url); return; }
  char artist[256], track[256]; snprintf(artist, sizeof artist, "%.*s", (int)(sep - t), t); snprintf(track, sizeof track, "%s", sep + 3);
  char *paren = strstr(track, " ("); char bare[256]; snprintf(bare, sizeof bare, "%s", track); if (paren) bare[paren - track] = 0; /* ("Heroes (live acoustic)": the song's own name finds its record) */
  const char *how = "none";
  if (deezer(artist, track, out, cap) || (paren && deezer(artist, bare, out, cap))) how = "Deezer";
  else if (itunes(artist, track, out, cap) || (paren && itunes(artist, bare, out, cap))) how = "iTunes";
  else out[0] = 0;
  snprintf(seen[seenAt].key, sizeof seen[seenAt].key, "%s", t); snprintf(seen[seenAt].url, sizeof seen[seenAt].url, "%s", out); seenAt = (seenAt + 1) % 64;
  fprintf(stderr, "[nowplaying] cover: %s\n", how);
}
static void *reader(void *a) {
  unsigned g = (unsigned)(uintptr_t)a; plat_thread_background(10); char url[2048];
  pthread_mutex_lock(&mu); snprintf(url, sizeof url, "%s", curUrl); pthread_mutex_unlock(&mu);
  while (gen == g) {
    char t[256] = ""; int r = look(url, t, sizeof t);
    if (gen != g) break;
    if (r < 0) { fprintf(stderr, "[nowplaying] this station sends no titles\n"); break; }
    if (r > 0) { pthread_mutex_lock(&mu); int fresh = strcmp(title, t) != 0; if (fresh) { snprintf(title, sizeof title, "%s", t); fprintf(stderr, "[nowplaying] %s\n", t); } pthread_mutex_unlock(&mu);
      if (fresh) { char cv[512]; find_cover(t, cv, sizeof cv); pthread_mutex_lock(&mu); if (gen == g && !strcmp(title, t)) snprintf(cover, sizeof cover, "%s", cv); pthread_mutex_unlock(&mu); } } /* (its cover, or none: the screen keeps to the name) */
    for (int i = 0; i < EVERY_MS / 250 && gen == g; i++) SDL_Delay(250);
  }
  pthread_mutex_lock(&mu); if (gen == g) running = 0; pthread_mutex_unlock(&mu);
  return NULL;
}

void np_watch(const char *url) {
  const char *u = url && !strncmp(url, "http", 4) && !strcasestr(url, ".m3u8") ? url : "";
  pthread_mutex_lock(&mu); int same = !strcmp(curUrl, u); pthread_mutex_unlock(&mu); if (same) return;
  pthread_mutex_lock(&mu); snprintf(curUrl, sizeof curUrl, "%s", u); title[0] = 0; cover[0] = 0; gen++; running = 0; unsigned g = gen; pthread_mutex_unlock(&mu);
  if (!u[0]) return;
  pthread_t th; if (!pthread_create(&th, NULL, reader, (void *)(uintptr_t)g)) { pthread_detach(th); running = 1; }
}
int np_title(char *out, size_t cap) { pthread_mutex_lock(&mu); int ok = title[0] != 0; if (ok) snprintf(out, cap, "%s", title); pthread_mutex_unlock(&mu); return ok; }
int np_cover(char *out, size_t cap) { pthread_mutex_lock(&mu); int ok = cover[0] != 0; if (ok) snprintf(out, cap, "%s", cover); pthread_mutex_unlock(&mu); return ok; }
