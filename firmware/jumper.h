/*
 * jumper.h - JUMPER: a Doodle-Jump-style climber with coins and revives.
 *
 * PURE C.  jumper.c and screens.c never include stm32c031xx.h, so the whole
 * game compiles on a PC: host/test_jumper.c plays it there with an autopilot.
 * Main.c is the only file that knows it runs on a chip - lesson 12's split.
 *
 * The game in four sentences.
 *   1. You bounce automatically on every platform you land on; the stick
 *      steers left and right, and leaving one side of the field brings you
 *      back on the other.
 *   2. The camera only ever moves UP: fall off the bottom of the screen and
 *      the run is over - unless you REVIVE.
 *   3. Coins float above some platforms, and a rare GOLD platform pays 3 the
 *      first time you bounce on it.  Every coin goes straight into the BANK,
 *      which survives from run to run (and, with the station, across resets).
 *   4. A revive costs REVIVE_BASE coins from the bank, doubling with every
 *      revive in the same run: 10, 20, 40 ...  Not enough coins, no revive.
 *
 * Time is fixed TICKS of 10 ms (100 Hz - twice lesson 12's rate, for smooth
 * motion): jumper_step() moves the world one tick and never reads a clock.
 * Positions are fixed point, 1/1024 px.
 *
 * Coordinates.  The WORLD uses ALTITUDE: up is positive, 0 is the start
 * platform.  The SCREEN uses rows: down is positive.  The camera is the
 * altitude shown on screen row 0; a thing at altitude a is drawn on row
 * (cam - a).  Converting in one place (row_of()) keeps the two apart.
 */
#ifndef JUMPER_H
#define JUMPER_H

#include <stddef.h>
#include <stdint.h>
#include "pad.h"
#include "oled.h"

/* ---- time, units, layout ------------------------------------------------- */
#define TICK_MS      10                   /* 100 Hz: one frame per tick       */
#define TICK_HZ      (1000 / TICK_MS)
#define FP           10                   /* 1/1024 px                       */
#define FIELD_W      100                  /* x 0..99 is the playfield         */
#define HUD_X        101                  /* x 101..127: the HUD column       */

/* ---- the economy ---------------------------------------------------------- */
#define REVIVE_BASE  10                   /* first revive of a run, in coins  */
#define REVIVE_MAX   160                  /* the doubling stops here          */
#define REVIVE_TICKS (5 * TICK_HZ)        /* 5 s to decide                    */
#define GOLD_PAY     3                    /* a gold platform's first bounce   */
#define BANK_MAX     999999L

/* ---- states ---------------------------------------------------------------- */
enum { JS_MENU, JS_PLAY, JS_PAUSE, JS_REVIVE, JS_OVER };

/* ---- sounds: the one hook to the buzzer ------------------------------------ */
enum { SFX_MOVE, SFX_START, SFX_JUMP, SFX_SPRING, SFX_COIN, SFX_GOLD, SFX_CRACK,
       SFX_FALL, SFX_REVIVE, SFX_DENY, SFX_OVER, SFX_HIGH, SFX_COUNT };
void sfx(int id);

/* ---- the platform hooks: Main.c turns them into serial frames -------------- */
void on_coin(int run_coins, int32_t bank);             /* $COIN                */
void on_revive(int cost, int32_t bank, int revives);   /* $REVIVE              */
void on_run_over(int32_t score, int coins, int revives, int high); /* $RUN     */
void on_wallet(int32_t bank, int32_t high);            /* $WALLET              */

/* ---- the game: jumper.c (physics, world) ----------------------------------- */
void    world_start(int level);           /* a new run, level 1..5           */
int     world_step(const pad_t *in);      /* 1 = the player fell off         */
void    world_draw(void);                 /* the whole field + HUD           */
void    world_revive(void);               /* a rescue platform, a big bounce */
int32_t world_score(void);                /* best altitude / 2               */
int     world_coins(void);                /* collected this run              */
int     world_level(void);

/* The world pays coins through this; screens.c owns the bank. */
void    bank_add(int coins);

/* ---- the screens: screens.c (menu, pause, revive offer, game over) -------- */
void    jumper_init(void);
void    jumper_step(const pad_t *in);     /* one 10 ms tick                  */
void    jumper_draw(void);
int     jumper_state(void);
int32_t jumper_bank(void);
int32_t jumper_high(void);
int     jumper_revive_cost(void);         /* what the next revive costs      */
int     jumper_revives(void);             /* used this run                   */

/* A $ line from the PC that kbd.c did not want, e.g. "$BANK,25*CS".
 * Returns 1 if it was ours.  $BANK is refused while a run is in progress. */
int     jumper_command(const char *line);

/* "$NAME,fields*CS" into out, no newline.  Returns its length. */
int     jumper_frame(char *out, size_t n, const char *body);

/* ---- shared helpers (jumper.c) -------------------------------------------- */
void     rng_seed(uint32_t s);
uint32_t rng_next(void);
uint32_t rng_below(uint32_t n);           /* 0 .. n-1                         */
int      text_center(int y, const char *s, int colour);
void     box_message(const char *l1, const char *l2, const char *l3, const char *l4);

static inline int aabb(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh)
{
    return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

/* ---- read-only state, for $JMP telemetry and the host test's autopilot ---- */
enum { PT_NORMAL, PT_MOVING, PT_BREAK, PT_GOLD };

typedef struct {
    int x, alt, w;            /* left edge, top surface altitude, width (px) */
    int type, spring, coin;   /* coin: 1 while one floats above it           */
    int broken;
} plat_view_t;

typedef struct {
    int x, alt;               /* player's left edge and feet, px             */
    int vx, vy;               /* 1/1024 px per tick; vy > 0 = going up       */
    int cam;                  /* altitude of screen row 0                    */
    int max_alt;
    int nplat;
    plat_view_t plat[16];
} world_peek_t;
void world_peek(world_peek_t *p);

#endif
