/*
 * test_jumper.c - JUMPER, played on a PC.   SOC3050 project 20
 *
 * Compiles the REAL game (../jumper.c, ../screens.c) and the REAL display
 * driver (../../_lib/oled.c) with plain gcc.  Replaced: the I2C bus (a stub
 * that only counts) and the platform hooks (recorded and checked).
 *
 * Two pilots drive the stick through the game's own peek:
 *   the AUTOPILOT   aims for the highest solid platform it can reach
 *   the SABOTEUR    aims for the emptiest column - to fall on purpose, so the
 *                   revive offer can be tested
 *
 * Every run is deterministic: same tick for A, same pilots, same tower.
 * Writes ASCII screenshots to host/out/ and exits non-zero on any failure.
 *
 *   host/run.sh   or   host\run.bat
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jumper.h"
#include "i2c.h"
#include "proto.h"
#include "mirror.h"

/* ---- a fake SSD1306 on the fake bus ---------------------------------------------
 * It obeys the window commands (0x21 column range, 0x22 page range) and the
 * horizontal addressing the driver set up, exactly as the panel does.  After
 * every flush its RAM must equal the framebuffer - that is the test that the
 * changed-runs-only flush leaves nothing stale on the screen.                */
static uint8_t  panel[OLED_PAGES][OLED_W];
static int      wc0, wc1 = OLED_W - 1, wp0, wp1 = OLED_PAGES - 1, cc, cp;
static unsigned long wire_bytes;

int i2c_write_read(uint8_t a, const uint8_t *w, size_t wn, uint8_t *r, size_t rn)
{
    (void)a; (void)r; (void)rn;
    wire_bytes += 2 + wn;                         /* address + data + start/stop, roughly */
    if (wn && w[0] == 0x00) {                     /* commands */
        for (size_t i = 1; i < wn; i++) {
            if (w[i] == 0x21 && i + 2 < wn) { wc0 = w[i + 1]; wc1 = w[i + 2]; cc = wc0; i += 2; }
            else if (w[i] == 0x22 && i + 2 < wn) { wp0 = w[i + 1]; wp1 = w[i + 2]; cp = wp0; i += 2; }
        }
    } else if (wn && w[0] == 0x40) {              /* pixels */
        for (size_t i = 1; i < wn; i++) {
            panel[cp][cc] = w[i];
            if (++cc > wc1) { cc = wc0; if (++cp > wp1) { cp = wp0; } }
        }
    }
    return I2C_OK;
}

static int panel_matches(void)
{
    for (int p = 0; p < OLED_PAGES; p++) {
        if (memcmp(panel[p], oled_page(p), OLED_W) != 0) { return 0; }
    }
    return 1;
}
void i2c_init(void) {}
int  i2c_probe(uint8_t a) { (void)a; return I2C_OK; }

static long sfx_count[SFX_COUNT];
void sfx(int id) { if (id >= 0 && id < SFX_COUNT) { sfx_count[id]++; } }

static int     coin_events, revive_events, run_events, wallet_events;
static int     last_revive_cost, last_run_coins, last_run_revives;
static int32_t last_coin_bank, last_run_score;
void on_coin(int run, int32_t bank)            { (void)run; coin_events++; last_coin_bank = bank; }
void on_revive(int cost, int32_t bank, int n)  { (void)bank; (void)n; revive_events++; last_revive_cost = cost; }
void on_run_over(int32_t s, int c, int r, int h) { (void)h; run_events++; last_run_score = s; last_run_coins = c; last_run_revives = r; }
void on_wallet(int32_t bank, int32_t high)     { (void)bank; (void)high; wallet_events++; }

/* ---- checks ----------------------------------------------------------------- */
static int failures;
#define CHECK(cond, ...) do { \
    if (cond) { printf("  ok    "); } else { printf("  FAIL  "); failures++; } \
    printf(__VA_ARGS__); printf("\n"); } while (0)

static void shot(const char *name)
{
    char path[128];
    snprintf(path, sizeof path, "out/%s.txt", name);
    FILE *f = fopen(path, "w");
    if (!f) { return; }
    for (int y = 0; y < OLED_H; y += 2) {
        for (int x = 0; x < OLED_W; x++) {
            int t = oled_get(x, y), b = oled_get(x, y + 1);
            fputc(t && b ? ':' : t ? '\'' : b ? '.' : ' ', f);
        }
        fputc('\n', f);
    }
    fclose(f);
}

/* ---- pilots ------------------------------------------------------------------ */
#define G 17

static int wrap_dx(int dx)                 /* the shortest way round the field */
{
    while (dx >  FIELD_W / 2) { dx -= FIELD_W; }
    while (dx < -FIELD_W / 2) { dx += FIELD_W; }
    return dx;
}

static int stick_to(int dx)
{
    int s = dx * 14;
    return s > 100 ? 100 : s < -100 ? -100 : s;
}

