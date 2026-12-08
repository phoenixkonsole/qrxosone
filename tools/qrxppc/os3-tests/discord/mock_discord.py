#!/usr/bin/env python3
"""A small Discord (API v10) for testing Discord clients offline: HTTPS REST and the WebSocket
gateway (JSON, optionally compress=zlib-stream) on one port. One guild with a category, two text
channels and a few messages; a bot user. Sent messages come back as MESSAGE_CREATE.

  python3 mock_discord.py --cert server.pem --port 443
Every request is logged as "REQ <method> <path>" and every gateway op as "GW ...".
"""
import argparse, base64, hashlib, json, socket, ssl, struct, sys, threading, time, zlib

GUILD = "1100000000000000001"
CAT, GENERAL, AMIGA = "1100000000000000010", "1100000000000000011", "1100000000000000012"
BOT = {"id": "1100000000000000100", "username": "qrxbot", "global_name": "QRX Bot",
       "discriminator": "0", "avatar": None, "bot": True}
ALICE = {"id": "1100000000000000101", "username": "alice", "global_name": "Alice",
         "discriminator": "0", "avatar": None}
ALL = "104324673"            # a usual bot invite: view, send, history, embed, attach, react...
lock = threading.Lock()
serial = [1100000000000001000]
gateways = []                       # (send function) of the open gateway connections
messages = {GENERAL: [], AMIGA: []}


def snow():
    with lock:
        serial[0] += 1
        return str(serial[0])


def now():
    return time.strftime("%Y-%m-%dT%H:%M:%S.000000+00:00", time.gmtime())


def msg(ch, author, content):
    return {"id": snow(), "channel_id": ch, "guild_id": GUILD, "author": author, "content": content,
            "timestamp": now(), "edited_timestamp": None, "tts": False, "mention_everyone": False,
            "mentions": [], "mention_roles": [], "attachments": [], "embeds": [], "reactions": [],
            "pinned": False, "type": 0, "flags": 0}


messages[GENERAL] += [msg(GENERAL, ALICE, "Hello from the mock Discord!"),
                      msg(GENERAL, ALICE, "**bold**, *italic* and `code` :smile:"),
                      msg(GENERAL, BOT, "I am the bot.")]
messages[AMIGA] += [msg(AMIGA, ALICE, "Amiga forever")]


def channel(cid, name, typ, parent=None, pos=0):
    c = {"id": cid, "type": typ, "guild_id": GUILD, "name": name, "position": pos,
         "permission_overwrites": [], "nsfw": False, "parent_id": parent}
    if typ == 0:
        c.update({"topic": "the %s channel" % name, "last_message_id": messages[cid][-1]["id"],
                  "rate_limit_per_user": 0})
    return c


def guild():
    return {"id": GUILD, "name": "QRX Test Server", "icon": None, "owner_id": ALICE["id"],
            "unavailable": False, "member_count": 2, "large": False, "joined_at": now(),
            "roles": [{"id": GUILD, "name": "@everyone", "permissions": ALL, "color": 0,
                       "position": 0, "hoist": False, "managed": False, "mentionable": False}],
            "channels": [channel(CAT, "Text Channels", 4, None, 0),
                         channel(GENERAL, "general", 0, CAT, 1),
                         channel(AMIGA, "amiga", 0, CAT, 2)],
            "members": [{"user": BOT, "roles": [], "joined_at": now(), "deaf": False, "mute": False},
                        {"user": ALICE, "roles": [], "joined_at": now(), "deaf": False, "mute": False}],
            "presences": [], "voice_states": [], "threads": [], "emojis": [], "stickers": [],
            "features": [], "premium_tier": 0, "system_channel_id": GENERAL,
            "preferred_locale": "en-US"}


def log(*a):
    print("%.3f" % (time.time() % 1000), *a, flush=True)


# ------------------------------------------------------------------ gateway

