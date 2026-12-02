# Python 3.13 in QRX OS One 64: the parts of the interpreter PawCAD relies on
import sys, math, json, threading, random, re, collections, datetime, os, io, struct, zlib, hashlib, time
print("python", sys.version.split()[0], sys.platform, "maxsize", sys.maxsize)
print("math", math.sqrt(2), math.sin(1.0), 2 ** 100, 10 / 3, float("1.5e300") * 10)
print("json", json.dumps({"a": [1, 2.5, None]}), "re", re.sub(r"(\d+)", r"<\1>", "a12b3"))
print("struct", struct.pack(">dq", 1.5, -2).hex(), "zlib", len(zlib.compress(b"x" * 100000)))
print("sha256", hashlib.sha256(b"PawCAD").hexdigest()[:16], "random", 0 <= random.random() < 1)
big = [i * i for i in range(200000)]; d = {str(i): i for i in range(50000)}
print("alloc", sum(big) % 1000003, len(d), len(bytes(5_000_000)))
out = []
ts = [threading.Thread(target=lambda k=k: out.append(sum(range(k * 10000)))) for k in range(4)]
[t.start() for t in ts]; [t.join() for t in ts]
print("threads", sorted(out))
p = "/T/pawcad-test.txt"
with open(p, "w") as f: f.write("hello\n" * 1000)
print("file", os.path.getsize(p), open(p).read(12).split()); os.remove(p)
t0 = time.perf_counter(); s = 0
for i in range(300000): s += i % 7
print("loop 300k: %.2f s" % (time.perf_counter() - t0), datetime.datetime.now().year)
print("PYTEST-OK")
