#!/usr/bin/env python3
"""A minimal Synergy 1.6 server for testing Synergy clients (asynergyc) without a PC.

Protocol (each message has a 4-byte big-endian length in front):
  server -> "Synergy" u16 major u16 minor
  client -> "Synergy" u16 major u16 minor, string name (u32 length + bytes)
  server -> QINF                       client -> DINF x y w h warp mx my (7 x i16)
  server -> CIAK, CROP, DSOP n (pairs)
  server -> CALV every 3 s             client -> CALV
  then the script: CINN x y seq mask (enter), DMMV x y (absolute), DMDN/DMUP button,
  DKDN/DKUP id mask button (id = X11 keysym, button = X11 key code), COUT (leave).

The script runs once the client has answered QINF; it is given with --script as lines
"<seconds> <command> <args>" (move x y, down b, up b, click b, type text, key keysym keycode,
enter, leave). Everything sent and received is logged with a time stamp.
"""
import argparse, socket, struct, threading, time

# X11 key codes (evdev) of US-layout characters: what a Linux server sends as "button"
XKEYCODE = {}
for i, c in enumerate("1234567890"):
    XKEYCODE[c] = 10 + i
for row, base in (("qwertyuiop", 24), ("asdfghjkl", 38), ("zxcvbnm", 52)):
    for i, c in enumerate(row):
        XKEYCODE[c] = base + i
XKEYCODE.update({" ": 65, "-": 20, "=": 21, ",": 59, ".": 60, "/": 61, ";": 47, "'": 48})
SHIFTED = {"!": "1", "@": "2", "#": "3", "$": "4", "%": "5", "^": "6", "&": "7", "*": "8",
           "(": "9", ")": "0", "_": "-", "+": "=", "<": ",", ">": ".", "?": "/", ":": ";", '"': "'"}
KEY_SHIFT_L, KC_SHIFT_L, MASK_SHIFT = 0xFFE1, 50, 0x0001
KEY_RETURN, KC_RETURN = 0xFF0D, 36

t0 = time.time()


def log(*a):
    print("%7.3f" % (time.time() - t0), *a, flush=True)


class Conn:
    def __init__(self, s):
        self.s = s
        self.lock = threading.Lock()
        self.seq = 1

    def send(self, data, quiet=False):
        with self.lock:
            self.s.sendall(struct.pack(">I", len(data)) + data)
        if not quiet:
            log("->", data[:4].decode("latin-1"), data[4:].hex())

    def recv(self):
        hdr = self._exact(4)
        n = struct.unpack(">I", hdr)[0]
        return self._exact(n)

    def _exact(self, n):
        b = b""
        while len(b) < n:
            c = self.s.recv(n - len(b))
            if not c:
                raise EOFError
            b += c
        return b

    # the script's commands
    def enter(self, x=10, y=10):
        self.send(b"CINN" + struct.pack(">hhIH", x, y, self.seq, 0))
        self.seq += 1

    def leave(self):
        self.send(b"COUT")

    def move(self, x, y):
        self.send(b"DMMV" + struct.pack(">hh", x, y))

    def button(self, down, b):
        self.send((b"DMDN" if down else b"DMUP") + struct.pack(">b", b))

    def key(self, down, keysym, keycode, mask=0):
        if down:
            self.send(b"DKDN" + struct.pack(">HHH", keysym, mask, keycode))
        else:
            self.send(b"DKUP" + struct.pack(">HHH", keysym, mask, keycode))

    def type(self, text):
        for ch in text:
            if ch == "\n":
                self.key(True, KEY_RETURN, KC_RETURN)
                time.sleep(0.05)
                self.key(False, KEY_RETURN, KC_RETURN)
                time.sleep(0.15)
                continue
            shift = ch.isupper() or ch in SHIFTED
            base = SHIFTED.get(ch, ch.lower())
            kc = XKEYCODE.get(base)
            if kc is None:
                log("no key code for", repr(ch))
                continue
            mask = MASK_SHIFT if shift else 0
            if shift:
                self.key(True, KEY_SHIFT_L, KC_SHIFT_L, 0)
            self.key(True, ord(ch), kc, mask)
            time.sleep(0.05)
            self.key(False, ord(ch), kc, mask)
            if shift:
                self.key(False, KEY_SHIFT_L, KC_SHIFT_L, MASK_SHIFT)
            time.sleep(0.15)


def run_script(c, lines):
    start = time.time()
    for line in lines:
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        at, cmd, *rest = line.split(" ", 2)
        rest = rest[0] if rest else ""
        while time.time() - start < float(at):
            time.sleep(0.02)
        a = rest.split()
        if cmd == "enter":
            c.enter(*(int(v) for v in a))
        elif cmd == "leave":
            c.leave()
        elif cmd == "move":
            c.move(int(a[0]), int(a[1]))
        elif cmd in ("down", "up"):
            c.button(cmd == "down", int(a[0]) if a else 1)
        elif cmd == "click":
            b = int(a[0]) if a else 1
            c.button(True, b)
            time.sleep(0.1)
            c.button(False, b)
        elif cmd == "type":
            c.type(rest.replace("\\n", "\n"))
        elif cmd == "key":
            c.key(True, int(a[0], 0), int(a[1], 0))
            time.sleep(0.05)
            c.key(False, int(a[0], 0), int(a[1], 0))
        log("script:", line)


def keepalive(c):
    while True:
        time.sleep(3)
        try:
            c.send(b"CALV", quiet=True)
        except OSError:
            return


def client(s, script):
    c = Conn(s)
    try:
        c.send(b"Synergy" + struct.pack(">HH", 1, 6))
        hello = c.recv()
        name_len = struct.unpack(">I", hello[11:15])[0]
        log("HELLO from", hello[15:15 + name_len].decode("latin-1"), "version",
            struct.unpack(">HH", hello[7:11]))
        c.send(b"QINF")
        started = False
        threading.Thread(target=keepalive, args=(c,), daemon=True).start()
        while True:
            m = c.recv()
            code = m[:4].decode("latin-1")
            if code == "CALV":
                continue
            log("<-", code, m[4:].hex())
            if code == "DINF":
                x, y, w, h, warp, mx, my = struct.unpack(">7h", m[4:18])
                log("screen", w, "x", h, "pointer", mx, my)
                c.send(b"CIAK")
                c.send(b"CROP")
                c.send(b"DSOP" + struct.pack(">I", 0))
                if not started:
                    started = True
                    threading.Thread(target=run_script, args=(c, script), daemon=True).start()
    except (EOFError, OSError) as e:
        log("closed", e)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=24800)
    ap.add_argument("--script", help="file with the input to send once a client is there")
    a = ap.parse_args()
    script = open(a.script).read().splitlines() if a.script else []
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("0.0.0.0", a.port))
    s.listen(4)
    log("mock Synergy server on port", a.port)
    while True:
        c, addr = s.accept()
        log("connect from", addr)
        threading.Thread(target=client, args=(c, script), daemon=True).start()


if __name__ == "__main__":
    main()
