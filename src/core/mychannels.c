/* Your own channels (see mychannels.h). The file:

     [Zee News]                      the name shown (one block per source; names must differ)
     url     = https://.../index.m3u8
     kind    = video                 video | audio: the Video or the Audio tab (All channels shows both)
     live    = yes                   yes | no: a live broadcast, or one to watch from the start
     poster  = https://.../logo.png  optional: the picture on its card
     enabled = yes                   optional: no hides it without deleting it

   "#" or ";" at the start of a line, or " #" after a value, starts a comment. Keys are not case sensitive.

   The app keeps no copy of its own: the file is made into an addon's answers (a manifest, the Video and Audio
   catalogs, each source's meta and stream) as files in the data folder, read like any addon's through file://, and
   added to the addon list of this device only (stremio.c: never sent to the account). The file is looked at every
   2 s; when it changed, the answers are made again in a new folder named after the file's time, so every address
   changes and every cache keyed on them (metadata, catalogs, a line-up) starts over. */
#include "core/mychannels.h"
#include "platform/plat.h"
#include <SDL2/SDL.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MYCH_FORMAT 2 /* bump when the answer files change shape (2: country|genre|type in releaseInfo) */
typedef struct { char name[96], url[2048], poster[512], id[80], country[48], genre[32]; int audio, live, on, line; } Src;

static char srcPath[PATH_MAX], freePath[PATH_MAX], outDir[PATH_MAX];
static time_t seenM, seenFM; static off_t seenS, seenFS; static int seenOk, seenFOk;
static cJSON *entry;           /* the addon as the list carries it, NULL without a file */

static void trim(char *s) { char *a = s; while (isspace((unsigned char)*a)) a++; memmove(s, a, strlen(a) + 1); size_t n = strlen(s); while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0; }
static int yes(const char *v, int def) { if (!*v) return def; return !strcasecmp(v, "yes") || !strcasecmp(v, "true") || !strcasecmp(v, "on") || !strcmp(v, "1"); }

/* the file: SB_CHANNELS, else channels.ini beside the other assets (the package's, or the repo's on the Mac) */
static const char *source(void) {
  if (!srcPath[0]) { const char *e = getenv("SB_CHANNELS"); if (e && *e) { if (e[0] == '~' && getenv("HOME")) snprintf(srcPath, sizeof srcPath, "%s%s", getenv("HOME"), e + 1); else snprintf(srcPath, sizeof srcPath, "%s", e); }
    else snprintf(srcPath, sizeof srcPath, "%s/channels.ini", plat_asset_dir()); }
  return srcPath;
}
static const char *free_source(void) {
  if (!freePath[0]) { const char *e = getenv("SB_FREE_CHANNELS"); if (e && *e) { if (e[0] == '~' && getenv("HOME")) snprintf(freePath, sizeof freePath, "%s%s", getenv("HOME"), e + 1); else snprintf(freePath, sizeof freePath, "%s", e); }
    else snprintf(freePath, sizeof freePath, "%s/freechannels.ini", plat_asset_dir()); }
  return freePath;
}

/* a name's id: its letters, and a hash of the whole name (two names alike in letters stay apart); stable across edits
   of everything else, so a pinned or recent source stays itself */
