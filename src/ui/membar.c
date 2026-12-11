/* The memory bar (Settings > About > Memory bar, or SB_MEMBAR=1): a slim strip in a bottom corner, over everything,
   for watching the app's memory over a session. Every 2 s it reads the app's RAM, the TV's free memory, the pictures
   and the GPU's textures; it keeps the last 5 minutes of the app's RAM for a trend line and its growth a minute, and
   the peak since the bar came on. Its colour follows the memory guard's levels in main.c (30 % / 40 % of the TV's RAM),
   so a leak shows as a line that keeps climbing and a bar that turns amber, then red, before the TV ends the app. */
#include "ui/membar.h"
#include "ui/gfx.h"
#include "ui/text.h"
#include "ui/img.h"
#include "core/app.h"
#include "core/store.h"
#include "screens/player.h"
#include "platform/plat.h"
#include "platform/mem.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MB_N 150           /* samples kept: 150 x 2 s = 5 minutes */
#define MB_EVERY 2000      /* ms between samples */
static int rssH[MB_N], hN, hI; static Uint32 hAt[MB_N];
static int rss = -1, swp = -1, freeMb = -1, pics, picsMax, peak, base = -1; static long texB;
static Uint32 sampleAt; static int wasOn;

int membar_on(void) { static int env = -1; if (env < 0) env = getenv("SB_MEMBAR") != NULL; return env || !strcmp(store_get("memBar", "false"), "true"); }

static void sample(Uint32 now) {
  plat_mem_self(&rss, &swp); freeMb = plat_mem_free_mb(); pics = img_used_mb(); picsMax = img_budget_mb();
  long pb; int tn; gfx_mem(&texB, &tn, &pb);
  if (rss < 0) return;
  if (base < 0) base = rss;
  if (rss > peak) peak = rss;
  rssH[hI] = rss; hAt[hI] = now; hI = (hI + 1) % MB_N; if (hN < MB_N) hN++;
}
/* MB a minute over the samples kept (oldest to newest); 0 until there is half a minute of them */
static float growth(void) {
  if (hN < 2) return 0; int o = hN < MB_N ? 0 : hI, l = (hI + MB_N - 1) % MB_N;
  float mins = (hAt[l] - hAt[o]) / 60000.0f; return mins < 0.5f ? 0 : (rssH[l] - rssH[o]) / mins;
}

void membar_draw(void) {
  if (!membar_on()) { wasOn = 0; return; }
  Uint32 now = SDL_GetTicks();
  if (!wasOn) { wasOn = 1; hN = hI = 0; peak = 0; base = -1; sampleAt = 0; } /* (switched on: a fresh baseline) */
  if (!sampleAt || now - sampleAt >= MB_EVERY) { sampleAt = now; sample(now); }

  int tot = plat_mem_total_mb();
  uint32_t lvl = WHITE_A(240);   /* the memory guard's levels: amber past 30 % of the TV's RAM, red past 40 % */
  if (tot > 0 && rss > tot * 40 / 100) lvl = RGB(255, 96, 86); else if (tot > 0 && rss > tot * 30 / 100) lvl = RGB(255, 186, 72);

  char a[64], b[200]; float g = growth();
  if (tot > 0) snprintf(a, sizeof a, "RAM %d / %d MB", rss, tot); else snprintf(a, sizeof a, "RAM %d MB", rss);
  int n = snprintf(b, sizeof b, "peak %d · %+d since on · %+.1f MB/min · TV free %d MB · pictures %d/%d · GPU %ld MB",
                   peak, base >= 0 ? rss - base : 0, g, freeMb, pics, picsMax, texB >> 20);
  if (swp > 0 && n > 0 && (size_t)n < sizeof b) snprintf(b + n, sizeof b - n, " · swap %d", swp);

  const float H = 52, PAD = 18, GW = 150, GAP = 16, px = 19;
  float wa = text_width(a, px, 700, 0), wb = text_width(b, px, 500, 0);
  float W = PAD + wa + GAP + wb + GAP + GW + PAD; if (W > SB_W - 80) W = SB_W - 80;
  int rtl = app_rtl();
  float x = rtl ? 40 : SB_W - 40 - W, y = SB_H - 40 - H;
  if (player_open()) y = 40; /* (in the player: the top, away from its seek bar) */
  gfx_rrect(x, y, W, H, H / 2, RGBA(8, 8, 12, 220)); gfx_ring(x, y, W, H, H / 2, 1, WHITE_A(36));
  float ty = y + (H - px) / 2 - 2;
  text_draw(a, x + PAD, ty, px, 700, lvl, 0, 0, ALIGN_LEFT);
  text_draw(b, x + PAD + wa + GAP, ty, px, 500, WHITE_A(170), 0, W - (PAD + wa + GAP) - GAP - GW - PAD, ALIGN_LEFT);

  /* the trend: the app's RAM over the last 5 minutes, scaled between its own low and high (at least 16 MB apart) */
  float gx = x + W - PAD - GW, gy = y + 10, gh = H - 20;
  gfx_rect(gx, gy, GW, gh, WHITE_A(14));
  if (hN > 1) { int lo = 1 << 30, hi = 0, o = hN < MB_N ? 0 : hI;
    for (int i = 0; i < hN; i++) { int v = rssH[(o + i) % MB_N]; if (v < lo) lo = v; if (v > hi) hi = v; }
    if (hi - lo < 16) { int mid = (hi + lo) / 2; lo = mid - 8; hi = mid + 8; }
    float bw = GW / MB_N;
    for (int i = 0; i < hN; i++) { int v = rssH[(o + i) % MB_N]; float k = (float)(v - lo) / (hi - lo), bh = 2 + k * (gh - 2);
      gfx_rect(gx + (MB_N - hN + i) * bw, gy + gh - bh, bw, bh, i == hN - 1 ? lvl : acc_a(0.7f)); } }
}
