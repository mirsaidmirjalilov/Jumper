/*
 * jumper.c - the world: the climber, the platforms, the coins.   PURE C.
 *
 * THE BOUNCE.  Two lines per tick, Euler integration as in lesson 12's FLAP,
 * but with altitude pointing UP:
 *
 *     vy -= GRAVITY;          velocity integrates gravity
 *     alt += vy;              position integrates velocity
 *
 * Landing does not push, it SETS vy = JUMP_V.  So every bounce off a normal
 * platform peaks at the same height:
 *
 *     h = JUMP_V^2 / (2 * GRAVITY)  =  1024^2 / 34 / 1024  =  30 px
 *     time to the top = JUMP_V / GRAVITY = 60 ticks = 0.6 s
 *
 * and a spring (SPRING_V = 1640) throws you 77 px - more than a screen.
 *
 * SMOOTHNESS.  The tick is 10 ms and Main.c draws one frame per tick, so the
 * climber moves at most ~1 px between frames, and the same amount every
 * frame.  (At 20 ms ticks drawn at whatever rate the OLED allowed, some frames
 * showed one tick of motion and some two: that unevenness reads as "30 fps".)
 * Units are 1/1024 px and 10 ms, chosen so the numbers below give exactly the
 * same jump as the first version's 1/256 px and 20 ms.
 *
 * REACHABLE BY CONSTRUCTION.  The generator never leaves a gap between two
 * SOLID platforms (anything but a breaking one) larger than MAX_REACH = 26 px,
 * four short of the 30 px a jump reaches.  Breaking platforms are extras
 * placed between solid ones, so a run can always be continued - it is lost to
 * the steering, never to the dice.  host/test_jumper.c checks the rule on
 * every platform it generates.
 *
 * THE CAMERA only moves up.  It keeps the climber's head at least CAM_ROW
 * rows below the top of the screen; whatever scrolls off the bottom is gone,
 * and a platform that leaves it is RECYCLED to the top with new dice - twelve
 * platforms make an endless tower.
 */
#include <stdio.h>
#include <string.h>
#include "jumper.h"

#define PW          8                  /* the climber, px                    */
#define PH          8
#define GRAVITY     17                 /* 1/1024 px per tick^2               */
#define JUMP_V      1024               /* 1.0 px per tick: 30 px high         */
#define SPRING_V    1640               /* 77 px high                          */
#define VFALL_MAX   1280               /* terminal velocity, 1.25 px per tick */
#define VX_MAX      768                /* 0.75 px per tick = 75 px/s across  */
#define PLAT_H      3
#define MAX_REACH   26                 /* largest solid-to-solid gap, px     */
#define MIN_GAP     8
#define NPLAT       12
#define CAM_ROW     22                 /* the head stays at least this low   */
#define SCREEN_H    OLED_H

typedef struct {
    int32_t x;                         /* left edge, 1/1024 px               */
    int32_t vx;                        /* moving platforms only              */
    int     alt;                       /* top surface, px                    */
    uint8_t w, type, spring, coin, broken, paid, active;
} plat_t;

static plat_t   plat[NPLAT];
static plat_t   rescue;                /* the revive's platform              */
static int32_t  px, pvx;               /* climber x, 1/1024 px               */
static int32_t  palt, pvy;             /* climber feet altitude, 1/1024 px   */
static int      cam, max_alt, top_alt, solid_alt, level, coins, facing;
static uint32_t ticks;

/* The climber, 8 x 8, one byte per column, bit 0 at the top (oled.h):
 *
 *     ..####..        facing right; the left frame is the same columns
 *     .#....#.        in reverse order
 *     .#..#.#.
 *     .#....##
 *     .#....#.
 *     .######.
 *     ..#..#..
 *     .##.##..
 */
static const uint8_t spr_r[PW] = { 0x00, 0xBE, 0xE1, 0x21, 0xA5, 0xE1, 0x3E, 0x08 };
static const uint8_t spr_l[PW] = { 0x08, 0x3E, 0xE1, 0xA5, 0x21, 0xE1, 0xBE, 0x00 };
static const uint8_t spr_coin[2][5] = {
    { 0x0E, 0x11, 0x1F, 0x11, 0x0E },  /* face on     .###.  #.#.#  .###.   */
    { 0x00, 0x0E, 0x11, 0x0E, 0x00 },  /* edge on: the coin spins            */
};
static const uint8_t spr_spring[5] = { 0x0D, 0x0B, 0x0D, 0x0B, 0x0D };