static void make_id(const char *prefix, const char *name, char *out, size_t cap) {
  char slug[48]; size_t k = 0; int dash = 0;
  for (const char *p = name; *p && k < 36; p++) { unsigned char c = (unsigned char)tolower((unsigned char)*p); if (isalnum(c)) { slug[k++] = (char)c; dash = 0; } else if (!dash && k) { slug[k++] = '-'; dash = 1; } }
  while (k && slug[k - 1] == '-') k--; slug[k] = 0;
  unsigned h = 2166136261u; for (const char *p = name; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
  snprintf(out, cap, "%s%s-%06x", prefix, k ? slug : "source", h & 0xffffff);
}

static int parse(const char *path, const char *idPrefix, Src **out) {
  FILE *f = fopen(path, "r"); if (!f) return -1;
  int n = 0, cap = 64; Src *v = calloc((size_t)cap, sizeof *v); Src *cur = NULL; char line[4096]; int ln = 0;
  while (v && fgets(line, sizeof line, f)) { ln++;
    trim(line); if (!line[0] || line[0] == '#' || line[0] == ';') continue;
    if (line[0] == '[') { char *e = strrchr(line, ']'); if (!e) { fprintf(stderr, "[channels] line %d: a name without its \"]\"\n", ln); cur = NULL; continue; }
      *e = 0; char nm[96]; snprintf(nm, sizeof nm, "%s", line + 1); trim(nm); if (!nm[0]) { cur = NULL; continue; }
      int dup = 0; for (int i = 0; i < n; i++) if (!strcmp(v[i].name, nm)) dup = 1;
      if (dup) { fprintf(stderr, "[channels] line %d: \"%s\" is there twice, the second one left out\n", ln, nm); cur = NULL; continue; }
      if (n == cap) { cap *= 2; Src *g = realloc(v, sizeof *v * (size_t)cap); if (!g) break; v = g; }
      cur = &v[n++]; memset(cur, 0, sizeof *cur); snprintf(cur->name, sizeof cur->name, "%s", nm); cur->live = 1; cur->on = 1; cur->line = ln; make_id(idPrefix, nm, cur->id, sizeof cur->id); continue; }
    char *eq = strchr(line, '='); if (!eq || !cur) continue;
    *eq = 0; char *key = line, *val = eq + 1; trim(key);
    char *c = strstr(val, " #"); if (c) *c = 0; c = strstr(val, "\t#"); if (c) *c = 0; trim(val); /* (a comment after the value) */
    if (!strcasecmp(key, "url")) snprintf(cur->url, sizeof cur->url, "%s", val);
    else if (!strcasecmp(key, "poster") || !strcasecmp(key, "logo")) snprintf(cur->poster, sizeof cur->poster, "%s", val);
    else if (!strcasecmp(key, "kind")) { if (!strcasecmp(val, "audio")) cur->audio = 1; else if (!strcasecmp(val, "video") || !*val) cur->audio = 0; else fprintf(stderr, "[channels] line %d: kind \"%s\" is neither video nor audio: video\n", ln, val); }
    else if (!strcasecmp(key, "live")) cur->live = yes(val, 1);
    else if (!strcasecmp(key, "enabled")) cur->on = yes(val, 1);
    else if (!strcasecmp(key, "country")) snprintf(cur->country, sizeof cur->country, "%s", val);
    else if (!strcasecmp(key, "genre")) snprintf(cur->genre, sizeof cur->genre, "%s", val);
    else fprintf(stderr, "[channels] line %d: \"%s\" is not a setting here (url, kind, live, poster, enabled, country, genre)\n", ln, key);
  }
  fclose(f);
  for (int i = 0; i < n; i++) if (v[i].on && strncmp(v[i].url, "http", 4)) { fprintf(stderr, "[channels] \"%s\" (line %d) has no http(s) url: left out\n", v[i].name, v[i].line); v[i].on = 0; }
  *out = v; return n;
}

static int yt_id(const char *u, char out[12]) {
  const char *p = NULL;
  if ((p = strstr(u, "youtu.be/"))) p += 9; else if ((p = strstr(u, "/live/")) && strstr(u, "youtube.com")) p += 6;
  else if (strstr(u, "youtube.com") && (p = strstr(u, "v="))) p += 2; else return 0;
  int k = 0; while (k < 11 && (isalnum((unsigned char)p[k]) || p[k] == '-' || p[k] == '_')) { out[k] = p[k]; k++; } out[k] = 0; return k == 11;
}

static int mkdirs(const char *d) { char p[PATH_MAX]; snprintf(p, sizeof p, "%s", d); for (char *s = p + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(p, 0755); *s = '/'; } return mkdir(p, 0755) == 0 || errno == EEXIST; }
static void rm_tree(const char *p) { struct stat st; if (lstat(p, &st)) return; if (!S_ISDIR(st.st_mode)) { unlink(p); return; }
  DIR *dd = opendir(p); struct dirent *e; char q[PATH_MAX + 260]; while (dd && (e = readdir(dd))) { if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue; snprintf(q, sizeof q, "%s/%s", p, e->d_name); rm_tree(q); }
  if (dd) closedir(dd); rmdir(p); }
static void clear_dir(const char *d) { DIR *dd = opendir(d); if (!dd) return; struct dirent *e; char p[PATH_MAX + 260]; while ((e = readdir(dd))) { if (e->d_name[0] == '.') continue; snprintf(p, sizeof p, "%s/%s", d, e->d_name); unlink(p); } closedir(dd); }
static int put(const char *rel, cJSON *j) { /* takes j */
  char p[PATH_MAX + 200]; snprintf(p, sizeof p, "%s/%s", outDir, rel); char *s = cJSON_PrintUnformatted(j); cJSON_Delete(j); if (!s) return 0;
  FILE *f = fopen(p, "w"); int ok = f && fputs(s, f) >= 0; if (f && fclose(f)) ok = 0; free(s); return ok;
}
static cJSON *meta_of(const Src *s) {
  cJSON *m = cJSON_CreateObject(); cJSON_AddStringToObject(m, "id", s->id); cJSON_AddStringToObject(m, "type", "tv"); cJSON_AddStringToObject(m, "name", s->name);
  char d[64]; snprintf(d, sizeof d, "%s \xc2\xb7 %s", s->audio ? "Audio" : "Video", s->live ? "Live" : "On demand"); cJSON_AddStringToObject(m, "description", d);
  if (s->country[0] || s->genre[0]) {
    char ri[96]; const char *tp = s->audio ? "Audio" : s->live ? "Live TV" : "VOD";
    snprintf(ri, sizeof ri, "%s|%s|%s", s->country, s->genre, tp);
    cJSON_AddStringToObject(m, "releaseInfo", ri);
  }
  if (s->poster[0]) { cJSON_AddStringToObject(m, "poster", s->poster); cJSON_AddStringToObject(m, "logo", s->poster); cJSON_AddStringToObject(m, "posterShape", "square"); }
  return m;
}

/* the answers made again from the files; the addon entry with them (NULL: no file, or nothing in it) */
static void emit_src(const Src *s, const char *addonName, cJSON *catArr, int *bad) {
  cJSON_AddItemToArray(catArr, meta_of(s));
  char rel[160]; cJSON *mw = cJSON_CreateObject(); cJSON_AddItemToObject(mw, "meta", meta_of(s)); snprintf(rel, sizeof rel, "meta/tv/%s.json", s->id); *bad += !put(rel, mw);
  cJSON *st = cJSON_CreateObject(), *arr = cJSON_AddArrayToObject(st, "streams"), *o = cJSON_CreateObject(); char yt[12], title[160];
  if (yt_id(s->url, yt)) cJSON_AddStringToObject(o, "ytId", yt); else cJSON_AddStringToObject(o, "url", s->url);
  cJSON_AddStringToObject(o, "name", addonName); snprintf(title, sizeof title, "%s\n%s", s->name, s->live ? "Live" : "On demand"); cJSON_AddStringToObject(o, "title", title);
  cJSON_AddItemToArray(arr, o); snprintf(rel, sizeof rel, "stream/tv/%s.json", s->id); *bad += !put(rel, st);
}

static void rebuild(void) {
  Src *v = NULL; int n = parse(source(), "mylivetv_", &v);
  Src *fv = NULL; int fn = parse(free_source(), "mylivetv_free_", &fv);
  cJSON_Delete(entry); entry = NULL;
  if (n < 0 && fn < 0) { free(v); free(fv); return; } /* (no file: no addon) */
  int nv = 0, na = 0, nf = 0, off = 0, foff = 0, bad = 0;
  for (int i = 0; i < n; i++) { if (!v[i].on) off++; else if (v[i].audio) na++; else nv++; }
  for (int i = 0; i < fn; i++) { if (!fv[i].on) foff++; else nf++; }
  if (!nv && !na && !nf) { free(v); free(fv); fprintf(stderr, "[channels] %s: no source to show (%d hidden)\n", source(), off + foff); return; }
  char root[PATH_MAX]; snprintf(root, sizeof root, "%s/mychannels", plat_data_dir()); mkdirs(root);
  snprintf(outDir, sizeof outDir, "%s/f%d_v%ld_%ld_%ld_%ld", root, MYCH_FORMAT, (long)seenM, (long)seenS, (long)seenFM, (long)seenFS); /* (the format in the name: a build that writes more fields makes them again) */
  char manPath[PATH_MAX + 32]; snprintf(manPath, sizeof manPath, "%s/manifest.json", outDir);
  struct stat mst;
  cJSON *man = cJSON_CreateObject(); cJSON_AddStringToObject(man, "id", MYCH_ADDON_ID); cJSON_AddStringToObject(man, "version", "1.0.0"); cJSON_AddStringToObject(man, "name", "My channels");
  cJSON_AddStringToObject(man, "description", "Your own video and audio sources, from channels.ini and freechannels.ini on this device.");
  { cJSON *r = cJSON_AddArrayToObject(man, "resources"); cJSON_AddItemToArray(r, cJSON_CreateString("catalog")); cJSON_AddItemToArray(r, cJSON_CreateString("meta")); cJSON_AddItemToArray(r, cJSON_CreateString("stream")); }
  { cJSON *t = cJSON_AddArrayToObject(man, "types"); cJSON_AddItemToArray(t, cJSON_CreateString("tv")); cJSON *p = cJSON_AddArrayToObject(man, "idPrefixes"); cJSON_AddItemToArray(p, cJSON_CreateString("mylivetv_")); }
  cJSON *cats = cJSON_AddArrayToObject(man, "catalogs"); /* only the kinds there are: an empty tab helps no one */
  if (nv) { cJSON *c = cJSON_CreateObject(); cJSON_AddStringToObject(c, "type", "tv"); cJSON_AddStringToObject(c, "id", "mylivetv-video"); cJSON_AddStringToObject(c, "name", "Video"); cJSON_AddItemToArray(cats, c); }
  if (na) { cJSON *c = cJSON_CreateObject(); cJSON_AddStringToObject(c, "type", "tv"); cJSON_AddStringToObject(c, "id", "mylivetv-audio"); cJSON_AddStringToObject(c, "name", "Audio"); cJSON_AddItemToArray(cats, c); }
  if (nf) { cJSON *c = cJSON_CreateObject(); cJSON_AddStringToObject(c, "type", "tv"); cJSON_AddStringToObject(c, "id", "mylivetv-free"); cJSON_AddStringToObject(c, "name", "Free Channels"); cJSON_AddItemToArray(cats, c); }
  if (stat(manPath, &mst) != 0) {
    DIR *dd = opendir(root); struct dirent *e; char p[PATH_MAX + 260];
    while (dd && (e = readdir(dd))) { if (e->d_name[0] == '.') continue; snprintf(p, sizeof p, "%s/%s", root, e->d_name); if (strcmp(p, outDir)) rm_tree(p); }
    if (dd) closedir(dd);
    static const char *const SUB[] = { "catalog/tv", "meta/tv", "stream/tv" }; char d[PATH_MAX + 32];
    for (int i = 0; i < 3; i++) { snprintf(d, sizeof d, "%s/%s", outDir, SUB[i]); mkdirs(d); clear_dir(d); }
    cJSON *cv = cJSON_CreateArray(), *ca = cJSON_CreateArray(), *cf = cJSON_CreateArray();
    for (int i = 0; i < n; i++) if (v[i].on) emit_src(&v[i], "My channels", v[i].audio ? ca : cv, &bad);
    for (int i = 0; i < fn; i++) if (fv[i].on) emit_src(&fv[i], "Free Channels", cf, &bad);
    { cJSON *w = cJSON_CreateObject(); cJSON_AddItemToObject(w, "metas", cv); cJSON_AddNumberToObject(w, "cacheMaxAge", 0); bad += !put("catalog/tv/mylivetv-video.json", w); }
    { cJSON *w = cJSON_CreateObject(); cJSON_AddItemToObject(w, "metas", ca); cJSON_AddNumberToObject(w, "cacheMaxAge", 0); bad += !put("catalog/tv/mylivetv-audio.json", w); }
    { cJSON *w = cJSON_CreateObject(); cJSON_AddItemToObject(w, "metas", cf); cJSON_AddNumberToObject(w, "cacheMaxAge", 0); bad += !put("catalog/tv/mylivetv-free.json", w); }
    bad += !put("manifest.json", cJSON_Duplicate(man, 1));
    if (bad) fprintf(stderr, "[channels] %d answer file(s) could not be written in %s\n", bad, outDir);
  }
  free(v); free(fv);
  /* the address: the folder (spaces and the like escaped, as a URL wants them), and the file's time, so the caches start over */
  char url[PATH_MAX * 3 + 64]; size_t k = 0; k += (size_t)snprintf(url, sizeof url, "file://");
  for (const char *p = outDir; *p && k + 4 < sizeof url; p++) { unsigned char c = (unsigned char)*p; if (isalnum(c) || strchr("/._-~", c)) url[k++] = (char)c; else k += (size_t)snprintf(url + k, sizeof url - k, "%%%02X", c); }
  snprintf(url + k, sizeof url - k, "/manifest.json"); /* (the version is in the folder: see above) */
  entry = cJSON_CreateObject(); cJSON_AddStringToObject(entry, "transportUrl", url); cJSON_AddItemToObject(entry, "manifest", man); cJSON_AddItemToObject(entry, "flags", cJSON_CreateObject());
  fprintf(stderr, "[channels] %s: %d video, %d audio, %d free channels (%d hidden)\n", source(), nv, na, nf, off + foff);
}

static int changed(void) {
  struct stat st, fst;
  int ok = stat(source(), &st) == 0, fok = stat(free_source(), &fst) == 0;
  time_t m = ok ? st.st_mtime : 0, fm = fok ? fst.st_mtime : 0;
  off_t s = ok ? st.st_size : 0, fs = fok ? fst.st_size : 0;
  if (ok == seenOk && m == seenM && s == seenS && fok == seenFOk && fm == seenFM && fs == seenFS) return 0;
  seenOk = ok; seenM = m; seenS = s; seenFOk = fok; seenFM = fm; seenFS = fs; return 1;
}
const cJSON *mych_addon(void) { static int first = 1; if (first) { first = 0; changed(); rebuild(); } return entry; }
int mych_pump(void) {
  static Uint32 at; Uint32 now = SDL_GetTicks(); if (now - at < 2000) return 0; at = now;
  mych_addon(); if (!changed()) return 0;
  fprintf(stderr, "[channels] %s changed: made again\n", source()); rebuild(); return 1;
}
