import os
import sys

# Fix pythonw.exe crash when stdout/stderr are None
if sys.stdout is None or sys.stderr is None:
    if sys.stdout is None:
        sys.stdout = open(os.devnull, "w")
    if sys.stderr is None:
        sys.stderr = open(os.devnull, "w")

import json
import re
import time
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer
import requests
import serial
from pynput.keyboard import Key, Controller

from serial.tools import list_ports

def find_esp_port():
    for p in list_ports.comports():
        desc = (p.description or "").upper()
        if any(k in desc for k in ("CP210", "CH340", "CH910", "USB SERIAL", "UART")):
            return p.device
    return "COM15"

BAUD = 115200

CLIENT_ID     = ""
CLIENT_SECRET = ""
REFRESH_TOKEN = ""

# Optional: paste your Spicy Lyrics server key (sl_sk_...)
SPICY_SECRET_KEY = ""

keyboard = Controller()

SINGLE_KEYS = {
    "CMD:VOL_UP": Key.media_volume_up,
    "CMD:VOL_DOWN": Key.media_volume_down,
    "CMD:PLAY_PAUSE": Key.media_play_pause,
    "CMD:NEXT": Key.media_next,
    "CMD:PREV": Key.media_previous,
    "CMD:MACRO_3": Key.media_volume_mute,
}

CYRILLIC_BASE = {
    "а": "a", "б": "b", "в": "v", "г": "g", "д": "d", "е": "e", "ё": "yo", "ж": "zh",
    "з": "z", "и": "i", "й": "j", "к": "k", "л": "l", "м": "m", "н": "n", "о": "o",
    "п": "p", "р": "r", "с": "s", "т": "t", "у": "u", "ф": "f", "х": "h", "ц": "ts",
    "ч": "ch", "ш": "sh", "щ": "sch", "ъ": "", "ы": "y", "ь": "", "э": "e", "ю": "yu", "я": "ya",
}
TRANSLIT = str.maketrans({
    **CYRILLIC_BASE,
    **{k.upper(): v.capitalize() for k, v in CYRILLIC_BASE.items()},
})

def clean_ascii(text: str) -> str:
    return text.translate(TRANSLIT).replace("|", " ").strip()

spicy_live_packet = ""
spicy_last_seen = 0.0
spicy_lock = threading.Lock()

class SpicyHandler(BaseHTTPRequestHandler):
    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.end_headers()

    def do_POST(self):
        global spicy_live_packet, spicy_last_seen
        if self.path == "/lyrics":
            length = int(self.headers.get("Content-Length", 0))
            raw = self.rfile.read(length).decode("utf-8", errors="ignore")
            try:
                data = json.loads(raw)
                p = clean_ascii(data.get("prev", ""))
                s = clean_ascii(data.get("sung", ""))
                u = clean_ascii(data.get("unsung", ""))
                n = clean_ascii(data.get("next", ""))
                with spicy_lock:
                    spicy_live_packet = f"LYRIC:{p}|{s}|{u}|{n}\n"
                    spicy_last_seen = time.monotonic()
            except Exception:
                pass
        self.send_response(200)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()

    def log_message(self, format, *args):
        return  # Silence console spam

def start_spicy_server():
    server = HTTPServer(("127.0.0.1", 8765), SpicyHandler)
    server.serve_forever()