/* ============================================================================
 *  Shared helpers: xorshift32 and text, as in lesson 12's engine.c
 * ========================================================================== */
static uint32_t rng_state = 2463534242u;

void rng_seed(uint32_t s) { rng_state = s ? s : 2463534242u; }

uint32_t rng_next(void)
{
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return rng_state = x;
}

uint32_t rng_below(uint32_t n) { return ((rng_next() >> 16) * n) >> 16; }

static int chance(int per256) { return (int)(rng_next() >> 24) < per256; }

int text_center(int y, const char *s, int colour)
{
    int w = 6 * (int)strlen(s) - 1;
    return oled_text((OLED_W - w) / 2, y, s, colour);
}

void box_message(const char *l1, const char *l2, const char *l3, const char *l4)
{
    oled_fill_rect(8, 13, 112, 47, OLED_OFF);
    oled_rect(8, 13, 112, 47, OLED_ON);
    oled_rect(10, 15, 108, 43, OLED_ON);
    const char *line[4] = { l1, l2, l3, l4 };
    for (int i = 0; i < 4; i++) {
        if (line[i]) { text_center(18 + 10 * i, line[i], OLED_ON); }
    }
}

/* ============================================================================
 *  The generator
 * ========================================================================== */
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* Place p above the highest platform so far, with fresh dice.  Harder with the
 * knob's level and with altitude: narrower, further apart, more of them move
 * or break - but never a solid gap over MAX_REACH. */
static void spawn(plat_t *p)
{
    int a = top_alt;
    int maxgap = clampi(12 + 2 * level + a / 300, MIN_GAP + 2, MAX_REACH);
    int alt = a + MIN_GAP + (int)rng_below((uint32_t)(maxgap - MIN_GAP + 1));

    int type = PT_NORMAL;
    if (chance(clampi(15 + 8 * level + a / 200, 0, 80)))       { type = PT_BREAK; }
    else if (chance(clampi(10 + 12 * level + a / 100, 0, 120))) { type = PT_MOVING; }
    else if (chance(12))                                          { type = PT_GOLD; }

    /* A breaking platform is a bonus, never the only way up: if it would sit
     * close to the reach limit above the last solid one, make it solid. */
    if (type == PT_BREAK && alt - solid_alt > MAX_REACH - 6) { type = PT_NORMAL; }
    if (type != PT_BREAK && alt - solid_alt > MAX_REACH)     { alt = solid_alt + MAX_REACH; }

    int w = clampi(20 - 2 * (level - 1) - a / 1500, 10, 20);
    if (type == PT_GOLD) { w = 14; }

    memset(p, 0, sizeof *p);
    p->active = 1;
    p->type = (uint8_t)type;
    p->w = (uint8_t)w;
    p->alt = alt;
    p->x = (int32_t)rng_below((uint32_t)(FIELD_W - w + 1)) << FP;
    if (type == PT_MOVING) {
        int sp = 128 + 32 * level;                     /* 15 .. 30 px/s      */
        p->vx = (rng_next() & 1) ? sp : -sp;
    }
    if (type != PT_BREAK) {
        solid_alt = alt;
        p->spring = (type != PT_GOLD) && chance(18);
        p->coin = !p->spring && chance(80 - 6 * level); /* ~30 % of platforms */
    }
    top_alt = alt;
}

/* ============================================================================
 *  The run
 * ========================================================================== */
