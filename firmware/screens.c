/*
 * screens.c - menu, pause, the revive offer, game over; the bank.   PURE C.
 *
 * A state machine stepped at the game tick, like lesson 12's arcade.c:
 *
 *          A                  fell off, bank >= cost
 *   MENU -----> PLAY -------------------------------> REVIVE
 *    ^          | ^  ^                                 |   |
 *    |        B | | B \______ A: pay, rescue platform _/   | B, timeout
 *    |          v |                                        v
 *    |         PAUSE        fell off, bank < cost  ----> OVER --A--> PLAY
 *    +------------------------------------------------- B --+
 *
 * THE BANK is the only state that outlives a run.  Coins enter it the moment
 * they are picked up (bank_add), so the coins of the run you are in can
 * already pay for its revive.  Main.c reports every change as $WALLET, and the
 * station stores it on the PC and hands it back with $BANK after a reset.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jumper.h"
#include "proto.h"

#define OVER_HOLD  (TICK_HZ * 3 / 4)   /* buttons ignored 0.75 s after a fall */

static int      state, level = 2, redraw, revives, new_high, blink_on, denied;
static uint32_t ticks, state_ticks;
static int32_t  bank, high, last_score;

int     jumper_state(void)   { return state; }
int32_t jumper_bank(void)    { return bank; }
int32_t jumper_high(void)    { return high; }
int     jumper_revives(void) { return revives; }

/* 10, 20, 40, 80, 160, 160 ... */
int jumper_revive_cost(void)
{
    int c = REVIVE_BASE;
    for (int i = 0; i < revives && c < REVIVE_MAX; i++) { c *= 2; }
    return c > REVIVE_MAX ? REVIVE_MAX : c;
}

void bank_add(int n)
{
    bank += n;
    if (bank > BANK_MAX) { bank = BANK_MAX; }
    on_coin(world_coins(), bank);
    on_wallet(bank, high);
}

static void enter(int s) { state = s;  state_ticks = 0;  redraw = 1; }

void jumper_init(void)
{
    ticks = 0;
    enter(JS_MENU);
}

static int level_from_knob(int knob)
{
    int l = 1 + knob / 200;
    return l > 5 ? 5 : l;
}

static void start_run(void)
{
    rng_seed(ticks * 2654435761u);     /* the tick A was pressed on: a new tower */
    world_start(level);
    revives = 0;
    sfx(SFX_START);
    enter(JS_PLAY);
}

static void run_over(void)
{
    last_score = world_score();
    new_high = last_score > high;
    if (new_high) { high = last_score; }
    sfx(new_high ? SFX_HIGH : SFX_OVER);
    on_run_over(last_score, world_coins(), revives, new_high);
    on_wallet(bank, high);
    enter(JS_OVER);
}

static void fell(void)
{
    if (bank >= jumper_revive_cost()) { enter(JS_REVIVE); denied = 0; }
    else { denied = 1; sfx(SFX_DENY); run_over(); }
}

static void revive(void)
{
    int cost = jumper_revive_cost();
    bank -= cost;
    revives++;
    world_revive();
    sfx(SFX_REVIVE);
    on_revive(cost, bank, revives);
    on_wallet(bank, high);
    enter(JS_PLAY);
}

void jumper_step(const pad_t *in)
{
    ticks++;  state_ticks++;
    switch (state) {
    case JS_MENU: {
        int l = level_from_knob(in->knob);
        if (l != level) { level = l;  redraw = 1;  sfx(SFX_MOVE); }
        if (in->pressed & PAD_A) { start_run(); }
        break;
    }
    case JS_PLAY:
        if (in->pressed & PAD_B) { enter(JS_PAUSE); break; }
        if (world_step(in)) { fell(); }
        break;
    case JS_PAUSE:
        if (in->pressed & (PAD_B | PAD_A)) { enter(JS_PLAY); }
        break;
    case JS_REVIVE:
        if (state_ticks < TICK_HZ / 4) { break; }          /* no accidental A  */
        if (in->pressed & PAD_A)        { revive(); }
        else if ((in->pressed & PAD_B) || state_ticks >= REVIVE_TICKS) { run_over(); }
        else if ((state_ticks % TICK_HZ) == 0) { redraw = 1; }   /* the countdown */
        break;
    case JS_OVER:
        if (state_ticks < OVER_HOLD) { break; }
        if (in->pressed & PAD_A)      { start_run(); }
        else if (in->pressed & PAD_B) { enter(JS_MENU); }
        break;
    }
}