def ws_send(conn, state, obj):
    data = json.dumps(obj).encode()
    if state.get("z"):
        data = state["z"].compress(data) + state["z"].flush(zlib.Z_SYNC_FLUSH)
        op = 2
    else:
        op = 1
    n = len(data)
    hdr = bytes([0x80 | op]) + (bytes([n]) if n < 126 else
                               bytes([126]) + struct.pack(">H", n) if n < 65536 else
                               bytes([127]) + struct.pack(">Q", n))
    with state["wlock"]:
        conn.sendall(hdr + data)


def ws_recv(f):
    h = f.read(2)
    if len(h) < 2:
        return None, None
    op, n = h[0] & 15, h[1] & 127
    if n == 126:
        n = struct.unpack(">H", f.read(2))[0]
    elif n == 127:
        n = struct.unpack(">Q", f.read(8))[0]
    mask = f.read(4) if h[1] & 128 else b"\0\0\0\0"
    d = bytearray(f.read(n))
    for i in range(len(d)):
        d[i] ^= mask[i & 3]
    return op, bytes(d)


def gateway(conn, f, path, headers):
    key = headers.get("sec-websocket-key", "")
    acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
    conn.sendall(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                  "Sec-WebSocket-Accept: %s\r\n\r\n" % acc).encode())
    state = {"wlock": threading.Lock(), "seq": 0}
    if "compress=zlib-stream" in path:
        state["z"] = zlib.compressobj()

    def dispatch(t, d):
        state["seq"] += 1
        ws_send(conn, state, {"op": 0, "t": t, "s": state["seq"], "d": d})
        log("GW ->", t)

    ws_send(conn, state, {"op": 10, "s": None, "t": None, "d": {"heartbeat_interval": 41250}})
    log("GW hello", "(zlib-stream)" if "z" in state else "")
    with lock:
        gateways.append(dispatch)
    try:
        while True:
            op, data = ws_recv(f)
            if op is None or op == 8:
                log("GW closed")
                return
            if op == 9:
                continue
            try:
                p = json.loads(data)
            except ValueError:
                continue
            o = p.get("op")
            log("GW <- op", o)
            if o == 1:
                ws_send(conn, state, {"op": 11, "s": None, "t": None, "d": None})
            elif o in (2, 6):
                dispatch("READY", {"v": 10, "user": BOT, "guilds": [{"id": GUILD, "unavailable": True}],
                                   "session_id": "mocksession", "resume_gateway_url": "wss://gateway.discord.gg",
                                   "private_channels": [], "relationships": [],
                                   "application": {"id": BOT["id"], "flags": 0}, "user_settings": {}})
                dispatch("GUILD_CREATE", guild())
            elif o == 8:            # request guild members
                dispatch("GUILD_MEMBERS_CHUNK", {"guild_id": GUILD, "members": guild()["members"],
                                                 "chunk_index": 0, "chunk_count": 1})
    finally:
        with lock:
            if dispatch in gateways:
                gateways.remove(dispatch)


# ------------------------------------------------------------------ REST

def reply(conn, code, obj=None, ctype="application/json"):
    body = b"" if obj is None else (obj if isinstance(obj, bytes) else json.dumps(obj).encode())
    reason = {200: "OK", 204: "No Content", 404: "Not Found", 400: "Bad Request"}.get(code, "OK")
    conn.sendall(("HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
                  "X-RateLimit-Limit: 5\r\nX-RateLimit-Remaining: 4\r\nX-RateLimit-Reset-After: 1\r\n"
                  "Connection: keep-alive\r\n\r\n" % (code, reason, ctype, len(body))).encode() + body)


