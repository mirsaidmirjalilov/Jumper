# JUMPER — standalone ARM + Wokwi + Station project

A Doodle-Jump-style climber for the **ST Nucleo-C031C6** (STM32C031C6,
Cortex-M0+) with an SSD1306 OLED, a joystick, two buttons, a knob and a buzzer,
simulated in **Wokwi**. A PC **Station** shows the game large, takes your
keyboard and saves your coins between runs.

You bounce automatically and steer left and right. Collect coins, and when
you fall, spend them on a **revive**.

This folder is self-contained: libraries, startup code, CMSIS headers,
circuit, Station. It is based on the framework of the SOC3050 course
(github.com/gnoejh/soc3050code, lesson 12), but doesn't need that repository.

```
JUMPER/
├─ wokwi.toml, diagram.json   Wokwi: the board and the circuit (open THIS folder in VS Code)
├─ firmware/
│  ├─ Main.c                  the platform: timing, buzzer, serial, telemetry
│  ├─ jumper.c / jumper.h     the game: physics, platforms, coins, drawing  (pure C)
│  ├─ screens.c               menu, pause, revive offer, game over, the bank (pure C)
│  ├─ lib/                    OLED, I2C, ADC, joystick/buttons, buzzer, keyboard, mirror
│  ├─ startup/                startup code and linker script for the STM32C031
│  ├─ cmsis/                  the CMSIS core and STM32C031 headers needed
│  ├─ build.bat / build.sh    build -> Main.elf / Main.hex
│  └─ host/                   the game played on the PC by an autopilot: 35 checks
├─ station/
│  ├─ station.py              the Station window
│  └─ views/l20_jumper.py     JUMPER's dashboard and the saved wallet
└─ .vscode/                   build / test / station tasks
```

## 1. What you need (once)

| What | Why | How |
|---|---|---|
| **Arm GNU Toolchain** (`arm-none-eabi-gcc`) | compiles the firmware | download "Arm GNU Toolchain, arm-none-eabi" for Windows from developer.arm.com and tick "add to PATH", or set `ARM_GCC_BIN` to its `bin` folder |
| **VS Code + Wokwi extension** | the simulator | install the extension `wokwi.wokwi-vscode`. It asks you to activate a free licence once |
| **Python 3.10+ with Tkinter** | the Station | python.org's Windows installer includes Tkinter. Then run `pip install -r station/requirements.txt` (pyserial) |
| gcc (MinGW) | optional: the host test | only if you want to run `firmware/host/run.bat` |

## 2. Build

In VS Code: **File → Open Folder → `JUMPER`**, click **Trust**, then
**Ctrl+Shift+B** (task *JUMPER: Build firmware*). From a terminal instead:

```
firmware\build.bat          (Windows)
bash firmware/build.sh      (Linux / macOS)
```

The build should end with `Build OK` and use about 23 KB of 32 KB flash and
7 KB of 12 KB RAM, with zero warnings.

## 3. Simulate in Wokwi

1. With the `JUMPER` folder open: **F1 → "Wokwi: Start Simulator"**. It reads
   `wokwi.toml` and `diagram.json` from this folder, and the circuit appears.
2. Turn the **knob** to pick a level, then press **A** to play. Steer with the
   **joystick**: click it, then use the arrow keys.

Browser alternative (no Station): open
https://wokwi.com/projects/new/st-nucleo-c031c6, paste `diagram.json` into
its diagram.json tab, then press **F1 → "Upload Firmware and Start
Simulation…"** and choose `firmware/Main.elf`.

## 4. Station

While the simulation runs in VS Code:

```
python station/station.py
```

(or the task *JUMPER: Station*). It connects to `rfc2217://localhost:4000`,
the serial port Wokwi forwards, and keeps retrying until the simulation is up.
**Click the OLED** in the Station window, and your keyboard drives the board.

- **Left:** the board's OLED, large. Below it: the bank, whether you can
  afford the next revive, the current run's numbers, a 30-second altitude
  chart, the vertical speed and your last 10 runs.
- **Right:** everything the board prints, plus a command line (`quiet` /
  `loud` turn telemetry off and on).
- **Saved coins.** The board's bank lives in RAM, so restarting the
  simulation empties it. The Station saves it to `~/.soc3050/jumper.json` and
  restores it after a reset (keeping any coins earned in between). Delete
  that file to start from zero.

