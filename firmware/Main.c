/*
 * Main.c - SOC3050 project 20: JUMPER
 *          ST Nucleo-C031C6, STM32C031C6, Cortex-M0+ at 48 MHz
 *
 * A Doodle-Jump-style climber on the app board: bounce from platform to
 * platform, collect coins, and spend them on a revive when you fall.
 *
 * This file is the PLATFORM - built the same way as lesson 12's Main.c, and
 * the only file here that knows it is on a chip.  The game (jumper.c) and its
 * screens and bank (screens.c) are pure C and run on a PC in
 * host/test_jumper.c.  Main.c gives them:
 *
 *   time     SysTick at 1 kHz; one 10 ms game tick per pace_ms() of real time,
 *            and one frame drawn after every tick: 100 fps when the OLED keeps up
 *   the loop "update at a fixed rate, render when time allows" (lesson 12)
 *   sound    a note sequencer on the buzzer (PA6, TIM3)
 *   serial   interrupt-driven both ways: keys and $ commands in; telemetry
 *            frames and the OLED mirror out
 *
 * Controls: stick left/right = steer,  A = play / revive YES,
 *           B = pause / revive NO / menu,  knob = level 1..5 (in the menu).
 * Keyboard (terminal or station): arrows, a, b or p, 1-5 = knob, - + = pace.
 *
 * Frames to the PC (lesson 08's $BODY*CS format):
 *   $BOOT,JUMPER                         once, at reset
 *   $JMP,<state>,<score>,<alt>,<vy>,<coins>,<bank>,<revives>,<cost>   5 per s
 *   $COIN,<coins this run>,<bank>        each coin
 *   $REVIVE,<cost>,<bank>,<revives>      each revive bought
 *   $RUN,<score>,<coins>,<revives>,<1 if new best>   each finished run
 *   $WALLET,<bank>,<best>                whenever either changes
 * Frames from the PC:
 *   $KEY,...  $MIRROR,...                _lib/kbd.c, _lib/mirror.c
 *   $BANK,<coins>                        the station restores its saved bank
 *   $HELLO                               the station asks for a $WALLET
 *
 * Build:     build.bat
 * Simulate:  the Wokwi VS Code extension (open the JUMPER folder), then the
 *            station:  python station/station.py
 */
#include <stdarg.h>
#include <stdio.h>
#include "stm32c031xx.h"
#include "retarget.h"
#include "i2c.h"
#include "oled.h"
#include "pad.h"
#include "beep.h"
#include "proto.h"
#include "kbd.h"
#include "mirror.h"
#include "jumper.h"

#define BAUD         921600u      /* was 115200: 8x faster mirror to the station */
#define MAX_CATCHUP  5                /* at most 5 updates (50 ms) per frame  */
#define JMP_EVERY_MS 200u             /* $JMP telemetry: 5 per second         */

/* Pace: one update is always 10 ms of GAME time; how much REAL time it gets
 * is chosen here.  - and + step through the table (lesson 12, slide 18). */
static const uint8_t pace_pct[] = {100, 80, 60, 40, 30};
#define PACE_COUNT  5
#define PACE_START  0                 /* 100 %: the design speed             */

static uint32_t pace_ms(int pace) { return TICK_MS * 100u / pace_pct[pace]; }

/* ============================================================================
 *  Time
 * ========================================================================== */
static volatile uint32_t ms;

void SysTick_Handler(void) { ms++; }

/* ============================================================================
 *  Sound: lists of {Hz, ms}, Hz = 0 a rest, played by sound_poll()
 * ========================================================================== */
typedef struct { uint16_t hz, ms; } note_t;

static const note_t T_MOVE[]   = {{1400, 12}, {0, 0}};
static const note_t T_START[]  = {{523, 60}, {659, 60}, {784, 90}, {0, 0}};
static const note_t T_JUMP[]   = {{600, 10}, {900, 14}, {0, 0}};
static const note_t T_SPRING[] = {{500, 20}, {800, 20}, {1200, 20}, {1800, 40}, {0, 0}};
static const note_t T_COIN[]   = {{1976, 30}, {2637, 60}, {0, 0}};
static const note_t T_GOLD[]   = {{1568, 40}, {1976, 40}, {2637, 40}, {3136, 80}, {0, 0}};
static const note_t T_CRACK[]  = {{180, 30}, {0, 10}, {140, 40}, {0, 0}};
static const note_t T_FALL[]   = {{800, 60}, {600, 60}, {400, 60}, {250, 120}, {0, 0}};
static const note_t T_REVIVE[] = {{392, 70}, {523, 70}, {659, 70}, {784, 70}, {1047, 160}, {0, 0}};
static const note_t T_DENY[]   = {{200, 120}, {0, 40}, {200, 120}, {0, 0}};
static const note_t T_OVER[]   = {{392, 150}, {0, 30}, {330, 150}, {0, 30}, {262, 300}, {0, 0}};
static const note_t T_HIGH[]   = {{523, 80}, {659, 80}, {784, 80}, {1047, 80}, {0, 40}, {1047, 200}, {0, 0}};