void world_start(int lvl)
{
    level = clampi(lvl, 1, 5);
    coins = 0;  ticks = 0;  facing = 1;
    memset(&rescue, 0, sizeof rescue);

    /* The start: one wide platform at altitude 0, the climber on it, already
     * bouncing.  The camera shows altitude 0 eight rows from the bottom. */
    plat_t *s = &plat[0];
    memset(s, 0, sizeof *s);
    s->active = 1;  s->type = PT_NORMAL;  s->w = 30;  s->alt = 0;
    s->x = (int32_t)(FIELD_W / 2 - 15) << FP;
    top_alt = solid_alt = 0;
    for (int i = 1; i < NPLAT; i++) { spawn(&plat[i]); }

    px = (int32_t)(FIELD_W / 2 - PW / 2) << FP;  pvx = 0;
    palt = 0;  pvy = JUMP_V;
    cam = SCREEN_H - 8;
    max_alt = 0;
}

int32_t world_score(void) { return max_alt / 2; }
int     world_coins(void) { return coins; }
int     world_level(void) { return level; }

/* Does the climber, at x (px), stand over p?  The field wraps, so the climber
 * also exists one field-width to each side.  2 px of the sprite's edges do not
 * count: landing on a pixel you cannot see feels like a bug. */
static int over(const plat_t *p, int x)
{
    int l = (int)(p->x >> FP), r = l + p->w;
    for (int k = -1; k <= 1; k++) {
        int a = x + k * FIELD_W + 2, b = x + k * FIELD_W + PW - 2;
        if (a < r && l < b) { return 1; }
    }
    return 0;
}

static void land(plat_t *p, int x)
{
    if (p->type == PT_BREAK) {             /* no bounce: it gives way          */
        p->broken = 1;
        sfx(SFX_CRACK);
        return;
    }
    palt = (int32_t)p->alt << FP;
    int sx = (int)(p->x >> FP) + p->w / 2 - 2;  /* the spring's 5 columns     */
    if (p->spring && x + PW - 1 >= sx && x <= sx + 4) {
        pvy = SPRING_V;
        sfx(SFX_SPRING);
    } else {
        pvy = JUMP_V;
        sfx(SFX_JUMP);
    }
    if (p->type == PT_GOLD && !p->paid) {
        p->paid = 1;
        coins += GOLD_PAY;
        bank_add(GOLD_PAY);
        sfx(SFX_GOLD);
    }
}

static void move_platform(plat_t *p)
{
    if (p->broken) { p->alt -= 1; return; }          /* the pieces fall       */
    if (p->type != PT_MOVING) { return; }
    p->x += p->vx;
    int32_t maxx = (int32_t)(FIELD_W - p->w) << FP;
    if (p->x < 0)    { p->x = 0;    p->vx = -p->vx; }
    if (p->x > maxx) { p->x = maxx; p->vx = -p->vx; }
}

static void take_coin(plat_t *p, int x, int feet)
{
    if (!p->coin) { return; }
    int cx = (int)(p->x >> FP) + p->w / 2 - 2, ca = p->alt + 3;
    for (int k = -1; k <= 1; k++) {
        if (aabb(x + k * FIELD_W, feet, PW, PH, cx, ca, 5, 5)) {
            p->coin = 0;
            coins++;
            bank_add(1);
            sfx(SFX_COIN);
            return;
        }
    }
}

