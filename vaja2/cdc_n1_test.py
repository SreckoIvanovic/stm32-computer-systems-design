#!/usr/bin/env python3
"""
cdc_n1_test.py - preverjanje firmware-a USB CDC (besedilni in binarni protokol)
za razvojno ploščico STM32F3Discovery.

Uporaba:
    python cdc_n1_test.py COM3              # vsi obvezni preizkusi
    python cdc_n1_test.py COM5 --led-demo   # vizualni preizkus LED
    python cdc_n1_test.py /dev/ttyACM0      # Linux

Program:
  * izpiše vsak poslani in prejeti podatek (hex + besedilo),
  * primerja CELOTEN odgovor s pričakovanim (vključno s CR LF oz. binarnim CHK),
  * ob napaki izpiše pričakovani in dejanski rezultat,
  * vse hkrati zapisuje v cdc_n1_rezultati.txt,
  * na koncu izpiše USPEH ali NAPAKA in vrne izhodno kodo 0 / 1,
  * binarne okvirje sestavlja in razčlenjuje glede na LEN,
  * po vsaki zahtevi počaka na celoten odgovor, preden pošlje naslednjo.
"""

import argparse
import datetime
import os
import sys
import time

try:
    import serial
except ImportError:
    print("Manjka knjižnica pyserial:  python -m pip install pyserial")
    sys.exit(2)

BAUDRATE = 115200
TIMEOUT = 0.5
SPLIT_PAUSE = 0.05
RESULTS_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                            "cdc_n1_rezultati.txt")

SOF_REQ = 0xA5
SOF_RSP = 0x5A
LEN_MIN = 2
LEN_MAX = 10
CMD_SET = 0x10
CMD_GET = 0x11
CMD_ECHO = 0x13
ST_OK = 0x00
ST_BAD_CMD = 0x01
ST_BAD_NDATA = 0x02
ST_BAD_CHK = 0x03

STATUS_NAMES = {ST_OK: "uspeh", ST_BAD_CMD: "neznan CMD",
                ST_BAD_NDATA: "napačno število podatkov", ST_BAD_CHK: "napačen CHK"}
CMD_NAMES = {CMD_SET: "SET", CMD_GET: "GET", CMD_ECHO: "ECHO"}

LED_DEMO_VALUES = [0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0xA5, 0x5A, 0xFF, 0x00]

class Log:
    """Izpis na zaslon in hkrati v datoteko z rezultati."""

    def __init__(self, path, mode):
        self.f = open(path, mode, encoding="utf-8")

    def __call__(self, text=""):
        print(text, flush=True)
        self.f.write(text + "\n")
        self.f.flush()

    def close(self):
        self.f.close()

def hexs(data):
    return " ".join(f"{b:02X}" for b in data) if data else "(nič)"

def show(data):
    """Bajti kot hex in kot berljivo besedilo (CR/LF/ostali kontrolni znaki vidno)."""
    txt = ""
    for b in data:
        if b == 0x0D:
            txt += "<CR>"
        elif b == 0x0A:
            txt += "<LF>"
        elif 0x20 <= b < 0x7F:
            txt += chr(b)
        else:
            txt += f"<{b:02X}>"
    return f"[{hexs(data)}]  \"{txt}\""

def xor_all(data):
    c = 0
    for b in data:
        c ^= b
    return c

def build_frame(sof, seq, code, data=b""):
    """Sestavi okvir: SOF | LEN | SEQ | CMD/STATUS | DATA... | CHK.
    LEN = število bajtov od SEQ do zadnjega DATA = 2 + len(data)."""
    data = bytes(data)
    length = 2 + len(data)
    body = bytes([sof, length, seq & 0xFF, code & 0xFF]) + data
    return body + bytes([xor_all(body)])

