#!/usr/bin/env python3
"""Macintosh Repository: search and download. mrdl.py search TERM | mrdl.py get PAGEURL OUTDIR"""
import sys, re, os, http.cookiejar, urllib.request, urllib.parse, html
B = "https://www.macintoshrepository.org"
cj = http.cookiejar.CookieJar()
op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(cj))
op.addheaders = [("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) retro-mac-test")]
def get(u, data=None):
    import time, urllib.error
    for i in range(6):
        try:
            return op.open(u, data=urllib.parse.urlencode(data).encode() if data else None, timeout=600)
        except urllib.error.HTTPError as e:
            if e.code not in (429, 502, 503) or i == 5: raise
            print("HTTP", e.code, "backing off", 60 * (i + 1), "s", flush=True); time.sleep(60 * (i + 1))
def search(t):
    h = get(B + "/software_search.php?" + urllib.parse.urlencode({"s": t, "sid": "", "k": ""})).read().decode("utf8", "replace")
    seen = set()
    for m in re.finditer(r'href="(https://www\.macintoshrepository\.org/(\d+)-[^"#]+)"[^>]*>(.*?)</a>', h, re.S):
        if m.group(1) in seen: continue
        seen.add(m.group(1)); txt = re.sub("<[^>]+>", "", m.group(3)).strip()
        if txt: print(m.group(1), "|", html.unescape(txt)[:80])
def files(page):
    h = get(page).read().decode("utf8", "replace")
    out = []
    for m in re.finditer(r'download\.php\?id=(\d+)"[^>]*>(.*?)</a>', h, re.S):
        out.append((m.group(1), html.unescape(re.sub("<[^>]+>", " ", m.group(2))).split()))
    return out
def fetch(did, outdir):
    import time
    for attempt in range(8):
        h = get(f"{B}/download.php?id={did}").read().decode("utf8", "replace")
        m = re.search(r'action="([^"]+go=1)".*?name="d" value="([^"]+)"', h, re.S)
        if m: break
        w = re.search(r'Try again in (?:(\d+)min)?(?:(\d+)sec)?', h)
        secs = (int(w.group(1) or 0) * 60 + int(w.group(2) or 0) + 10) if w else 10 * (attempt + 1)
        print("rate-limited, waiting", secs, "s for", did, flush=True)
        time.sleep(secs)
    sz = re.search(r'via HTTP</b>[^<]*<b[^>]*>\(([\d.]+)\s*([KMG]B)', h)
    if sz:
        mb = float(sz.group(1)) * {"KB": 1/1024, "MB": 1, "GB": 1024}[sz.group(2)]
        if mb > 400 and not os.environ.get("MRDL_BIG"): print("skip >400MB", did, mb); return None
    n = re.search(r'via HTTP</b>\s*([^<]+?)\s*<b', h)
    if not m: print("no form for", did); return None
    name = (n.group(1).strip() if n else f"{did}.bin").replace("/", "_")
    r = get(html.unescape(m.group(1)), {"d": m.group(2), "via_http": "1"})
    p = os.path.join(outdir, name)
    with open(p, "wb") as f:
        while True:
            b = r.read(1 << 20)
            if not b: break
            f.write(b)
    print(p, os.path.getsize(p)); return p
if __name__ == "__main__":
    if sys.argv[1] == "search": search(" ".join(sys.argv[2:]))
    elif sys.argv[1] == "files":
        for d, t in files(sys.argv[2]): print(d, " ".join(t))
    elif sys.argv[1] == "get":
        os.makedirs(sys.argv[3], exist_ok=True)
        ids = sys.argv[4:] or [d for d, _ in files(sys.argv[2])]
        for d in ids: fetch(d, sys.argv[3])
