"""
l20_jumper.py - project 20, JUMPER.  The game itself is on the OLED mirror;
this view is the run's dashboard and the WALLET that outlives a reset.

Frames (firmware/Main.c):

    $BOOT,JUMPER                                      the board reset
    $JMP,<state>,<score>,<alt>,<vy>,<coins>,<bank>,<revives>,<cost>   5 per s
    $COIN,<coins this run>,<bank>
    $REVIVE,<cost>,<bank>,<revives>
    $RUN,<score>,<coins>,<revives>,<new best 0|1>
    $WALLET,<bank>,<best>

THE WALLET.  The board keeps its bank in RAM, so a reset - or a new Wokwi
simulation - empties it.  This view saves every $WALLET to a small JSON file
on the PC (~/.soc3050/jumper.json) and, after a $BOOT, hands the saved bank
back with $BANK,<coins> - plus any coins the board already earned since the
reset, so none are lost.  The board accepts that only in its menu or on the
game-over screen, so the view keeps offering it until the board's $WALLET
shows the coins have arrived; until then it never saves a smaller bank over
the larger one on disk.  Delete the file to start again from zero.
"""

import json
import os
import time
from collections import deque

from .base import BG, DIM, FG, FONT, FONT_BIG, GRID, Strip, View, num

GOLD = "#ffd166"
GOOD = "#9ad36a"
BAD = "#f07178"
SAVE = os.path.join(os.path.expanduser("~"), ".soc3050", "jumper.json")
RETRY_S = 1.5


def frame(body):
    """$BODY*CS with lesson 08's XOR checksum."""
    cs = 0
    for b in body.encode("ascii"):
        cs ^= b
    return f"${body}*{cs:02X}"


def load():
    try:
        with open(SAVE, encoding="utf-8") as fh:
            d = json.load(fh)
        return {"bank": int(d.get("bank", 0)), "best": int(d.get("best", 0)),
                "runs": list(d.get("runs", []))[-50:]}
    except (OSError, ValueError, TypeError):
        return {"bank": 0, "best": 0, "runs": []}


def store(d):
    try:
        os.makedirs(os.path.dirname(SAVE), exist_ok=True)
        tmp = SAVE + ".tmp"
        with open(tmp, "w", encoding="utf-8") as fh:
            json.dump(d, fh, indent=1)
        os.replace(tmp, SAVE)                 # never a half-written file
        return True
    except OSError:
        return False


