#!/usr/bin/env python3
"""Serve mcsim's out/<variant> with the COOP/COEP headers SharedArrayBuffer needs: serve.py [dir] [port]"""
import functools, http.server, sys

class Handler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

d = sys.argv[1] if len(sys.argv) > 1 else "out/mt"
port = int(sys.argv[2]) if len(sys.argv) > 2 else 8642
http.server.ThreadingHTTPServer(("127.0.0.1", port), functools.partial(Handler, directory=d)).serve_forever()