/* ---- drawing ---------------------------------------------------------------- */
static void draw_menu(void)
{
    char b[24];
    oled_clear();
    /* the title, twice - offset by a pixel - for a bold look */
    text_center(2, "J U M P E R", OLED_ON);
    oled_text((OLED_W - 65) / 2 + 1, 2, "J U M P E R", OLED_ON);
    oled_hline(0, 11, OLED_W, OLED_ON);
    snprintf(b, sizeof b, "BANK %ld coins", (long)bank);
    text_center(15, b, OLED_ON);
    snprintf(b, sizeof b, "BEST %ld", (long)high);
    text_center(25, b, OLED_ON);
    oled_text(14, 37, "LEVEL", OLED_ON);
    for (int i = 0; i < 5; i++) {                 /* the knob, as 5 boxes */
        if (i < level) { oled_fill_rect(50 + i * 13, 37, 10, 7, OLED_ON); }
        else           { oled_rect(50 + i * 13, 37, 10, 7, OLED_ON); }
    }
    text_center(48, "revive: 10 coins", OLED_ON);
    text_center(57, "A:PLAY  KNOB:LEVEL", OLED_ON);
}

void jumper_draw(void)
{
    char b[32], c[32];
    switch (state) {
    case JS_MENU:
        if (redraw) { draw_menu(); redraw = 0; }
        break;
    case JS_PLAY:
        world_draw();
        break;
    case JS_PAUSE:
        if (redraw) { world_draw(); box_message("PAUSED", 0, 0, "A/B: RESUME"); redraw = 0; }
        break;
    case JS_REVIVE:
        if (redraw) {
            int left = (int)((REVIVE_TICKS - state_ticks + TICK_HZ - 1) / TICK_HZ);
            world_draw();
            snprintf(b, sizeof b, "REVIVE: %d coins", jumper_revive_cost());
            snprintf(c, sizeof c, "bank %ld   %ds", (long)bank, left);
            box_message("YOU FELL!", b, c, "A:YES   B:NO");
            redraw = 0;
        }
        break;
    case JS_OVER:
        if (redraw) {
            world_draw();
            snprintf(b, sizeof b, new_high ? "NEW BEST %ld" : "SCORE %ld", (long)last_score);
            snprintf(c, sizeof c, "+%dc  bank %ld", world_coins(), (long)bank);
            box_message("GAME OVER", b, denied ? "need more coins" : c, "A:AGAIN B:MENU");
            redraw = 0;  blink_on = 0;
        }
        /* A new best blinks: the score row inverted twice a second, by XOR -
         * drawing it twice puts the pixels back, so nothing is stored. */
        if (new_high && ((state_ticks / (TICK_HZ / 4)) & 1) != (uint32_t)blink_on) {
            blink_on ^= 1;
            oled_fill_rect(12, 27, 104, 9, OLED_XOR);
        }
        break;
    }
}

/* ---- frames ------------------------------------------------------------------- */
int jumper_frame(char *out, size_t n, const char *body)
{
    return snprintf(out, n, "$%s*%02X", body, (unsigned)proto_checksum(body, strlen(body)));
}

/* "$BANK,<coins>*CS" from the station: restore the bank it saved.  Refused
 * mid-run (PLAY, PAUSE, REVIVE) - a bank that changes under a revive offer
 * would be a bug, and a cheat. */
int jumper_command(const char *line)
{
    const char *body;
    size_t len;
    if (proto_check(line, &body, &len) != PROTO_OK) { return 0; }
    if (len > 5 && strncmp(body, "BANK,", 5) == 0) {
        if (state == JS_PLAY || state == JS_PAUSE || state == JS_REVIVE) { return 1; }
        long v = strtol(body + 5, 0, 10);
        if (v < 0) { v = 0; }
        if (v > BANK_MAX) { v = BANK_MAX; }
        bank = (int32_t)v;
        redraw = 1;
        on_wallet(bank, high);
        return 1;
    }
    if (len == 5 && strncmp(body, "HELLO", 5) == 0) {   /* the station asks */
        on_wallet(bank, high);
        return 1;
    }
    return 0;
}