static const note_t *const tunes[SFX_COUNT] = {
    [SFX_MOVE] = T_MOVE,     [SFX_START] = T_START,   [SFX_JUMP] = T_JUMP,
    [SFX_SPRING] = T_SPRING, [SFX_COIN] = T_COIN,     [SFX_GOLD] = T_GOLD,
    [SFX_CRACK] = T_CRACK,   [SFX_FALL] = T_FALL,     [SFX_REVIVE] = T_REVIVE,
    [SFX_DENY] = T_DENY,     [SFX_OVER] = T_OVER,     [SFX_HIGH] = T_HIGH,
};

static const note_t *playing;
static uint32_t      note_end;

/* A coin must not be cut off by the jump that happens on the same tick, so a
 * short effect (jump) never replaces a longer one that is still playing. */
void sfx(int id)
{
    if (id < 0 || id >= SFX_COUNT) { return; }
    if (id == SFX_JUMP && playing != 0) { return; }
    playing = tunes[id];
    note_end = ms;
}

static void sound_poll(uint32_t now)
{
    beep_poll(now);
    if (playing == 0 || (int32_t)(now - note_end) < 0) { return; }
    if (playing->ms == 0) { playing = 0; beep(0, 0, now); return; }
    beep(playing->hz, playing->ms, now);
    note_end = now + playing->ms;
    playing++;
}

/* ============================================================================
 *  Serial, both ways by interrupt (lesson 12's rings, unchanged)
 * ========================================================================== */
#define RX_SIZE 64u
#define TX_SIZE 512u

static volatile uint8_t  rx_buf[RX_SIZE];
static volatile uint32_t rx_head, rx_tail;
static volatile uint8_t  tx_buf[TX_SIZE];
static volatile uint32_t tx_head, tx_tail;

void USART2_IRQHandler(void)
{
    uint32_t isr = USART2->ISR;
    if (isr & USART_ISR_ORE) { USART2->ICR = USART_ICR_ORECF; }
    if (isr & USART_ISR_RXNE_RXFNE) {
        uint8_t c = (uint8_t)USART2->RDR;
        if (rx_head - rx_tail < RX_SIZE) { rx_buf[rx_head & (RX_SIZE - 1u)] = c; rx_head++; }
    }
    if ((USART2->CR1 & USART_CR1_TXEIE_TXFNFIE) && (isr & USART_ISR_TXE_TXFNF)) {
        if (tx_tail != tx_head) { USART2->TDR = tx_buf[tx_tail & (TX_SIZE - 1u)]; tx_tail++; }
        else { USART2->CR1 &= ~USART_CR1_TXEIE_TXFNFIE; }
    }
}

static uint32_t tx_room(void) { return TX_SIZE - (tx_head - tx_tail); }

static void tx_put(uint8_t c)
{
    while (tx_room() == 0u) { }
    tx_buf[tx_head & (TX_SIZE - 1u)] = c;
    tx_head++;
}

int _write(int fd, const char *buf, int len)      /* replaces retarget.c's */
{
    (void)fd;
    for (int i = 0; i < len; i++) {
        if (buf[i] == '\n') { tx_put('\r'); }
        tx_put((uint8_t)buf[i]);
    }
    __disable_irq();
    USART2->CR1 |= USART_CR1_TXEIE_TXFNFIE;
    __enable_irq();
    return len;
}

static void serial_init(void)
{
    USART2->CR1 |= USART_CR1_RXNEIE_RXFNEIE;
    NVIC_SetPriority(USART2_IRQn, 1);
    NVIC_EnableIRQ(USART2_IRQn);
}

static void send_frame(const char *fmt, ...)
{
    char body[64], line[72];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);
    if (n < 0) { return; }
    jumper_frame(line, sizeof line, body);
    printf("%s\n", line);
}

/* ---- the game's hooks (jumper.h) ------------------------------------------ */
void on_coin(int run, int32_t bank)          { send_frame("COIN,%d,%ld", run, (long)bank); }
void on_revive(int cost, int32_t bank, int n) { send_frame("REVIVE,%d,%ld,%d", cost, (long)bank, n); }
void on_run_over(int32_t score, int coins, int revives, int high)
{
    send_frame("RUN,%ld,%d,%d,%d", (long)score, coins, revives, high);
}

/* $WALLET can be asked for many times in one tick (a gold platform pays and
 * the run ends...): remember it and send once per loop pass. */
static int wallet_due;
void on_wallet(int32_t bank, int32_t high) { (void)bank; (void)high; wallet_due = 1; }

static const char *const state_name[] = { "MENU", "PLAY", "PAUSE", "REVIVE", "OVER" };