def parse_frame(frame):
    """Razčleni okvir glede na LEN; vrne slovar polj (ali None, če okvir ni popoln)."""
    if len(frame) < 2:
        return None
    length = frame[1]
    if len(frame) != length + 3:
        return None
    return {
        "SOF": frame[0],
        "LEN": length,
        "SEQ": frame[2],
        "CODE": frame[3],
        "DATA": bytes(frame[4:4 + length - 2]),
        "CHK": frame[-1],
        "CHK_OK": xor_all(frame[:-1]) == frame[-1],
    }

def describe_frame(frame, request):
    p = parse_frame(frame)
    if p is None:
        return "(nepopoln okvir)"
    code_name = "CMD" if request else "STATUS"
    extra = CMD_NAMES.get(p["CODE"], "?") if request else STATUS_NAMES.get(p["CODE"], "?")
    return (f"LEN={p['LEN']:02X} SEQ={p['SEQ']:02X} {code_name}={p['CODE']:02X}({extra}) "
            f"DATA=[{hexs(p['DATA'])}] CHK={p['CHK']:02X}"
            + ("" if p["CHK_OK"] else " (CHK NAPAČEN!)"))

class Tester:
    def __init__(self, ser, log):
        self.ser = ser
        self.log = log
        self.passed = 0
        self.failed = 0
        self.seq = 0x01
        self.text_table = []
        self.bin_table = []
        self.btn_results = []
        self.last_rx = b""

    def send(self, data, parts=None):
        """Pošlje podatke; parts = seznam delov za razdeljeno pošiljanje (več klicev write())."""
        chunks = parts if parts else [data]
        for i, chunk in enumerate(chunks):
            if len(chunks) > 1:
                self.log(f"  TX (del {i + 1}/{len(chunks)}, write()): {show(chunk)}")
            else:
                self.log(f"  TX: {show(chunk)}")
            self.ser.write(chunk)
            self.ser.flush()
            if len(chunks) > 1 and i < len(chunks) - 1:
                time.sleep(SPLIT_PAUSE)

    def read_line(self):
        """Prebere celoten besedilni odgovor (do vključno LF) ali kar pride v času TIMEOUT."""
        data = self.ser.read_until(b"\n", 256)
        self.log(f"  RX: {show(data)}")
        return data

    def read_frame(self):
        """Prebere binarni odgovor glede na LEN: SOF, LEN, nato še LEN+1 bajtov."""
        head = self.ser.read(2)
        if len(head) < 2:
            self.log(f"  RX: {show(head)}  (ni celotne glave okvira)")
            return head
        length = head[1]
        if head[0] != SOF_RSP or not (LEN_MIN <= length <= LEN_MAX):
            rest = self.ser.read(self.ser.in_waiting)
            data = head + rest
            self.log(f"  RX: {show(data)}  (neveljaven SOF/LEN)")
            return data
        rest = self.ser.read(length + 1)
        data = head + rest
        self.log(f"  RX: [{hexs(data)}]  -> {describe_frame(data, request=False)}")
        return data

    def no_extra(self, wait=False):
        """Preveri, da po odgovoru ne pride nič več (npr. samo EN ERR LEN)."""
        if wait:
            extra = self.ser.read(256)
        else:
            time.sleep(0.02)
            extra = self.ser.read(self.ser.in_waiting) if self.ser.in_waiting else b""
        if extra:
            self.log(f"  RX (odvečno): {show(extra)}")
        return extra

    def check(self, name, expected, actual, extra=b""):
        ok = (actual == expected) and not extra
        if ok:
            self.passed += 1
            self.log(f"  [OK]     {name}")
        else:
            self.failed += 1
            self.log(f"  [NAPAKA] {name}")
            self.log(f"           pričakovano: {show(expected)}")
            self.log(f"           dejansko:    {show(actual)}")
            if extra:
                self.log(f"           odvečni bajti po odgovoru: {show(extra)}")
        return ok

    def text(self, name, request, expected, parts=None, wait_extra=False, table=False):
        self.log(f"- {name}")
        self.send(request, parts)
        actual = self.read_line()
        self.last_rx = actual
        extra = self.no_extra(wait=wait_extra)
        ok = self.check(name, expected, actual, extra)
        if table:
            self.text_table.append((request, actual))
        return ok

    def text_get(self, expected_v, label="GET"):
        return self.text(f"{label} -> OK GET {expected_v:02X}", b"GET\n",
                         f"OK GET {expected_v:02X}\r\n".encode())

    def next_seq(self):
        s = self.seq
        self.seq = (self.seq + 1) & 0xFF
        return s

    def binary(self, name, request, expected, parts=None, table=False):
        self.log(f"- {name}")
        self.log(f"  zahteva: {describe_frame(request, request=True)}")
        self.send(request, parts)
        actual = self.read_frame()
        extra = self.no_extra()
        ok = self.check(name, expected, actual, extra)
        if table:
            self.bin_table.append((request, actual))
        return ok

    def bin_cmd(self, name, cmd, data=b"", exp_status=ST_OK, exp_data=None, parts_split=None,
                corrupt_chk=False, table=True):
        seq = self.next_seq()
        req = build_frame(SOF_REQ, seq, cmd, data)
        if corrupt_chk:
            req = req[:-1] + bytes([req[-1] ^ 0xFF])
        exp = build_frame(SOF_RSP, seq, exp_status, exp_data if exp_data is not None else b"")
        parts = None
        if parts_split:
            parts, pos = [], 0
            for cut in parts_split + [len(req)]:
                parts.append(req[pos:cut])
                pos = cut
        return self.binary(name, req, exp, parts=parts, table=table)

    def bin_get(self, expected_v):
        return self.bin_cmd(f"binarni GET -> v = {expected_v:02X}", CMD_GET,
                            exp_data=bytes([expected_v]), table=False)