class FallbackSyncer:
    def __init__(self):
        self.token = ""
        self.token_exp = 0
        self.track_id = ""
        self.words_mode = False
        self.lines = []
        self.progress_ms = 0
        self.is_playing = False
        self.last_sync = time.monotonic()
        self.last_sent = ""

    def refresh_token(self):
        r = requests.post(
            "https://accounts.spotify.com/api/token",
            data={"grant_type": "refresh_token", "refresh_token": REFRESH_TOKEN},
            auth=(CLIENT_ID, CLIENT_SECRET),
            timeout=5,
        )
        if r.status_code == 200:
            data = r.json()
            self.token = data["access_token"]
            self.token_exp = time.monotonic() + data.get("expires_in", 3600) - 60

    def fetch_lyrics(self, track_id: str, artist: str, track: str):
        self.lines = []
        self.words_mode = False
        # 1. If a Spicy Lyrics server key is provided, fetch true Syllable timings
        if SPICY_SECRET_KEY and track_id:
            try:
                r = requests.get(
                    f"https://api.spicylyrics.org/v1/lyrics/{track_id}",
                    headers={"Authorization": f"Bearer {SPICY_SECRET_KEY}"},
                    timeout=5,
                )
                if r.status_code == 200:
                    body = r.json().get("Body", {})
                    if body.get("Type") == "Syllable":
                        parsed = []
                        for item in body.get("Content", []):
                            if item.get("Type") == "Vocal":
                                lead = item.get("Lead", {})
                                words = []
                                for s in lead.get("Syllables", []):
                                    words.append((int(s["StartTime"] * 1000), clean_ascii(s.get("Text", ""))))
                                if words:
                                    parsed.append((words[0][0], words))
                        if parsed:
                            self.lines = parsed
                            self.words_mode = True
                            return
            except Exception:
                pass

        # 2. Otherwise fall back to lrclib.net line sync
        try:
            r = requests.get(
                "https://lrclib.net/api/get",
                params={"artist_name": artist, "track_name": track},
                timeout=5,
            )
            if r.status_code == 200:
                synced = r.json().get("syncedLyrics") or ""
                parsed = []
                for row in synced.splitlines():
                    m = re.match(r"\[(\d+):(\d+(?:\.\d+)?)\](.*)", row)
                    if m:
                        t_ms = int((int(m.group(1)) * 60 + float(m.group(2))) * 1000)
                        parsed.append((t_ms, clean_ascii(m.group(3))))
                self.lines = parsed
        except Exception:
            pass

    def poll_spotify(self):
        try:
            if not self.token or time.monotonic() > self.token_exp:
                self.refresh_token()
            r = requests.get(
                "https://api.spotify.com/v1/me/player/currently-playing",
                headers={"Authorization": f"Bearer {self.token}"},
                timeout=4,
            )
            if r.status_code == 200:
                data = r.json()
                self.is_playing = data.get("is_playing", False)
                self.progress_ms = data.get("progress_ms", 0)
                self.last_sync = time.monotonic()
                item = data.get("item") or {}
                tid = item.get("id", "")
                track = item.get("name", "")
                artist = (item.get("artists") or [{}])[0].get("name", "")
                if tid and tid != self.track_id:
                    self.track_id = tid
                    threading.Thread(target=self.fetch_lyrics, args=(tid, artist, track), daemon=True).start()
            elif r.status_code == 401:
                self.token = ""
        except Exception:
            pass

    def get_packet(self):
        if not self.lines:
            return None
        elapsed = int((time.monotonic() - self.last_sync) * 1000) if self.is_playing else 0
        now_ms = self.progress_ms + elapsed + 220

        idx = -1
        for i, entry in enumerate(self.lines):
            if entry[0] <= now_ms:
                idx = i
            else:
                break

        def line_text(i):
            if i < 0 or i >= len(self.lines):
                return ""
            if self.words_mode:
                return " ".join(w[1] for w in self.lines[i][1])
            return self.lines[i][1]

        prev_txt = line_text(idx - 1)
        next_txt = line_text(idx + 1)

        if idx < 0:
            sung, unsung = "...", ""
        elif self.words_mode:
            sung_parts = [w[1] for w in self.lines[idx][1] if w[0] <= now_ms]
            unsung_parts = [w[1] for w in self.lines[idx][1] if w[0] > now_ms]
            sung = " ".join(sung_parts)
            unsung = " ".join(unsung_parts)
        else:
            sung, unsung = self.lines[idx][1], ""

        pkt = f"LYRIC:{prev_txt}|{sung}|{unsung}|{next_txt}\n"
        if pkt != self.last_sent:
            self.last_sent = pkt
            return pkt
        return None

def main():
    threading.Thread(target=start_spicy_server, daemon=True).start()
    fallback = FallbackSyncer()
    last_ping = 0.0
    last_poll = 0.0
    last_sent_spicy = ""

    while True:
        try:
            with serial.Serial(find_esp_port(), BAUD, timeout=0.05) as ser:
                try:
                    while True:
                        now = time.monotonic()

                        if now - last_ping >= 2.0:
                            ser.write(b"CMD:PING\n")
                            last_ping = now

                        # Prefer live Spicy Lyrics bridge if active in the last 3s
                        with spicy_lock:
                            use_spicy = (now - spicy_last_seen) < 3.0
                            pkt_spicy = spicy_live_packet

                        if use_spicy:
                            if pkt_spicy and pkt_spicy != last_sent_spicy:
                                last_sent_spicy = pkt_spicy
                                ser.write(pkt_spicy.encode("utf-8", "ignore"))
                        else:
                            if now - last_poll >= 3.0:
                                last_poll = now
                                threading.Thread(target=fallback.poll_spotify, daemon=True).start()
                            pkt_fb = fallback.get_packet()
                            if pkt_fb:
                                ser.write(pkt_fb.encode("utf-8", "ignore"))

                        line = ser.readline().decode("utf-8", errors="ignore").strip()
                        if line in SINGLE_KEYS:
                            keyboard.tap(SINGLE_KEYS[line])
                        elif line == "CMD:MACRO_1":
                            with keyboard.pressed(Key.ctrl):
                                keyboard.tap("c")
                        elif line == "CMD:MACRO_2":
                            with keyboard.pressed(Key.ctrl):
                                keyboard.tap("v")
                finally:
                    try:
                        ser.write(b"CMD:SLEEP\n")
                    except Exception:
                        pass
        except serial.SerialException:
            time.sleep(2)

if __name__ == "__main__":
    main()