class Jumper(View):
    name = "jumper"
    title = "Project 20 - JUMPER"
    frames = ("JMP", "COIN", "REVIVE", "RUN", "WALLET", "BOOT")
    help = "left/right = steer, a = play / revive YES, p = pause / revive NO, 1-5 = level, - + = pace"

    def __init__(self, canvas, station):
        super().__init__(canvas, station)
        self.wallet = load()
        self.synced = False                   # board holds at least the saved bank
        self.offered = 0.0                    # when $BANK was last sent
        self.target = 0                       # the bank that $BANK asked for
        self.state, self.score, self.alt, self.vy = "?", 0, 0, 0
        self.coins, self.bank, self.revives, self.cost = 0, None, 0, 10
        self.board_best = 0
        self.alt_chart = Strip(["altitude"], span=30, lo=0, unit=" px")
        self.toasts = deque()                 # (t, text, colour): +1, REVIVE -10 ...
        self.note = f"wallet file: {SAVE}"
        self.station.send_line(frame("HELLO"))

    # ---- frames -------------------------------------------------------------
    def frame(self, name, f, t):
        if name == "BOOT":
            self.synced = False
            self.offered, self.target = 0.0, 0
            self._toast(t, "board reset", DIM)
        elif name == "JMP" and len(f) >= 8:
            self.state = f[0]
            self.score, self.alt, self.vy, self.coins = (num(x, 0) for x in f[1:5])
            self.bank, self.revives, self.cost = num(f[5], 0), num(f[6], 0), num(f[7], 10)
            if self.state in ("PLAY", "REVIVE", "PAUSE"):
                self.alt_chart.add(t, altitude=self.alt)
            self._sync(t)
        elif name == "COIN" and len(f) >= 2:
            self.coins, self.bank = num(f[0], 0), num(f[1], 0)
            self._toast(t, "+coin", GOLD)
        elif name == "REVIVE" and len(f) >= 3:
            self._toast(t, f"REVIVED  -{f[0]}", GOOD)
            self.bank, self.revives = num(f[1], 0), num(f[2], 0)
        elif name == "RUN" and len(f) >= 4:
            run = {"score": num(f[0], 0), "coins": num(f[1], 0), "revives": num(f[2], 0),
                   "time": time.strftime("%H:%M")}
            self.wallet["runs"] = (self.wallet["runs"] + [run])[-50:]
            if f[3] == "1":
                self._toast(t, "NEW BEST!", GOLD)
            self._save()
        elif name == "WALLET" and len(f) >= 2:
            self.bank, self.board_best = num(f[0], 0), num(f[1], 0)
            self._sync(t)

    def _sync(self, t):
        """Restore the saved bank after a reset; save the board's once it has it."""
        if self.bank is None:
            return
        if not self.synced:
            if self.bank >= (self.target or self.wallet["bank"]):
                self.synced = True
                if self.target:
                    self.note = f"bank restored: {self.target} coins"
            elif self.state in ("MENU", "OVER", "?") and t - self.offered > RETRY_S:
                # Coins the board holds now were earned since its reset: keep
                # them, on top of what was saved.
                if not self.target:
                    self.target = self.wallet["bank"] + self.bank
                self.station.send_line(frame(f"BANK,{self.target}"))
                self.offered = t
                self.note = f"restoring the saved bank ({self.target} coins)..."
            if not self.synced:
                return
        if self.bank != self.wallet["bank"] or self.board_best > self.wallet["best"]:
            self._save()

    def _save(self):
        if self.synced and self.bank is not None:
            self.wallet["bank"] = self.bank
        self.wallet["best"] = max(self.wallet["best"], self.board_best, self.score if self.state == "OVER" else 0)
        if not store(self.wallet):
            self.note = f"could not write {SAVE}"

    def _toast(self, t, text, colour):
        self.toasts.append((t, text, colour))
        while len(self.toasts) > 6:
            self.toasts.popleft()

    # ---- drawing ------------------------------------------------------------
    def draw(self):
        c, w, h = self.c, self.w, self.h
        c.delete("all")
        c.configure(bg=BG)
        big, huge = self.fnt(16, True), self.fnt(30, True)
        now = time.monotonic()

        # left column: the numbers that matter
        x = 16
        c.create_text(x, 10, anchor="nw", fill=DIM, font=self.fnt(11), text="BANK")
        bank = "-" if self.bank is None else str(self.bank)
        c.create_text(x, 28, anchor="nw", fill=GOLD, font=huge, text=f"{bank} c")
        afford = self.bank is not None and self.bank >= self.cost
        c.create_text(x, 28 + huge[1] * 1.9, anchor="nw", font=big,
                      fill=GOOD if afford else BAD,
                      text=f"next revive {self.cost} c  {'OK' if afford else 'too few'}")
        y = 28 + huge[1] * 1.9 + big[1] * 2.4
        rows = [("state", self.state), ("score", self.score), ("altitude", f"{self.alt} px"),
                ("coins this run", self.coins), ("revives this run", self.revives),
                ("best ever", max(self.wallet["best"], self.board_best))]
        for k, v in rows:
            c.create_text(x, y, anchor="nw", fill=DIM, font=self.fnt(12), text=k)
            c.create_text(x + self.fnt(12)[1] * 13, y, anchor="nw", fill=FG, font=self.fnt(12, True), text=str(v))
            y += self.fnt(12)[1] * 1.9

        # the climb: a gauge of the vertical speed and a strip chart of altitude
        gx = int(w * 0.42)
        ch = max(80, int(h * 0.45))
        self.alt_chart.draw(c, gx, 14, w - gx - 14, ch, "altitude, last 30 s", font=FONT)
        # vy is 1/1024 px per 10 ms tick: -1280 (falling fast) .. 1640 (spring)
        vy = max(-1280, min(1640, self.vy))
        bar_y0, bar_h = 24 + ch, 16
        c.create_rectangle(gx, bar_y0, w - 14, bar_y0 + bar_h, outline=GRID)
        mid = gx + (w - 14 - gx) * 1280 / 2920
        end = gx + (w - 14 - gx) * (vy + 1280) / 2920
        c.create_rectangle(min(mid, end), bar_y0 + 2, max(mid, end), bar_y0 + bar_h - 2,
                           fill=GOOD if vy > 0 else BAD, width=0)
        c.create_text(gx, bar_y0 + bar_h + 4, anchor="nw", fill=DIM, font=FONT,
                      text=f"vertical speed {vy * 100 / 1024:+.0f} px/s")

        # the run history, newest first
        ty = bar_y0 + bar_h + 30
        c.create_text(gx, ty, anchor="nw", fill=FG, font=FONT_BIG, text="runs")
        ty += 26
        c.create_text(gx, ty, anchor="nw", fill=DIM, font=FONT, text=f"{'time':<7}{'score':>7}{'coins':>7}{'revives':>9}")
        for i, r in enumerate(reversed(self.wallet["runs"][-10:])):
            ty += 16
            if ty > h - 30:
                break
            c.create_text(gx, ty, anchor="nw", fill=FG if i == 0 else DIM, font=FONT,
                          text=f"{r.get('time', ''):<7}{r['score']:>7}{r['coins']:>7}{r['revives']:>9}")

        # toasts fade after 2 s
        tx = 16
        for t, text, col in list(self.toasts):
            if now - t > 2.0:
                continue
            c.create_text(tx, h - 40, anchor="nw", fill=col, font=big, text=text)
            tx += big[1] * (len(text) + 2) * 0.75
        c.create_text(16, h - 16, anchor="w", fill=DIM, font=FONT, text=self.note)