def tests_text(t):
    log = t.log
    log("\n=== BESEDILNI PROTOKOL ===")

    log("\n--- Začetno stanje ---")
    t.text("RESET<CR><LF> -> OK RESET 00", b"RESET\r\n", b"OK RESET 00\r\n", table=True)
    t.text("PING<LF> -> OK PONG", b"PING\n", b"OK PONG\r\n", table=True)
    t.text("GET<LF> -> OK GET 00", b"GET\n", b"OK GET 00\r\n", table=True)

    log("\n--- SET in GET ---")
    for i, val in enumerate([0x01, 0x80, 0xA5, 0x5A, 0xFF, 0x00]):
        t.text(f"SET {val:02X} -> OK SET {val:02X}", f"SET {val:02X}\n".encode(),
               f"OK SET {val:02X}\r\n".encode(), table=(i == 2))
        t.text_get(val)

    log("\n--- Napake (v ostane nespremenjen) ---")
    t.text("SET 5A (izhodiščna vrednost za preverjanje napak)", b"SET 5A\n", b"OK SET 5A\r\n")
    errors = [
        ("prazna vrstica <LF> -> ERR EMPTY", b"\n", b"ERR EMPTY\r\n", True),
        ("prazna vrstica <CR><LF> -> ERR EMPTY", b"\r\n", b"ERR EMPTY\r\n", False),
        ("UNKNOWN -> ERR CMD", b"UNKNOWN\n", b"ERR CMD\r\n", True),
        ("SET A -> ERR ARG", b"SET A\n", b"ERR ARG\r\n", True),
        ("SET a5 (male črke) -> ERR ARG", b"SET a5\n", b"ERR ARG\r\n", False),
        ("SET 100 -> ERR ARG", b"SET 100\n", b"ERR ARG\r\n", True),
        ("GET 1 -> ERR ARG", b"GET 1\n", b"ERR ARG\r\n", False),
        ("'PING ' (odvečen presledek) -> ERR ARG", b"PING \n", b"ERR ARG\r\n", False),
        ("ping (male črke) -> ERR CMD", b"ping\n", b"ERR CMD\r\n", False),
    ]
    for name, req, exp, tab in errors:
        t.text(name, req, exp, table=tab)
        t.text_get(0x5A, "GET po napaki")

    log("\n--- Predolga vrstica ---")
    line32 = b"X" * 32
    t.text("natanko 32 znakov + <CR><LF> (meja) -> ERR CMD, ne ERR LEN",
           line32 + b"\r\n", b"ERR CMD\r\n")
    line33 = b"A" * 33
    t.text("33 znakov pred <LF> -> en sam ERR LEN", line33 + b"\n", b"ERR LEN\r\n",
           wait_extra=True, table=True)
    t.text("PING po predolgi vrstici -> OK PONG", b"PING\n", b"OK PONG\r\n")
    line100 = (b"SET 11 " * 15)[:100]
    t.text("100 znakov (več USB-paketov) pred <LF> -> en sam ERR LEN", line100 + b"\n",
           b"ERR LEN\r\n", wait_extra=True)
    t.text("PING po predolgi vrstici -> OK PONG", b"PING\n", b"OK PONG\r\n")
    t.text_get(0x5A, "GET po predolgi vrstici (v nespremenjen)")

    log("\n--- Razdeljen ukaz ---")
    t.text("SET A5<CR><LF> v treh klicih write(): 'SE' | 'T A5<CR>' | '<LF>'",
           b"SET A5\r\n", b"OK SET A5\r\n", parts=[b"SE", b"T A5\r", b"\n"])
    t.text_get(0xA5)

