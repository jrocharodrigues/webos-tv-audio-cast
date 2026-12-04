#!/usr/bin/env python3
"""webos-tv-cast-stream — serve the growing encoded audio as an endless chunked stream.

Replaces Icecast: the segmenter writes /srv/webos-tv-cast/hls/live.mp3 (growing
file); this server tails it and streams with Transfer-Encoding: chunked and
NO Content-Length, which is what audio-only Cast devices need (a fixed
Content-Length is why the file stopped after a few seconds).

Also listens on :8083 for one-line "now playing" pushes from the TV daemon
(appId per line) and keeps the state in /srv/webos-tv-cast/now.json.

Endpoints:
  :8082/live.mp3   the endless audio stream
  :8082/now        {"appId": ..., "title": ...} JSON state
"""
import json
import os
import socket
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

STREAM_FILE = "/srv/webos-tv-cast/hls/live.mp3"
CTYPE = "audio/mpeg"
STATE_FILE = "/srv/webos-tv-cast/now.json"
STREAM_PORT = 8082
META_PORT = 8083

MIME = {
    ".mp3": "audio/mpeg",
    ".wav": "audio/wav",
    ".aac": "audio/aac",
    ".flac": "audio/flac",
}

APP_NAMES = {
    "com.webos.app.livetv": "Live TV",
    "com.webos.app.hdmi1": "HDMI 1",
    "com.webos.app.hdmi2": "HDMI 2",
    "com.webos.app.hdmi3": "HDMI 3",
    "com.webos.app.hdmi4": "HDMI 4",
    "com.spotify.tv.app": "Spotify",
    "youtube.leanback.v4": "YouTube",
    "com.webos.app.netflix": "Netflix",
    "com.webos.app.discoveryplus": "Discovery+",
    "com.webos.app.amazon": "Prime Video",
    "com.webos.app.apple": "Apple TV",
    "com.webos.app.inputcommon": "TV Audio",
}

def app_name(appid):
    if not appid:
        return "TV Audio"
    for prefix, name in APP_NAMES.items():
        if appid.startswith(prefix):
            return name
    return appid.split(".")[-1]

def read_state():
    try:
        with open(STATE_FILE) as f:
            return json.load(f)
    except Exception:
        return {"appId": None, "title": "TV Audio"}

def write_state(appid):
    state = {"appId": appid, "title": app_name(appid), "at": time.time()}
    tmp = STATE_FILE + ".tmp"
    with open(tmp, "w") as f:
        json.dump(state, f)
    os.replace(tmp, STATE_FILE)

class H(BaseHTTPRequestHandler):
    # HTTP/1.1 so the endless response is chunked (no Content-Length).
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def _stream_path(self):
        # /live.mp3, /live.wav, /live.flac ... -> file + content type
        base = self.path.split("?")[0]
        ext = os.path.splitext(base)[1] or ".mp3"
        if ext not in MIME:
            return None, None
        return os.path.join(os.path.dirname(STREAM_FILE), "live" + ext), MIME[ext]

    def do_HEAD(self):
        path, ctype = self._stream_path()
        if path:
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
        else:
            self.send_response(404)
            self.end_headers()

    def do_GET(self):
        path, ctype = self._stream_path()
        if path:
            # endless chunked stream of the growing file; restart cleanly
            # when the file is truncated by a segmenter restart.
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Cache-Control", "no-store")
            self.send_header("Connection", "close")
            self.end_headers()
            pos = 0
            try:
                while True:
                    try:
                        size = os.path.getsize(path)
                    except OSError:
                        size = 0
                    if size < pos:
                        pos = 0
                    if size > pos:
                        with open(path, "rb") as f:
                            f.seek(pos)
                            while pos < size:
                                data = f.read(min(65536, size - pos))
                                if not data:
                                    break
                                pos += len(data)
                                try:
                                    self.wfile.write(data)
                                except (BrokenPipeError, ConnectionResetError):
                                    return
                    else:
                        time.sleep(0.1)
            except Exception:
                pass
        elif self.path.startswith("/now"):
            data = json.dumps(read_state()).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        else:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()

def meta_listener():
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("0.0.0.0", META_PORT))
    s.listen(4)
    while True:
        c, _ = s.accept()
        try:
            c.settimeout(3)
            data = c.recv(256).decode(errors="ignore").strip()
            if data:
                write_state(data.splitlines()[0].strip())
        except Exception:
            pass
        finally:
            c.close()

if __name__ == "__main__":
    os.makedirs(os.path.dirname(STREAM_FILE), exist_ok=True)
    threading.Thread(target=meta_listener, daemon=True).start()
    print("webos-tv-cast-stream: serving %s on :%d, metadata on :%d" % (STREAM_FILE, STREAM_PORT, META_PORT))
    ThreadingHTTPServer(("0.0.0.0", STREAM_PORT), H).serve_forever()