int world_step(const pad_t *in)
{
    ticks++;

    /* Steering: the stick asks for a speed, and the speed follows it a
     * seventh of the way each 10 ms tick - quick, but not a teleport. */
    int32_t want = (int32_t)in->x * VX_MAX / 100;
    pvx += (want - pvx) / 7;
    if (in->x > 20) { facing = 1; } else if (in->x < -20) { facing = -1; }
    px += pvx;
    if (px < -((int32_t)(PW / 2) << FP))            { px += (int32_t)FIELD_W << FP; }
    if (px >= (int32_t)(FIELD_W - PW / 2) << FP)    { px -= (int32_t)FIELD_W << FP; }

    for (int i = 0; i < NPLAT; i++) { move_platform(&plat[i]); }
    if (rescue.active) { move_platform(&rescue); }

    /* Gravity, then landing.  Only when FALLING, and only when the feet cross
     * a platform's top during this tick - so you jump up through platforms,
     * Doodle Jump style, and land on them on the way down. */
    int before = (int)(palt >> FP);
    pvy -= GRAVITY;
    if (pvy < -VFALL_MAX) { pvy = -VFALL_MAX; }
    palt += pvy;
    int feet = (int)(palt >> FP), x = (int)(px >> FP);
    if (pvy < 0) {
        plat_t *hit = 0;
        for (int i = 0; i < NPLAT; i++) {
            plat_t *p = &plat[i];
            if (!p->broken && before >= p->alt && feet <= p->alt && over(p, x) &&
                (!hit || p->alt > hit->alt)) { hit = p; }
        }
        if (rescue.active && before >= rescue.alt && feet <= rescue.alt && over(&rescue, x) &&
            (!hit || rescue.alt > hit->alt)) { hit = &rescue; }
        if (hit) { land(hit, x); feet = (int)(palt >> FP); }
    }
    for (int i = 0; i < NPLAT; i++) { take_coin(&plat[i], x, feet); }

    if (feet > max_alt) { max_alt = feet; }

    /* The camera: up only. */
    if (cam - (feet + PH) < CAM_ROW) { cam = feet + PH + CAM_ROW; }

    /* Recycle whatever is below the screen to the top of the tower. */
    int bottom = cam - SCREEN_H;
    for (int i = 0; i < NPLAT; i++) {
        if (plat[i].alt < bottom - 4) { spawn(&plat[i]); }
    }
    if (rescue.active && rescue.alt < bottom - 4) { rescue.active = 0; }

    if (feet + PH < bottom) { sfx(SFX_FALL); return 1; }   /* off the bottom */
    return 0;
}

/* A second chance: a wide platform with a spring, right under the climber at
 * the bottom of the screen, and the climber on it, already thrown upward. */
void world_revive(void)
{
    memset(&rescue, 0, sizeof rescue);
    rescue.active = 1;
    rescue.type = PT_NORMAL;
    rescue.w = 26;
    rescue.alt = cam - SCREEN_H + 6;
    int x = clampi((int)(px >> FP) + PW / 2 - 13, 0, FIELD_W - 26);
    rescue.x = (int32_t)x << FP;
    rescue.spring = 1;
    palt = (int32_t)rescue.alt << FP;
    pvy = SPRING_V;
    pvx = 0;
}

/* ============================================================================
 *  Drawing: clear and redraw every frame - the world scrolls, so nearly every
 *  page changes anyway (lesson 12's FLAP is the same worst case).
 * ========================================================================== */
static int row_of(int alt) { return cam - alt; }

static void draw_platform(const plat_t *p)
{
    int x = (int)(p->x >> FP), y = row_of(p->alt), w = p->w;
    if (y < -PLAT_H - 6 || y > SCREEN_H) { return; }
    switch (p->type) {
    case PT_NORMAL:                                    /* solid, round ends */
        oled_fill_rect(x, y, w, PLAT_H, OLED_ON);
        oled_pixel(x, y, OLED_OFF);              oled_pixel(x + w - 1, y, OLED_OFF);
        oled_pixel(x, y + 2, OLED_OFF);          oled_pixel(x + w - 1, y + 2, OLED_OFF);
        break;
    case PT_MOVING:                                    /* hollow: it slides */
        oled_rect(x, y, w, PLAT_H, OLED_ON);
        break;
    case PT_BREAK:                                     /* bricks with gaps  */
        if (p->broken) {                               /* two halves, apart */
            oled_fill_rect(x - 1, y, w / 2 - 1, 2, OLED_ON);
            oled_fill_rect(x + w / 2 + 2, y + 1, w / 2 - 1, 2, OLED_ON);
        } else {
            for (int i = 0; i < w; i += 4) { oled_fill_rect(x + i, y, i + 3 <= w ? 3 : w - i, PLAT_H, OLED_ON); }
        }
        break;
    case PT_GOLD:                                      /* dotted middle row */
        oled_fill_rect(x, y, w, PLAT_H, OLED_ON);
        for (int i = 1; i < w - 1; i += 2) { oled_pixel(x + i, y + 1, OLED_OFF); }
        if (!p->paid && (ticks / 20) & 1) { oled_pixel(x + w / 2, y - 3, OLED_ON); }  /* sparkle */
        break;
    }
    if (p->spring) { oled_sprite(x + w / 2 - 2, y - 4, 5, 4, spr_spring, OLED_ON); }
    if (p->coin) {
        oled_sprite(x + w / 2 - 2, row_of(p->alt + 3 + 5), 5, 5, spr_coin[(ticks / 16) & 1], OLED_ON);
    }
}