def tests_button(t):
    log = t.log
    log("\n=== PREIZKUS UPORABNIŠKE TIPKE (PA0) ===")
    steps = [("Spustite tipko", b"OK BTN 0\r\n"),
             ("Pritisnite in držite tipko", b"OK BTN 1\r\n"),
             ("Spustite tipko", b"OK BTN 0\r\n")]
    for i, (prompt, exp) in enumerate(steps, 1):
        log(f"\n{i}. {prompt}")
        try:
            input(f"   {prompt} in pritisnite Enter ... ")
        except EOFError:
            pass
        log("   (Enter pritisnjen)")
        t.text(f"BTN -> {exp.decode().strip()}", b"BTN\n", exp, table=False)
        t.btn_results.append(t.last_rx)
    log("\nIzpis odgovorov tipke:")
    for rx in t.btn_results:
        log(f"   {show(rx).split('  ', 1)[1]}")

def tests_binary(t):
    log = t.log
    log("\n=== BINARNI PROTOKOL ===")

    log("\n--- SET in GET ---")
    t.seq = 0x01
    t.bin_cmd("SEQ=01: SET v = C3", CMD_SET, b"\xC3", exp_data=b"\xC3")
    t.bin_cmd("naslednji SEQ: GET -> C3", CMD_GET, exp_data=b"\xC3")

    log("\n--- Spremenljiva dolžina (ECHO) ---")
    t.bin_cmd("ECHO 00 A5 0A FF -> isti štirje bajti", CMD_ECHO, b"\x00\xA5\x0A\xFF",
              exp_data=b"\x00\xA5\x0A\xFF")
    t.bin_get(0xC3)
    t.bin_cmd("ECHO brez podatkov (LEN=2)", CMD_ECHO, b"", exp_data=b"", table=False)
    t.bin_cmd("ECHO 8 bajtov (LEN=10, največ) z 0D 0A A5", CMD_ECHO,
              b"\x0D\x0A\xA5\x5A\x01\x02\x03\x04", exp_data=b"\x0D\x0A\xA5\x5A\x01\x02\x03\x04",
              table=False)
    t.bin_get(0xC3)

    log("\n--- Napake (odgovor vsebuje nespremenjen v = C3) ---")
    t.bin_cmd("neznan CMD 0x7F -> STATUS 01", 0x7F, b"", exp_status=ST_BAD_CMD, exp_data=b"\xC3")
    t.bin_get(0xC3)
    t.bin_cmd("GET z enim podatkom -> STATUS 02", CMD_GET, b"\x55", exp_status=ST_BAD_NDATA,
              exp_data=b"\xC3")
    t.bin_get(0xC3)
    t.bin_cmd("SET z dvema podatkoma -> STATUS 02", CMD_SET, b"\x11\x22", exp_status=ST_BAD_NDATA,
              exp_data=b"\xC3", table=False)
    t.bin_get(0xC3)
    t.bin_cmd("SET 00 s pokvarjenim CHK -> STATUS 03 (prejeti SEQ)", CMD_SET, b"\x00",
              exp_status=ST_BAD_CHK, exp_data=b"\xC3", corrupt_chk=True)
    t.bin_get(0xC3)

    log("\n--- LEN izven 2..10: okvir zavržen brez odgovora, bajti do 0xA5 ignorirani ---")
    junk = bytes([SOF_REQ, 0x0B, 0x01, 0x10, 0x00]) + b"PING\n"
    t.log("- LEN = 0B -> brez odgovora")
    t.send(junk)
    extra = t.no_extra(wait=True)
    t.check("LEN = 0B -> brez odgovora (tudi 'PING<LF>' za njim se ignorira)", b"", b"", extra)
    t.bin_get(0xC3)

    log("\n--- Razdeljen okvir ---")
    t.bin_cmd("GET v treh klicih write(): A5 | LEN SEQ | CMD CHK", CMD_GET, exp_data=b"\xC3",
              parts_split=[1, 3], table=False)
    t.bin_cmd("SET C3 po bajtih (6 klicev write())", CMD_SET, b"\xC3", exp_data=b"\xC3",
              parts_split=[1, 2, 3, 4, 5], table=False)

