import threading, http.server, urllib.request, socketserver, json, concurrent.futures
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        b = json.dumps({"path": self.path, "n": sum(range(1000))}).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def log_message(self, *a): pass
srv = socketserver.ThreadingTCPServer(("127.0.0.1", 0), H); port = srv.server_address[1]
threading.Thread(target=srv.serve_forever, daemon=True).start()
with concurrent.futures.ThreadPoolExecutor(4) as ex:
    res = list(ex.map(lambda i: urllib.request.urlopen(f"http://127.0.0.1:{port}/item{i}").read().decode(), range(6)))
print("\n".join(res)); srv.shutdown(); print("done")