/* "1234", "12k", "999k": a number in at most 4 characters. */
static void short_num(char *b, size_t n, long v)
{
    if (v < 10000)        { snprintf(b, n, "%ld", v); }
    else if (v < 1000000) { snprintf(b, n, "%ldk", v / 1000); }
    else                  { snprintf(b, n, "%ldM", v / 1000000); }
}

static void draw_hud(void)
{
    char b[16];
    oled_fill_rect(FIELD_W, 0, OLED_W - FIELD_W, OLED_H, OLED_OFF);
    oled_vline(FIELD_W, 0, OLED_H, OLED_ON);

    short_num(b, sizeof b, (long)world_score());          /* height score    */
    oled_text(OLED_W - 6 * (int)strlen(b), 1, b, OLED_ON);
    oled_hline(HUD_X + 1, 10, OLED_W - HUD_X - 1, OLED_ON);

    oled_sprite(HUD_X + 1, 13, 5, 5, spr_coin[0], OLED_ON); /* this run      */
    short_num(b, sizeof b, coins);
    oled_text(OLED_W - 6 * (int)strlen(b), 12, b, OLED_ON);

    oled_text(HUD_X + 1, 23, "$", OLED_ON);                 /* the bank      */
    short_num(b, sizeof b, (long)jumper_bank());
    oled_text(OLED_W - 6 * (int)strlen(b), 23, b, OLED_ON);

    /* The next revive's price, in a filled box if the bank can pay it. */
    int cost = jumper_revive_cost(), ok = jumper_bank() >= cost;
    oled_hline(HUD_X + 1, 33, OLED_W - HUD_X - 1, OLED_ON);
    oled_text(HUD_X + 1, 36, "REV", OLED_ON);
    snprintf(b, sizeof b, "%d", cost);
    if (ok) { oled_fill_rect(HUD_X + 1, 45, OLED_W - HUD_X - 1, 9, OLED_ON); }
    oled_text(OLED_W - 1 - 6 * (int)strlen(b), 46, b, ok ? OLED_OFF : OLED_ON);

    snprintf(b, sizeof b, "L%d", level);                    /* the knob      */
    oled_text(HUD_X + 1, 56, b, OLED_ON);
}

void world_draw(void)
{
    oled_clear();
    for (int i = 0; i < NPLAT; i++) { draw_platform(&plat[i]); }
    if (rescue.active) { draw_platform(&rescue); }

    int x = (int)(px >> FP), y = row_of((int)(palt >> FP) + PH);
    const uint8_t *s = facing > 0 ? spr_r : spr_l;
    oled_sprite(x, y, PW, PH, s, OLED_ON);
    if (x < 0)             { oled_sprite(x + FIELD_W, y, PW, PH, s, OLED_ON); }  /* the wrap */
    if (x + PW > FIELD_W)  { oled_sprite(x - FIELD_W, y, PW, PH, s, OLED_ON); }

    draw_hud();                  /* last: it also hides a sprite past x = 99 */
}

/* ---- for $JMP and the host test ------------------------------------------- */
void world_peek(world_peek_t *p)
{
    memset(p, 0, sizeof *p);
    p->x = (int)(px >> FP);   p->alt = (int)(palt >> FP);
    p->vx = (int)pvx;         p->vy = (int)pvy;
    p->cam = cam;             p->max_alt = max_alt;
    int n = 0;
    for (int i = 0; i < NPLAT && n < 16; i++) {
        const plat_t *q = &plat[i];
        p->plat[n++] = (plat_view_t){ (int)(q->x >> FP), q->alt, q->w, q->type, q->spring, q->coin, q->broken };
    }
    if (rescue.active && n < 16) {
        p->plat[n++] = (plat_view_t){ (int)(rescue.x >> FP), rescue.alt, rescue.w, rescue.type, rescue.spring, 0, 0 };
    }
    p->nplat = n;
}
