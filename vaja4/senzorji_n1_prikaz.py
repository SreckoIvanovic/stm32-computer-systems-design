#!/usr/bin/env python3
"""
senzorji_n1_prikaz.py - sprotni prikaz pospeska X (STM32F3Discovery, USB CDC)

Zagon:   python senzorji_n1_prikaz.py COM3          (Windows)
         python senzorji_n1_prikaz.py /dev/ttyACM0  (Linux)

Vrstica s ploscice:  stevilka_vzorca;cas_ms;x_mg<CR><LF>

Zgradba:
  - bralna nit:   bere vrata (neodvisno od grafa), zbira bajte do LF,
                  preveri vrstico in veljavne vzorce da v vrsto (queue)
  - glavna nit:   matplotlib; FuncAnimation vsakih 50 ms (20x/s) pobere VSE
                  vzorce iz vrste, posodobi graf, mejni crti, zadnjo vrednost
                  in stevilo manjkajocih vzorcev
"""

import sys
import threading
import time
import queue
from collections import deque

import serial
import matplotlib.pyplot as plt
from matplotlib.animation import FuncAnimation

WINDOW_S = 10.0
REFRESH_MS = 50
LIMIT_MG = 700
MAX_LINE = 64

def parse_line(raw):
    """bytes brez LF -> (n, t_ms, x_mg) ali None, ce vrstica ni veljavna."""
    if not raw.endswith(b"\r"):
        return None
    try:
        parts = raw[:-1].decode("ascii").split(";")
    except UnicodeDecodeError:
        return None
    if len(parts) != 3:
        return None
    try:
        n, t_ms, x_mg = (int(p) for p in parts)
    except ValueError:
        return None
    if n < 0 or t_ms < 0:
        return None
    return n, t_ms, x_mg

class Reader(threading.Thread):
    """Bere serijska vrata v svoji niti, da branje ne zamrzne grafa."""

    def __init__(self, port):
        super().__init__(daemon=True)
        self.ser = serial.serial_for_url(port, 115200, timeout=0.1)
        self.q = queue.Queue()
        self.stop = threading.Event()
        self.bad_lines = 0

    def run(self):
        time.sleep(0.2)
        self.ser.reset_input_buffer()
        buf = bytearray()
        first = True
        while not self.stop.is_set():
            try:
                data = self.ser.read(self.ser.in_waiting or 1)
            except (serial.SerialException, OSError) as e:
                self.q.put(("error", str(e)))
                return
            if not data:
                continue
            buf += data
            while True:
                i = buf.find(b"\n")
                if i < 0:
                    if len(buf) > MAX_LINE:
                        buf.clear()
                        self.bad_lines += 1
                        first = True
                    break
                raw = bytes(buf[:i])
                del buf[:i + 1]
                if first:
                    first = False
                    continue
                s = parse_line(raw)
                if s is None:
                    self.bad_lines += 1
                else:
                    self.q.put(("sample", s))

    def close(self):
        self.stop.set()
        self.join(timeout=1.0)
        self.ser.close()

def main():
    if len(sys.argv) != 2:
        print("Uporaba: python senzorji_n1_prikaz.py <vrata>   npr. COM3 ali /dev/ttyACM0")
        return 2
    port = sys.argv[1]
    try:
        reader = Reader(port)
    except serial.SerialException as e:
        print(f"Vrat {port} ni mogoce odpreti: {e}")
        return 1
    reader.start()

    t_data = deque()
    x_data = deque()
    st = {"last_n": None, "missing": 0, "received": 0, "last_x": None, "err": None}

    fig, ax = plt.subplots(figsize=(10, 5))
    line, = ax.plot([], [], "-", lw=1.2, label="X")
    ax.axhline(LIMIT_MG, color="red", ls="--", lw=1, label="+700 mg")
    ax.axhline(-LIMIT_MG, color="red", ls="--", lw=1, label="-700 mg")
    ax.set_xlabel("cas [s]")
    ax.set_ylabel("pospesek X [mg]")
    ax.set_title(f"Pospesek X - {port}")
    ax.set_ylim(-1500, 1500)
    ax.grid(True, alpha=0.3)
    ax.legend(loc="upper left")
    info = ax.text(1.01, 0.5, "", transform=ax.transAxes, va="center",
                   family="monospace", fontsize=11)
    fig.subplots_adjust(right=0.75)

    def update(_frame):
        while True:
            try:
                kind, val = reader.q.get_nowait()
            except queue.Empty:
                break
            if kind == "error":
                st["err"] = val
                continue
            n, t_ms, x_mg = val
            if st["last_n"] is not None and n <= st["last_n"]:
                t_data.clear()
                x_data.clear()
            elif st["last_n"] is not None and n > st["last_n"] + 1:
                st["missing"] += n - st["last_n"] - 1
            st["last_n"] = n
            st["received"] += 1
            st["last_x"] = x_mg
            t_data.append(t_ms / 1000.0)
            x_data.append(x_mg)

        if t_data:
            t_end = t_data[-1]
            while t_data and t_data[0] < t_end - WINDOW_S:
                t_data.popleft()
                x_data.popleft()
            line.set_data(t_data, x_data)
            ax.set_xlim(max(0.0, t_end - WINDOW_S), max(WINDOW_S, t_end))

        last = "-" if st["last_x"] is None else f"{st['last_x']:+d} mg"
        txt = (f"zadnja X:\n  {last}\n\n"
               f"prejetih:\n  {st['received']}\n\n"
               f"manjkajocih:\n  {st['missing']}\n\n"
               f"napacnih vrstic:\n  {reader.bad_lines}")
        if st["err"]:
            txt += f"\n\nNAPAKA:\n  {st['err'][:30]}"
        info.set_text(txt)
        return line, info

    anim = FuncAnimation(fig, update, interval=REFRESH_MS, blit=False,
                         cache_frame_data=False)
    try:
        plt.show()
    finally:
        reader.close()
        print(f"Prejetih: {st['received']}, manjkajocih: {st['missing']}, "
              f"napacnih vrstic: {reader.bad_lines}")
    del anim
    return 0

if __name__ == "__main__":
    sys.exit(main())