static int solid(const plat_view_t *p) { return p->type != PT_BREAK && !p->broken; }

static int autopilot(void)
{
    world_peek_t w;
    world_peek(&w);
    int apex = w.alt + (w.vy > 0 ? (w.vy * w.vy) / (2 * G) / 1024 : 0);
    const plat_view_t *best = 0;
    for (int i = 0; i < w.nplat; i++) {
        const plat_view_t *p = &w.plat[i];
        if (!solid(p) || p->alt > apex - 2 || p->alt < w.cam - OLED_H + 2) { continue; }
        if (w.vy < 0 && p->alt > w.alt) { continue; }     /* already missed it */
        if (!best || p->alt > best->alt) { best = p; }
    }
    if (!best) { return 0; }
    return stick_to(wrap_dx(best->x + best->w / 2 - (w.x + 4)));
}

static int saboteur(void)
{
    world_peek_t w;
    world_peek(&w);
    int best_x = 0, best_cost = 1 << 30;
    for (int x = 0; x < FIELD_W; x += 2) {                /* the emptiest column */
        int cost = 0;
        for (int i = 0; i < w.nplat; i++) {
            const plat_view_t *p = &w.plat[i];
            if (p->alt <= w.alt + 40 && x + 8 > p->x - 4 && x < p->x + p->w + 4) { cost += 100 + p->alt; }
        }
        if (cost < best_cost) { best_cost = cost; best_x = x; }
    }
    return stick_to(wrap_dx(best_x - w.x));
}

/* ---- driving ----------------------------------------------------------------- */
static pad_t pad;
static void tick(int x, uint8_t pressed)
{
    pad.x = (int16_t)x;  pad.y = 0;  pad.knob = 500;  /* level 3 */
    pad.pressed = pressed;  pad.down = pressed;  pad.adc_ok = 1;
    jumper_step(&pad);
}

static void press(uint8_t b) { tick(0, b); }

/* Climb with the autopilot for up to n ticks; check reachability on the way. */
static int max_solid_gap;
static int climb(int n, int stop_at_bank)
{
    for (int i = 0; i < n && jumper_state() == JS_PLAY; i++) {
        tick(autopilot(), 0);
        world_peek_t w;
        world_peek(&w);
        int alts[16], k = 0;
        for (int j = 0; j < w.nplat; j++) {
            if (w.plat[j].type != PT_BREAK) { alts[k++] = w.plat[j].alt; }
        }
        for (int a = 1; a < k; a++) {                 /* insertion sort */
            int v = alts[a], b = a - 1;
            while (b >= 0 && alts[b] > v) { alts[b + 1] = alts[b]; b--; }
            alts[b + 1] = v;
        }
        for (int a = 1; a < k; a++) {
            if (alts[a] - alts[a - 1] > max_solid_gap) { max_solid_gap = alts[a] - alts[a - 1]; }
        }
        if (stop_at_bank && jumper_bank() >= stop_at_bank) { return i; }
    }
    return n;
}

static int fall_on_purpose(int n)
{
    int i;
    for (i = 0; i < n && jumper_state() == JS_PLAY; i++) { tick(saboteur(), 0); }
    return i;
}

static void wait_ticks(int n) { for (int i = 0; i < n; i++) { tick(0, 0); } }

static int32_t play_fixed(int start_tick, int ticks)
{
    jumper_init();
    wait_ticks(start_tick);
    press(PAD_A);
    climb(ticks, 0);
    return world_score();
}

