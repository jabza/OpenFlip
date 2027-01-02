"""Serve a folder as https://film.test, with ranges: see drive.py.  server.py DIR CERT KEY"""
import http.server, ssl, os, re, sys
cert, key = map(os.path.abspath, sys.argv[2:4])
os.chdir(sys.argv[1])
class H(http.server.SimpleHTTPRequestHandler):
    def do_GET(self):
        path = self.translate_path(self.path); want = self.headers.get("Range")
        if not want or not os.path.isfile(path): return super().do_GET()
        size = os.path.getsize(path); a, b = re.match(r"bytes=(\d+)-(\d*)", want).groups()
        a = int(a); b = min(int(b or size - 1), size - 1)
        self.send_response(206); self.send_header("Content-Type", self.guess_type(path)); self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Range", f"bytes {a}-{b}/{size}"); self.send_header("Content-Length", str(b - a + 1)); self.end_headers()
        with open(path, "rb") as f: f.seek(a); self.wfile.write(f.read(b - a + 1))
    def log_message(self, *a): pass
s = http.server.ThreadingHTTPServer(("127.0.0.1", 443), H)
c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); c.load_cert_chain(cert, key)
s.socket = c.wrap_socket(s.socket, server_side=True)
s.serve_forever()
