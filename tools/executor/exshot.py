#!/usr/bin/env python3
"""Run a classic Mac application under Executor 2000 and save screenshots.

    exshot.py EXECUTOR APP OUT.png [--wait S] [--step "click X Y" | "key NAME" | "keydown NAME" | "keyup NAME" | "type TEXT" | "wait MS" | "shot FILE"]...
              [--arg EXTRA-EXECUTOR-ARG]... [--doc DOCUMENT]...

Starts Executor with a private control socket (--control unix:...), waits until the
guest is up, runs the steps, writes the final frame to OUT.png and stops the
emulator.  Prints the guest's app/front window and the log tail.  Host-side tool
for the Linux reference build (QRX OS One 64 uses the board's framebuffer capture).
"""
import base64, json, os, socket, subprocess, sys, tempfile, time, zlib, struct


def png(path, w, h, rgba):
    raw = b"".join(b"\x00" + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


class Ctl:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX)
        self.s.connect(path)
        self.f = self.s.makefile("rwb")
        self.n = 0

    def req(self, **kw):
        self.n += 1
        kw["id"] = self.n
        self.f.write((json.dumps(kw) + "\n").encode())
        self.f.flush()
        return json.loads(self.f.readline().decode("utf-8", "replace"))


def main():
    a = sys.argv[1:]
    exe, app, out = a[0], a[1], a[2]
    wait, steps, extra, docs = 8.0, [], [], []
    i = 3
    while i < len(a):
        if a[i] == "--wait": wait = float(a[i + 1]); i += 2
        elif a[i] == "--step": steps.append(a[i + 1]); i += 2
        elif a[i] == "--arg": extra.append(a[i + 1]); i += 2
        elif a[i] == "--doc": docs.append(a[i + 1]); i += 2
        else: sys.exit("bad arg " + a[i])
    d = tempfile.mkdtemp()
    sock = os.path.join(d, "ctl.sock")
    log = open(out + ".log", "w")
    p = subprocess.Popen([exe, "--control", "unix:" + sock, "--no-suspend-events", *extra, app, *docs],
                         stdout=log, stderr=subprocess.STDOUT)
    t0 = time.time()
    while not os.path.exists(sock) and time.time() - t0 < 30 and p.poll() is None:
        time.sleep(0.2)
    status = {}
    try:
        if p.poll() is not None:
            print("exited early, rc", p.returncode)
            return
        c = Ctl(sock)
        time.sleep(wait)
        for s in steps:
            w = s.split(" ", 1)
            if w[0] == "click":
                x, y = map(int, w[1].split()); c.req(cmd="click", x=x, y=y)
            elif w[0] == "key": c.req(cmd="key", name=w[1])
            elif w[0] in ("keydown", "keyup"):     # held keys (games poll GetKeys)
                r = c.req(cmd=w[0], name=w[1])
                if os.environ.get("EXSHOT_DEBUG"): print(w[0], r, file=sys.stderr)
            elif w[0] == "type": c.req(cmd="type", text=w[1])
            elif w[0] == "wait": time.sleep(int(w[1]) / 1000)
            elif w[0] == "shot":
                r = c.req(cmd="frame")
                if r.get("ok"): png(w[1], r["width"], r["height"], base64.b64decode(r["data"]))
                else: print("shot %s failed: %s" % (w[1], {k: v for k, v in r.items() if k != "data"}), file=sys.stderr)
        status = c.req(cmd="status")
        r = c.req(cmd="frame")
        if r.get("ok"):
            png(out, r["width"], r["height"], base64.b64decode(r["data"]))
        try: c.req(cmd="quit", force=True)
        except Exception: pass
    except Exception as e:
        print("control error:", e)
    finally:
        time.sleep(0.5)
        if p.poll() is None: p.kill()
        p.wait()
        log.close()
    print("app:", status.get("app"), "front:", status.get("front"), "pumping:", status.get("pumping"),
          "alive-until-quit:", p.returncode is not None)
    print("".join(open(out + ".log", errors="replace").readlines()[-8:]))


if __name__ == "__main__":
    main()