int main(void)
{
    char line[64];
    printf("JUMPER host test\n\n");

    /* 1. The menu, then a long climb */
    jumper_init();
    jumper_draw();
    shot("menu");
    wait_ticks(7);
    press(PAD_A);
    CHECK(jumper_state() == JS_PLAY, "A in the menu starts a run");
    int t = climb(90 * TICK_HZ, 0);
    jumper_draw();
    shot("play");
    printf("        autopilot: %d ticks, score %ld, coins %d, bank %ld\n",
           t, (long)world_score(), world_coins(), (long)jumper_bank());
    CHECK(world_score() > 500, "the autopilot climbs (score %ld > 500)", (long)world_score());
    CHECK(world_coins() > 0, "coins are collected (%d)", world_coins());
    CHECK(jumper_bank() == world_coins(), "every coin went into the bank (%ld == %d)", (long)jumper_bank(), world_coins());
    CHECK(coin_events > 0 && last_coin_bank == jumper_bank(), "$COIN reported, last bank %ld", (long)last_coin_bank);
    CHECK(max_solid_gap <= 26, "no solid gap over 26 px (largest %d) - always reachable", max_solid_gap);
    CHECK(sfx_count[SFX_JUMP] > 50, "it bounced (%ld jump sounds)", sfx_count[SFX_JUMP]);

    /* 2. Fall with enough coins: the revive offer, accepted */
    if (jumper_bank() < REVIVE_BASE) {
        printf("        (topping up: climbing until the bank holds %d)\n", REVIVE_BASE);
        climb(120 * TICK_HZ, REVIVE_BASE);
    }
    int32_t bank0 = jumper_bank();
    fall_on_purpose(30 * TICK_HZ);
    jumper_draw();
    shot("revive");
    CHECK(jumper_state() == JS_REVIVE, "falling with %ld coins offers a revive", (long)bank0);
    CHECK(jumper_revive_cost() == REVIVE_BASE, "the first revive costs %d", REVIVE_BASE);
    press(PAD_A);                                    /* too early: ignored */
    CHECK(jumper_state() == JS_REVIVE, "A in the first 0.25 s is ignored");
    wait_ticks(TICK_HZ / 4);
    press(PAD_A);
    CHECK(jumper_state() == JS_PLAY, "A accepts the revive");
    CHECK(jumper_bank() == bank0 - REVIVE_BASE, "the bank paid %d (%ld -> %ld)", REVIVE_BASE, (long)bank0, (long)jumper_bank());
    CHECK(revive_events == 1 && last_revive_cost == REVIVE_BASE, "$REVIVE reported with cost %d", last_revive_cost);
    CHECK(jumper_revive_cost() == 2 * REVIVE_BASE, "the next revive costs double: %d", jumper_revive_cost());
    int32_t s_before = world_score();
    climb(3 * TICK_HZ, 0);
    CHECK(jumper_state() == JS_PLAY, "the rescue platform catches the climber (still playing after 3 s)");
    (void)s_before;

    /* 3. Fall again, decline */
    jumper_command("$BANK,500*00");                  /* bad checksum and mid-run */
    fall_on_purpose(30 * TICK_HZ);
    if (jumper_state() == JS_REVIVE) {
        wait_ticks(TICK_HZ / 4);
        press(PAD_B);
        CHECK(jumper_state() == JS_OVER, "B declines the revive: game over");
    } else {
        CHECK(jumper_state() == JS_OVER, "too few coins for %d: straight to game over", jumper_revive_cost());
    }
    jumper_draw();
    shot("over");
    CHECK(run_events == 1 && last_run_revives == 1, "$RUN reported: score %ld, %d coins, %d revive",
          (long)last_run_score, last_run_coins, last_run_revives);

    /* 4. The station's $BANK */
    jumper_frame(line, sizeof line, "BANK,123");
    CHECK(jumper_command(line) && jumper_bank() == 123, "%s restores the bank to 123", line);
    CHECK(!jumper_command("$BANK,999*00"), "a bad checksum is not ours");
    CHECK(jumper_bank() == 123, "...and leaves the bank alone");

    /* 5. Mid-run $BANK refused; no coins means no revive; timeout declines */
    wait_ticks(TICK_HZ);
    press(PAD_A);                                    /* again */
    jumper_frame(line, sizeof line, "BANK,9");
    jumper_command(line);
    CHECK(jumper_bank() == 123, "$BANK is refused during a run");
    fall_on_purpose(30 * TICK_HZ);
    CHECK(jumper_state() == JS_REVIVE, "revive offered (bank %ld)", (long)jumper_bank());
    wait_ticks(REVIVE_TICKS + 2);
    CHECK(jumper_state() == JS_OVER, "no answer in 5 s declines");

    wait_ticks(TICK_HZ);
    jumper_frame(line, sizeof line, "BANK,0");
    jumper_command(line);
    press(PAD_A);
    int over0 = run_events;
    fall_on_purpose(30 * TICK_HZ);
    CHECK(jumper_state() == JS_OVER && run_events == over0 + 1, "an empty bank falls straight to game over");
    CHECK(sfx_count[SFX_DENY] >= 1, "...with the 'denied' sound");

    /* 6. The OLED: changed runs only, and never a stale pixel */
    {
        oled_invalidate();
        jumper_init();
        wait_ticks(3);
        press(PAD_A);
        int bad = 0, frames = 0;
        unsigned long most = 0;
        wire_bytes = 0;
        oled_flush();                             /* the full first frame */
        unsigned long full = wire_bytes;
        wire_bytes = 0;
        for (int i = 0; i < 20 * TICK_HZ && jumper_state() == JS_PLAY; i++) {
            unsigned long before = wire_bytes;
            tick(autopilot(), 0);
            jumper_draw();
            oled_flush();
            if (!panel_matches()) { bad++; }
            if (wire_bytes - before > most) { most = wire_bytes - before; }
            frames++;
        }
        unsigned long avg = frames ? wire_bytes / (unsigned long)frames : 0;
        printf("        OLED bytes per frame: average %lu, worst %lu (a full screen is %lu)\n", avg, most, full);
        printf("        at 1 MHz (~9 us a byte): average %.1f ms, worst %.1f ms per frame\n", avg * 9e-3, most * 9e-3);
        CHECK(frames > 100 && bad == 0, "the panel equals the framebuffer after every one of %d flushes", frames);
        CHECK(avg * 9 < 10000, "an average frame fits in a 10 ms tick at 1 MHz (%lu bytes)", avg);
    }

    /* 7. The station's mirror: whole frames only, at the line's real speed.
     * A decoder written like station.py's Oled class collects $FB segments
     * and shows a picture at each $FBEND.  Every picture shown must equal a
     * frame the game really drew (all drawn frames are hashed). */
    for (int baud_i = 0; baud_i < 2; baud_i++) {
        static const long bauds[2] = { 115200, 921600 };
        static uint32_t drawn[60000];
        int ndrawn = 0, pictures = 0, torn = 0;
        uint8_t back[OLED_PAGES][OLED_W], shown_pic[OLED_PAGES][OLED_W];
        memset(back, 0, sizeof back);
        char mline[MIRROR_FRAME_MAX], lbuf[32];
        jumper_frame(lbuf, sizeof lbuf, "MIRROR,1");
        uint32_t now_ms = 100000u * (uint32_t)(baud_i + 1);
        mirror_frame(lbuf, now_ms);
        jumper_init(); wait_ticks(3); press(PAD_A);
        double budget = 0;
        for (int i = 0; i < 15 * TICK_HZ && jumper_state() == JS_PLAY; i++) {
            tick(autopilot(), 0);
            jumper_draw();
            oled_flush();
            uint32_t h = 2166136261u;                /* hash the frame drawn */
            for (int p = 0; p < OLED_PAGES; p++)
                for (int x = 0; x < OLED_W; x++) h = (h ^ oled_page(p)[x]) * 16777619u;
            if (ndrawn < 60000) { drawn[ndrawn++] = h; }
            now_ms += TICK_MS;
            if (i % 50 == 0) { mirror_frame(lbuf, now_ms); }    /* the station's keep-alive */
            budget += bauds[baud_i] / 10.0 * TICK_MS / 1000.0;   /* bytes this tick */
            while (budget >= MIRROR_FRAME_MAX) {
                size_t n = mirror_next(mline, sizeof mline, now_ms);
                if (n == 0) { break; }
                budget -= (double)n;
                const char *body; size_t len;
                char tmp[MIRROR_FRAME_MAX];
                memcpy(tmp, mline, n); tmp[n] = 0;
                char *nl = strchr(tmp, '\n'); if (nl) { *nl = 0; }
                if (proto_check(tmp, &body, &len) != PROTO_OK) { torn++; continue; }
                if (len == 5 && strncmp(body, "FBEND", 5) == 0) {
                    memcpy(shown_pic, back, sizeof back);
                    uint32_t g = 2166136261u;
                    for (int p = 0; p < OLED_PAGES; p++)
                        for (int x = 0; x < OLED_W; x++) g = (g ^ shown_pic[p][x]) * 16777619u;
                    int found = 0;
                    for (int k = ndrawn - 1; k >= 0 && !found; k--) { found = drawn[k] == g; }
                    if (!found) { torn++; }
                    pictures++;
                } else {
                    unsigned pg, col; int off = 0;
                    if (sscanf(body, "FB,%u,%u,%n", &pg, &col, &off) == 2 && pg < 8 && col + 32 <= 128) {
                        for (int b = 0; b < 32; b++) {
                            unsigned v; sscanf(body + off + 2 * b, "%2x", &v);
                            back[pg][col + b] = (uint8_t)v;
                        }
                    }
                }
            }
        }
        printf("        mirror at %ld baud: %d pictures in %.1f s = %.0f per second\n",
               bauds[baud_i], pictures, ndrawn / (double)TICK_HZ, pictures / (ndrawn / (double)TICK_HZ));
        CHECK(pictures > 10 && torn == 0, "%ld baud: every picture the station shows is a real frame (%d pictures, %d torn)",
              bauds[baud_i], pictures, torn);
    }

    /* 8. Frames and determinism */
    jumper_frame(line, sizeof line, "WALLET,42,1234");
    const char *body; size_t len;
    CHECK(proto_check(line, &body, &len) == PROTO_OK, "%s passes lesson 08's checksum", line);
    int32_t a = play_fixed(11, 40 * TICK_HZ), b = play_fixed(11, 40 * TICK_HZ), c = play_fixed(29, 40 * TICK_HZ);
    CHECK(a == b, "same start tick, same pilot: same score (%ld == %ld)", (long)a, (long)b);
    printf("        another start tick, another tower: score %ld\n", (long)c);

    printf("\nscreenshots in host/out/: menu play revive over (.txt)\n");
    printf("%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