def rest(conn, method, path, body):
    p = path.split("?")[0]
    if p.startswith("/api/v10"):
        p = p[8:]
    elif p.startswith("/api"):
        p = p[4:]
    parts = [x for x in p.split("/") if x]
    if p in ("/gateway", "/gateway/bot"):
        return reply(conn, 200, {"url": "wss://gateway.discord.gg", "shards": 1,
                                 "session_start_limit": {"total": 1000, "remaining": 999,
                                                         "reset_after": 0, "max_concurrency": 1}})
    if p == "/users/@me":
        return reply(conn, 200, BOT)
    if p == "/users/@me/guilds":
        return reply(conn, 200, [{"id": GUILD, "name": "QRX Test Server", "icon": None,
                                  "owner": False, "permissions": ALL}])
    if p == "/users/@me/channels":
        return reply(conn, 200, [])
    if len(parts) >= 2 and parts[0] == "guilds":
        if len(parts) == 2:
            return reply(conn, 200, guild())
        if parts[2] == "channels":
            return reply(conn, 200, guild()["channels"])
        if parts[2] == "members":
            return reply(conn, 200, guild()["members"] if len(parts) == 3 else guild()["members"][0])
        if parts[2] == "roles":
            return reply(conn, 200, guild()["roles"])
    if len(parts) >= 2 and parts[0] == "channels":
        ch = parts[1]
        if len(parts) == 2:
            for c in guild()["channels"]:
                if c["id"] == ch:
                    return reply(conn, 200, c)
            return reply(conn, 404, {"message": "Unknown Channel", "code": 10003})
        if parts[2] == "typing":
            return reply(conn, 204)
        if parts[2] == "pins" or (len(parts) > 3 and parts[3] == "pins"):
            return reply(conn, 200, [])
        if parts[2] == "messages" and len(parts) == 3:
            if method == "POST":
                try:
                    content = json.loads(body or b"{}").get("content", "")
                except ValueError:
                    content = ""
                m = msg(ch, BOT, content)
                messages.setdefault(ch, []).append(m)
                log("SENT", ch, repr(content))
                reply(conn, 200, m)
                for g in list(gateways):
                    try:
                        g("MESSAGE_CREATE", m)
                    except OSError:
                        pass
                return
            return reply(conn, 200, list(reversed(messages.get(ch, []))))
        if parts[2] == "messages":
            if len(parts) >= 5 and parts[4] == "ack":
                return reply(conn, 200, {"token": None})
            return reply(conn, 204)
    if p.startswith("/oauth2/applications/@me") or p.startswith("/applications/@me"):
        return reply(conn, 200, {"id": BOT["id"], "name": "qrxbot", "flags": 0})
    return reply(conn, 404, {"message": "404: Not Found", "code": 0})


def client(conn, ctx=None):
    if ctx:
        # the handshake in the connection's own thread: a client that opens several connections
        # and drives them in another order (AmiScord: CDN and REST) does not wait for each other
        try:
            conn = ctx.wrap_socket(conn, server_side=True)
        except (ssl.SSLError, OSError) as e:
            log("TLS ERR", e)
            conn.close()
            return
    try:
        f = conn.makefile("rb")
        while True:
            line = f.readline()
            if not line:
                return
            method, path, _ = line.decode("latin-1").split(" ", 2)
            headers = {}
            while True:
                h = f.readline().decode("latin-1").strip()
                if not h:
                    break
                k, _, v = h.partition(":")
                headers[k.strip().lower()] = v.strip()
            body = f.read(int(headers.get("content-length", "0") or 0))
            log("REQ", method, path, headers.get("host", ""))
            if headers.get("upgrade", "").lower() == "websocket":
                return gateway(conn, f, path, headers)
            if "cdn.discordapp.com" in headers.get("host", "") or "media.discordapp" in headers.get("host", ""):
                reply(conn, 404, {"message": "no images here"})
            else:
                rest(conn, method, path, body)
            if headers.get("connection", "").lower() == "close":
                return
    except (OSError, ValueError, ssl.SSLError) as e:
        log("ERR", e)
    finally:
        conn.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cert", required=True, help="PEM with the server certificate and key")
    ap.add_argument("--port", type=int, default=443)
    ap.add_argument("--plain", action="store_true", help="no TLS")
    a = ap.parse_args()
    ctx = None
    if not a.plain:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(a.cert)
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", a.port))
    s.listen(16)
    log("mock Discord on port", a.port)
    while True:
        c, _ = s.accept()
        log("connect")
        threading.Thread(target=client, args=(c, ctx), daemon=True).start()


if __name__ == "__main__":
    main()