Real Nucleo board on USB: `python station/station.py --port COM5` (the Station's default baud is already 921600, to match the firmware).

## 5. How to play

| | Board | Keyboard |
|---|---|---|
| steer | joystick | ← → |
| play / **revive YES** | A | `a` |
| pause / **revive NO** / menu | B | `b` or `p` |
| level 1–5 (menu) | knob | `1`–`5` |
| slower / faster | — | `-` / `+` |

- Each landing throws you 30 px up. You pass up through platforms and land on
  them on the way down. The field wraps from left to right.
- The camera only moves up. Fall off the bottom and the run is over.
- **Platforms:**

  | Looks like | Type | What it does |
  |---|---|---|
  | solid bar | normal | bounce |
  | hollow bar | moving | slides left and right |
  | bricks with gaps | breaking | gives way: no bounce |
  | dotted middle + sparkle | gold | **+3 coins** on the first bounce |
  | zigzag on top | spring | throws you 77 px |

- **Coins** (spinning, above some platforms) go straight into the **bank**.
- **Revive:** fall with enough coins and you get 5 s to choose. A rescue
  platform with a spring catches you. It costs **10** coins, doubling every
  revive in the same run (10 → 20 → 40 → 80 → 160). Not enough coins means game
  over. The HUD's **REV** box turns solid when you can afford it.
- **Score** = best altitude ÷ 2. Higher levels and greater heights give
  narrower, further apart, more moving and more breaking platforms. The gap
  between two solid platforms never exceeds 26 px, so a run is always
  winnable.

HUD (the right column): score · coins this run · `$` bank · revive price ·
level.

## 6. Serial protocol

Lesson-08 style frames `$BODY*CS` (CS = XOR of the body, in hex), **921600** 8N1:

| Direction | Frame | When |
|---|---|---|
| board → PC | `$BOOT,JUMPER` | reset |
| board → PC | `$JMP,<state>,<score>,<alt>,<vy>,<coins>,<bank>,<revives>,<cost>` | 5 per s |
| board → PC | `$COIN,<run coins>,<bank>` · `$REVIVE,<cost>,<bank>,<n>` · `$RUN,<score>,<coins>,<revives>,<best 0/1>` · `$WALLET,<bank>,<best>` | events |
| PC → board | `$BANK,<coins>` (refused during a run) · `$HELLO` | Station |
| both | `$KEY` (keys up/down), `$MIRROR` / `$FB` / `$FBSHIFT` / `$FBEND` (the OLED copy: whole frames, scrolls sent as shifts) | Station |

## 7. Smoothness: how the frame rate is reached

The game runs at **100 Hz, one OLED frame per tick**:

| | First version | Now |
|---|---|---|
| game tick | 20 ms (drawn at 80 % pace) | **10 ms**, physics rescaled so jumps feel the same |
| bytes sent to the OLED per frame | ~1120 (every page, every frame) | **~68 on average**, only the columns that changed |
| I2C clock | 400 kHz | **~1 MHz** (Fast-mode Plus) |
| OLED time per frame | ~25 ms, so ~35 fps at best, uneven | **~0.6 ms average**, ~9 ms in the worst frame |
| UART (Station mirror) | 115200 | **921600** |

Why the old version looked like 30 fps: each frame took about 25 ms to send,
so a frame showed one game tick of movement and the next showed two. That
unevenness is what reads as choppy. Now every frame moves the world by the
same small step.

- `lib/oled.c` keeps a shadow copy of what the panel shows and sends only the
  runs of columns that differ. The host test checks that a simulated panel
  equals the framebuffer after every one of 2000 flushes.
- `lib/i2c.c` sets 1 MHz timing and the pins' Fast-mode Plus drivers. A real
  SSD1306 is only rated for 400 kHz (most work at 1 MHz anyway). If yours
  shows garbage, build with `-DI2C_FAST_PLUS=0`.
- **The Station's copy is tear-free.** The board's mirror (`lib/mirror.c`)
  freezes a snapshot of the screen, sends its changed segments followed by a
  `$FBEND` marker, and only then takes the next snapshot. The Station shows a
  picture only when `$FBEND` arrives. The old way sent pieces of the live
  screen from different moments, which showed as a ghost second climber and
  half-drawn platforms. The host test checks that every picture equals a frame
  the game drew: about 86 pictures/s at 921600 baud, and 26 at 115200.
  The Station's status line shows the rate as "OLED pictures/s".
- **Bouncing to a new platform doesn't freeze.** Two causes, both fixed:
  - **The camera glides.** It used to be locked to the climber, so the
    climber froze on screen while rising and the scroll stopped dead at the
    top of every jump. Now the camera covers 1/8 of the distance to its target
    each tick, with sub-pixel precision. The climber rises a little on screen
    and the scroll eases out. It never moves more than 2 rows a frame, and the
    climber never leaves the screen (both checked by the host test).
  - **Scrolling costs one line on the Station.** When the camera rises, the
    board sends `$FBSHIFT,<rows>,0,99` and the Station moves its own copy of
    the field down. Then only what's really new is sent: 281 bytes a picture
    while scrolling instead of ~845, which used to stall the Station's copy on
    every jump.
- If Wokwi's simulation can't keep real time on your PC, its speed meter
  shows below 100 %. The game then slows down evenly instead of stuttering.
  `-` / `+` still change the pace.

## 8. Test on the PC

```
firmware\host\run.bat       (or bash firmware/host/run.sh)
```

This compiles the real game code with plain gcc and plays it with an
autopilot, then runs 35 checks: climbing, coins, the bank, revive yes / no /
timeout, the doubling price, an empty bank, `$BANK` rules, checksums and
determinism. It writes ASCII screenshots to `firmware/host/out/`.

## Status

- Builds with zero warnings (arm-none-eabi-gcc 13.2), FLASH 23 KB / 32 KB, RAM 7 KB / 12 KB. The host test passes (35 checks).
- The Station has been run against a simulated board: screen mirror, frames,
  dashboard and the bank restore all worked.
- **Not yet run inside Wokwi itself.** If something behaves differently
  there, the pace keys (`-` / `+`) are the first thing to try.

Credits: `lib/` and `startup/` come from the SOC3050 course repository
(gnoejh/soc3050code). `cmsis/` is Arm CMSIS (Apache-2.0) and
STMicroelectronics' device headers.