def tests_shared(t):
    log = t.log
    log("\n=== SKUPNO STANJE (besedilni <-> binarni) ===")
    t.text("besedilni SET A5", b"SET A5\n", b"OK SET A5\r\n")
    t.bin_cmd("binarni GET -> A5", CMD_GET, exp_data=b"\xA5")
    t.bin_cmd("binarni SET 5A", CMD_SET, b"\x5A", exp_data=b"\x5A", table=False)
    t.text("besedilni GET -> OK GET 5A", b"GET\n", b"OK GET 5A\r\n", table=True)
    log("\n--- Okvir in vrstica zaporedoma, brez ponastavitve ---")
    req = build_frame(SOF_REQ, t.next_seq(), CMD_GET)
    exp = build_frame(SOF_RSP, req[2], ST_OK, b"\x5A")
    t.binary("binarni GET -> 5A", req, exp)
    t.text("takoj za njim PING", b"PING\n", b"OK PONG\r\n")
    t.text("RESET<CR><LF> -> OK RESET 00 (pospravimo za seboj)", b"RESET\r\n", b"OK RESET 00\r\n")

def print_tables(t):
    log = t.log
    log("\n=== TABELA BESEDILNIH UKAZOV (za poročilo) ===")
    log(f"{'Zahteva':<40} | Odgovor")
    for req, rsp in t.text_table:
        log(f"{show(req).split('  ', 1)[1]:<40} | {show(rsp).split('  ', 1)[1]}")
    log("\n=== TABELA BINARNIH ZAHTEV IN ODGOVOROV (za poročilo) ===")
    log(f"{'smer':<8}{'okvir':<36}LEN SEQ CMD/ST DATA                     CHK")
    for req, rsp in t.bin_table:
        for kind, fr in (("zahteva", req), ("odgovor", rsp)):
            p = parse_frame(fr)
            if p is None:
                log(f"{kind:<8}{hexs(fr):<36}(nepopoln)")
                continue
            log(f"{kind:<8}{hexs(fr):<36}{p['LEN']:02X}  {p['SEQ']:02X}  {p['CODE']:02X}     "
                f"{hexs(p['DATA']):<24} {p['CHK']:02X}")

