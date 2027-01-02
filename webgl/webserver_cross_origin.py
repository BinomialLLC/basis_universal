#!/usr/bin/env python3
import http.server
import socketserver

class CORSRequestHandler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        # Dev server: never let the browser cache. Without cache headers,
        # Chrome caches heuristically and will serve a STALE .wasm/.js across
        # rebuilds - "fixed" bugs keep reproducing until a manual hard refresh.
        self.send_header("Cache-Control", "no-cache, must-revalidate")
        super().end_headers()

PORT = 8081

# Match http.server.HTTPServer (and `python -m http.server`), which set this; socketserver.TCPServer leaves it False.
# Lets the server be restarted on the same port right away.
socketserver.ThreadingTCPServer.allow_reuse_address = True

# Threaded: a single-threaded server hangs when a browser opens a speculative (preconnect) connection that never sends a request,
# because the server blocks reading it and every later request queues behind it. Daemon threads so Ctrl+C exits right away.
socketserver.ThreadingTCPServer.daemon_threads = True

# Threaded WASM modules spawn up to 32 pthread workers (16 transcoder, 32 encoder) that all fetch the same .js at once; Python's default backlog of 5 drops burst connections.
socketserver.ThreadingTCPServer.request_queue_size = 128

with socketserver.ThreadingTCPServer(("", PORT), CORSRequestHandler) as httpd:
    print(f"Serving at http://localhost:{PORT}")
    httpd.serve_forever()