static void telemetry(void)
{
    world_peek_t w;
    world_peek(&w);
    send_frame("JMP,%s,%ld,%d,%d,%d,%ld,%d,%d", state_name[jumper_state()],
               (long)world_score(), w.alt, w.vy, world_coins(), (long)jumper_bank(),
               jumper_revives(), jumper_revive_cost());
}

/* The OLED mirror: up to 4 $FB frames a call, only while they fit. */
static void mirror_poll(void)
{
    char frame[MIRROR_FRAME_MAX];
    for (int i = 0; i < 4 && tx_room() >= MIRROR_FRAME_MAX; i++) {
        size_t n = mirror_next(frame, sizeof frame, ms);
        if (n == 0) { break; }
        _write(1, frame, (int)n);
    }
}

static void print_keys(void)
{
    printf("  keys     : left/right = steer, a = A (play, revive yes), b/p = B (pause, revive no)\n"
           "             1-5 = level (knob), - / + = slower / faster, ? = this,  quiet / loud + Enter\n");
}

static void keyboard_poll(kbd_t *k, int *quiet, int *pace)
{
    while (rx_tail != rx_head) {
        uint8_t c = rx_buf[rx_tail & (RX_SIZE - 1u)];
        rx_tail++;
        int cmd = kbd_feed(k, c, ms);
        switch (cmd) {
        case KBD_QUIET: *quiet = 1; printf("quiet: $JMP off - type loud to resume\n"); break;
        case KBD_LOUD:  *quiet = 0; printf("loud: $JMP on\n");                         break;
        case KBD_HELP:  print_keys();                                                  break;
        case KBD_SLOWER:
        case KBD_FASTER:
            if (cmd == KBD_SLOWER && *pace < PACE_COUNT - 1) { (*pace)++; }
            if (cmd == KBD_FASTER && *pace > 0)              { (*pace)--; }
            printf("pace %u %%: one update every %u ms\n",
                   (unsigned)pace_pct[*pace], (unsigned)pace_ms(*pace));
            break;
        case KBD_UNKNOWN: printf("? '%s' - words are quiet, loud; ? lists the keys\n", kbd_word(k)); break;
        case KBD_FRAME:                       /* a $ line that is not $KEY       */
            if (!mirror_frame(kbd_line(k), ms) && !jumper_command(kbd_line(k))) {
                printf("? frame %s\n", kbd_line(k));
            }
            break;
        default: break;
        }
    }
}

/* ============================================================================
 *  The loop
 * ========================================================================== */
int main(void)
{
    uart2_init(SystemCoreClock, BAUD);
    serial_init();
    SysTick_Config(SystemCoreClock / 1000u);

    printf("\n=== SOC3050 project 20 - JUMPER ===\n");
    i2c_init();
    int o = oled_init();
    printf("  OLED     : %s\n", o == 0 ? "SSD1306 at 0x3C"
                              : o == I2C_NACK ? "no ACK at 0x3C - check SCL PB8 / SDA PB9"
                              : "I2C timeout - bus stuck?");
    int p0 = pad_init();
    printf("  pad      : %s\n", p0 == 0 ? "stick PA0/PA1, knob PA4; A PB4, B PB5" : "ADC FAILED - buttons only");
    beep_init();
    printf("  game     : bounce up, steer with the stick; coins pay for a revive (%d, doubling)\n", REVIVE_BASE);
    printf("  station  : python station/station.py - big screen, keys, and your bank saved on the PC\n");
    print_keys();
    printf("\n");
    send_frame("BOOT,JUMPER");

    jumper_init();
    oled_contrast(0xCF);
    on_wallet(0, 0);

    pad_t pad;
    kbd_t kbd;
    kbd_init(&kbd);
    int quiet = 0, pace = PACE_START;
    uint32_t next = ms, next_jmp = ms;

    for (;;) {
        sound_poll(ms);
        keyboard_poll(&kbd, &quiet, &pace);

        int ran = 0;
        while ((int32_t)(ms - next) >= 0) {
            pad_read(&pad);
            kbd_apply(&kbd, &pad, ms);
            jumper_step(&pad);
            next += pace_ms(pace);
            if (++ran == MAX_CATCHUP) { next = ms + pace_ms(pace); break; }
        }

        if (wallet_due) {
            wallet_due = 0;
            send_frame("WALLET,%ld,%ld", (long)jumper_bank(), (long)jumper_high());
        }
        if (!quiet && (int32_t)(ms - next_jmp) >= 0) {
            next_jmp = ms + JMP_EVERY_MS;
            telemetry();
        }

        if (ran == 0) {                    /* nothing due: feed the mirror     */
            uint32_t m = ms;               /* (spin, not WFI - see lesson 12)  */
            while (ms == m) { mirror_poll(); }
            continue;
        }

        sound_poll(ms);
        jumper_draw();
        oled_flush();
        mirror_poll();
    }
}