def open_port(port, log):
    ser = serial.Serial(port=port, baudrate=BAUDRATE, bytesize=serial.EIGHTBITS,
                        parity=serial.PARITY_NONE, stopbits=serial.STOPBITS_ONE,
                        timeout=TIMEOUT, write_timeout=TIMEOUT)
    log(f"Vrata {port} odprta: {BAUDRATE} bit/s, 8 podatkovnih bitov, brez paritete, "
        f"1 stop bit, časovna omejitev {int(TIMEOUT * 1000)} ms")
    time.sleep(0.1)
    ser.reset_input_buffer()
    return ser

def led_demo(port):
    log = Log(RESULTS_FILE, "a")
    log("\n" + "=" * 70)
    log(f"VIZUALNI PREIZKUS LED (--led-demo)  {datetime.datetime.now():%Y-%m-%d %H:%M:%S}")
    log("=" * 70)
    try:
        ser = open_port(port, log)
    except serial.SerialException as e:
        log(f"Vrat {port} ni mogoče odpreti: {e}")
        log("NAPAKA")
        log.close()
        return 2
    t = Tester(ser, log)
    log("Vsaka vrednost ostane prikazana 1 s. Pričakovano:")
    log("  01..80 -> po ena LED od PE08 do PE15, A5 / 5A -> vzorec bitov, FF -> vse, 00 -> nobena")
    for val in LED_DEMO_VALUES:
        leds = [f"PE{8 + i:02d}" for i in range(8) if val & (1 << i)]
        log(f"\nv = {val:02X} = {val:08b}b  -> svetijo: {', '.join(leds) if leds else 'nobena'}")
        t.text(f"SET {val:02X} -> OK SET {val:02X}", f"SET {val:02X}\n".encode(),
               f"OK SET {val:02X}\r\n".encode())
        time.sleep(1.0)
    ser.close()
    ok = t.failed == 0
    log(f"\nPovzetek: {t.passed} uspešnih, {t.failed} neuspešnih preverjanj")
    log("USPEH" if ok else "NAPAKA")
    log.close()
    return 0 if ok else 1

def run_tests(port, skip_btn):
    log = Log(RESULTS_FILE, "w")
    log("=" * 70)
    log(f"cdc_n1_test.py  -  {datetime.datetime.now():%Y-%m-%d %H:%M:%S}")
    log("=" * 70)
    try:
        ser = open_port(port, log)
    except serial.SerialException as e:
        log(f"Vrat {port} ni mogoče odpreti: {e}")
        log("NAPAKA")
        log.close()
        return 2

    t = Tester(ser, log)
    t.btn_results = []
    try:
        tests_text(t)
        if skip_btn:
            log("\n=== PREIZKUS UPORABNIŠKE TIPKE izpuščen (--no-btn) ===")
            t.failed += 1
        else:
            tests_button(t)
        tests_binary(t)
        tests_shared(t)
    except serial.SerialException as e:
        t.failed += 1
        log(f"\n[NAPAKA] komunikacija prekinjena: {e}")
    finally:
        ser.close()

    print_tables(t)
    log("\n" + "=" * 70)
    log(f"Povzetek: {t.passed} uspešnih, {t.failed} neuspešnih preverjanj")
    ok = t.failed == 0
    log("USPEH" if ok else "NAPAKA")
    log.close()
    return 0 if ok else 1

def main():
    ap = argparse.ArgumentParser(description="Preverjanje USB CDC firmware-a (vaja N1).")
    ap.add_argument("port", help="ime vrat, npr. COM3 ali /dev/ttyACM0")
    ap.add_argument("--led-demo", action="store_true", help="vizualni preizkus LED")
    ap.add_argument("--no-btn", action="store_true",
                    help="izpusti interaktivni preizkus tipke (rezultat je potem NAPAKA)")
    args = ap.parse_args()
    if args.led_demo:
        code = led_demo(args.port)
    else:
        code = run_tests(args.port, args.no_btn)
    sys.exit(code)

if __name__ == "__main__":
    main()
