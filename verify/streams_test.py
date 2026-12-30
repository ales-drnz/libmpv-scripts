#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Reads the samples of a stream while it plays, on a real sound server and
from a real Jellyfin.

gaps: a file on a slow server plays through a PipeWire of its own, with the
waveform, the loudness scan and two readers at work. What the sink got has no
hole, and no file was asked for twice. The last case has a server slower than
the music: a run that finds no hole there would find none anywhere.

jellyfin: each format a Jellyfin converts to, through a proxy that keeps what
it sends. The samples are the ones another libmpv decodes from the same bytes
in a file, and no segment was asked for twice.

Needs ffmpeg. gaps needs what linux_outputs_test.py does, jellyfin needs
docker and a published libmpv, to decode the files with.

Usage: streams_test.py gaps <libmpv.so> [case ...]
       streams_test.py jellyfin <libmpv.so> <published libmpv.so> [case ...]
"""

import array
import ctypes
import http.server
import json
import os
import re
import secrets
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from collections import Counter
from concurrent.futures import ThreadPoolExecutor

import linux_outputs_test as outputs

HERE = os.path.dirname(os.path.abspath(__file__))
IMAGE = ("jellyfin/jellyfin:12.4@sha256:"
         "fea863d0cd9ec445985d9c75fc6ed64e38a1d2766cf0c250a33d553f4fc1b771")
NOISE = "anoisesrc=c=pink:a=0.4:r=48000:seed={}:d={}"
END, LOADED, RESTART = 7, 8, 21
FOREVER = "9223372036854775807"

# file, bytes per second, options of slow_http.py, holes expected
GAPS = {
    "flac": ("a.flac", 600000, [], False),
    "m4a": ("a.m4a", 100000, [], False),
    "norange": ("a.aac", 100000, ["norange"], False),
    "hls-aac": ("hlsaac.m3u8", 100000, [], False),
    "hls-flac": ("hlsflac.m3u8", 600000, [], False),
    "dash-aac": ("dashaac.mpd", 100000, [], False),
    "too-slow": ("a.m4a", 22000, [], True),
}
# query of the transcode, bytes per second, whether the player seeks away
JELLYFIN = {
    "aac-ts": ("segmentContainer=ts&audioCodec=aac&audioBitRate=256000", 6e5, False),
    "mp3-ts": ("segmentContainer=ts&audioCodec=mp3&audioBitRate=192000", 6e5, False),
    "aac-fmp4": ("segmentContainer=mp4&audioCodec=aac&audioBitRate=256000", 6e5, False),
    "flac-fmp4": ("segmentContainer=mp4&audioCodec=flac", 4e6, False),
    "opus-fmp4": ("segmentContainer=mp4&audioCodec=opus&audioBitRate=128000", 6e5, False),
    "aac-ts-away": ("segmentContainer=ts&audioCodec=aac&audioBitRate=256000", 6e5, True),
}


class Value(ctypes.Union):
    _fields_ = [("text", ctypes.c_char_p), ("flag", ctypes.c_int), ("int", ctypes.c_int64),
                ("double", ctypes.c_double), ("pointer", ctypes.c_void_p)]


class Node(ctypes.Structure):
    _fields_ = [("u", Value), ("format", ctypes.c_int)]


class NodeList(ctypes.Structure):
    _fields_ = [("num", ctypes.c_int), ("values", ctypes.POINTER(Node)),
                ("keys", ctypes.POINTER(ctypes.c_char_p))]


class ByteArray(ctypes.Structure):
    _fields_ = [("data", ctypes.c_void_p), ("size", ctypes.c_size_t)]


def convert(node):
    kind, u = node.format, node.u
    if kind in (7, 8):
        items = ctypes.cast(u.pointer, ctypes.POINTER(NodeList)).contents
        values = [convert(items.values[i]) for i in range(items.num)]
        return values if kind == 7 else {items.keys[i].decode(): v for i, v in enumerate(values)}
    if kind == 9:
        raw = ctypes.cast(u.pointer, ctypes.POINTER(ByteArray)).contents
        return ctypes.string_at(raw.data, raw.size)
    return {1: lambda: u.text.decode(), 3: lambda: bool(u.flag), 4: lambda: u.int,
            5: lambda: u.double}.get(kind, lambda: None)()


class Mpv:
    def __init__(self, library, **options):
        self.lib = ctypes.CDLL(library)
        self.lib.mpv_create.restype = ctypes.c_void_p
        self.lib.mpv_wait_event.restype = ctypes.POINTER(outputs.Event)
        self.lib.mpv_wait_event.argtypes = [ctypes.c_void_p, ctypes.c_double]
        self.handle = ctypes.c_void_p(self.lib.mpv_create())
        for name, value in {"vo": "null", "video": "no", "idle": "yes", "config": "no",
                            **options}.items():
            if self.lib.mpv_set_option_string(self.handle, name.encode(), value.encode()):
                raise outputs.Failed(f"option {name}={value}")
        if self.lib.mpv_initialize(self.handle):
            raise outputs.Failed("mpv_initialize")

    def command(self, *words):
        """The answer of a command, or None when it fails."""
        line = (ctypes.c_char_p * (len(words) + 1))(*[str(w).encode() for w in words], None)
        node = Node()
        if self.lib.mpv_command_ret(self.handle, line, ctypes.byref(node)):
            return None
        try:
            return convert(node)
        finally:
            self.lib.mpv_free_node_contents(ctypes.byref(node))

    def set(self, name, value):
        self.lib.mpv_set_property_string(self.handle, name.encode(), value.encode())

    def get(self, name):
        node = Node()
        if self.lib.mpv_get_property(self.handle, name.encode(), 6, ctypes.byref(node)):
            return None
        try:
            return convert(node)
        finally:
            self.lib.mpv_free_node_contents(ctypes.byref(node))

    def until(self, *ids, seconds=30):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            event = self.lib.mpv_wait_event(self.handle, 0.2).contents.id
            if event in ids:
                return event
        raise outputs.Failed(f"no event {ids} in {seconds} s")

    def close(self):
        self.lib.mpv_terminate_destroy(self.handle)


def ffmpeg(*arguments, cwd):
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", *arguments], check=True, cwd=cwd)


def music(path, seconds, cwd):
    """Pink noise, different on the two sides: it never rests on zero."""
    ffmpeg("-f", "lavfi", "-i", NOISE.format(1, seconds), "-f", "lavfi", "-i",
           NOISE.format(2, seconds), "-filter_complex", "[0][1]join=inputs=2:channel_layout=stereo",
           "-sample_fmt", "s16", path, cwd=cwd)


def expect(true, what):
    if not true:
        raise outputs.Failed(what)


# --- gaps


class Recorder(outputs.Sink):
    """A sink that keeps all it played, at the pace of a clock."""

    def _read(self):
        self.all = bytearray()
        start, total = time.monotonic(), 0
        while True:
            data = os.read(self.fd, outputs.RATE // 25 * 4)
            self.all += data
            total += len(data)
            early = start + total / (outputs.RATE * 4) - time.monotonic()
            if early > 0:
                time.sleep(early)
            else:
                start -= early


def gaps_files(folder):
    music("a.flac", 24, folder)
    aac = ["-i", "a.flac", "-c:a", "aac", "-b:a", "256k"]
    # With its index at the end an M4A takes three requests from any player.
    ffmpeg(*aac, "-movflags", "+faststart", "a.m4a", cwd=folder)
    ffmpeg(*aac, "-f", "adts", "a.aac", cwd=folder)
    hls = ["-f", "hls", "-hls_time", "2", "-hls_playlist_type", "vod"]
    ffmpeg(*aac, *hls, "hlsaac.m3u8", cwd=folder)
    ffmpeg("-i", "a.flac", "-c:a", "flac", *hls, "-hls_segment_type", "fmp4",
           "-hls_fmp4_init_filename", "hlsflac.init.mp4", "hlsflac.m3u8", cwd=folder)
    ffmpeg(*aac, "-f", "dash", "-seg_duration", "2", "dashaac.mpd", cwd=folder)


def read_on(mpv, kind, ended, answers):
    """Reads or measures the track over and over until it has played."""
    while not ended.is_set():
        opened = mpv.command("mak-track-open") or {}
        if opened.get("status") != "ok":
            time.sleep(0.05)
            continue
        at = 0
        while not ended.is_set():
            if kind == "read":
                got = mpv.command("mak-track-read", opened["id"], at, 65536)
            else:
                got = mpv.command("mak-track-measure", opened["id"], FOREVER, "yes")
            if got is None or got["status"] not in ("ok", "pending"):
                break
            answers[kind] += 1
            at += got.get("count", 0)
            if got.get("end"):
                break
            if got["status"] == "pending":
                time.sleep(0.02)
        mpv.command("mak-track-close", opened["id"])


def gaps(name, library, folder):
    file, rate, options, holes_expected = GAPS[name]
    port = 18600 + list(GAPS).index(name)
    server = outputs.Server("pipewire")
    web = None
    try:
        # WirePlumber may still be starting when the sink is there.
        sink = Recorder(server, "one")
        for _ in range(50):
            try:
                server.default(sink)
                break
            except outputs.Failed:
                time.sleep(0.1)
        for key in ("XDG_RUNTIME_DIR", "PULSE_SERVER", "HOME"):
            os.environ[key] = server.env[key]
        web = subprocess.Popen(
            [sys.executable, "-B", f"{HERE}/tests/native/slow_http.py", folder, str(port),
             str(rate), *options], stderr=subprocess.PIPE, text=True)
        lines = []
        threading.Thread(target=lambda: lines.extend(web.stderr), daemon=True).start()
        time.sleep(1)
        mpv = Mpv(library, ao="pipewire", cache="yes")
        mpv.set("waveform-enabled", "yes")
        mpv.set("loudness-scan-enabled", "yes")
        mpv.command("loadfile", f"http://127.0.0.1:{port}/{file}")
        mpv.until(LOADED)
        ended, answers = threading.Event(), Counter()
        readers = [threading.Thread(target=read_on, args=(mpv, kind, ended, answers))
                   for kind in ("read", "measure")]
        for reader in readers:
            reader.start()
        try:
            mpv.until(END, seconds=80)
            time.sleep(0.5)
        finally:
            ended.set()
            for reader in readers:
                reader.join(5)
        samples = array.array("h", bytes(sink.all[:len(sink.all) // 4 * 4]))
        heard = [i for i in range(len(samples) // 2) if samples[2 * i] or samples[2 * i + 1]]
        expect(heard, "nothing heard")
        holes = [(round((a - heard[0]) / outputs.RATE, 3), b - a)
                 for a, b in zip(heard, heard[1:]) if b - a > 48]
        gets = Counter(line.split()[1] for line in lines if line.startswith("GET"))
        seconds = (heard[-1] - heard[0]) / outputs.RATE
        told = (f"{seconds:.2f} s heard, holes {holes[:6]}, {dict(answers)} answers, "
                f"at most {max(gets.values())} requests of a file")
        expect(answers["read"] and answers["measure"], f"the readers did not read: {told}")
        expect(bool(holes) == holes_expected, told)
        if not holes_expected:
            expect(23.5 < seconds < 24.5, told)
            expect(max(gets.values()) == 1, f"{told}: {dict(gets)}")
        return told
    finally:
        if web:
            web.kill()
        server.close()


# --- jellyfin


def ask(base, method, path, body=None, token=""):
    client = 'MediaBrowser Client="mak", Device="mak", DeviceId="mak", Version="1"'
    if token:
        client += f', Token="{token}"'
    request = urllib.request.Request(
        base + path, method=method, data=None if body is None else json.dumps(body).encode(),
        headers={"Content-Type": "application/json", "Authorization": client})
    with urllib.request.urlopen(request, timeout=20) as answer:
        data = answer.read()
    return json.loads(data) if data[:1] in (b"{", b"[") else data


def tried(seconds, call):
    """The first answer of a server that is starting."""
    end = time.monotonic() + seconds
    while True:
        try:
            got = call()
            if got:
                return got
        except (OSError, ValueError):
            pass
        expect(time.monotonic() < end, f"no answer of Jellyfin in {seconds} s")
        time.sleep(1)


def jellyfin_start(folder):
    """A Jellyfin with one track of 90 s: the container, and how to reach it."""
    for name in ("config", "cache", "media"):
        os.mkdir(f"{folder}/{name}")
    music("track.flac", 90, f"{folder}/media")
    container = subprocess.run(
        ["docker", "run", "-d", "--rm", "-u", f"{os.getuid()}:{os.getgid()}",
         "-p", "127.0.0.1::8096", "-v", f"{folder}/config:/config", "-v",
         f"{folder}/cache:/cache", "-v", f"{folder}/media:/media:ro", IMAGE],
        check=True, text=True, stdout=subprocess.PIPE).stdout.strip()
    try:
        port = subprocess.run(["docker", "port", container, "8096/tcp"], check=True, text=True,
                              stdout=subprocess.PIPE).stdout.strip().rsplit(":", 1)[1]
        base = f"http://127.0.0.1:{port}"
        tried(120, lambda: ask(base, "GET", "/Startup/Configuration"))
        tried(30, lambda: ask(base, "GET", "/Startup/User"))
        password = secrets.token_hex(8)
        ask(base, "POST", "/Startup/Configuration", {
            "UICulture": "en-US", "MetadataCountryCode": "US", "PreferredMetadataLanguage": "en"})
        ask(base, "POST", "/Startup/User", {"Name": "mak", "Password": password})
        ask(base, "POST", "/Startup/Complete")
        token = ask(base, "POST", "/Users/AuthenticateByName",
                    {"Username": "mak", "Pw": password})["AccessToken"]
        ask(base, "POST", "/Library/VirtualFolders?name=Music&collectionType=music"
            "&refreshLibrary=true&paths=/media",
            {"LibraryOptions": {"PathInfos": [{"Path": "/media"}]}}, token)
        # Its own scan can start before the folder is there, and find nothing.
        time.sleep(3)
        ask(base, "POST", "/Library/Refresh", None, token)
        items = tried(90, lambda: ask(
            base, "GET", "/Items?IncludeItemTypes=Audio&Recursive=true", None, token)["Items"])
        return container, {"base": base, "token": token, "item": items[0]["Id"]}
    except BaseException:
        subprocess.run(["docker", "logs", "--tail", "40", container], check=False)
        subprocess.run(["docker", "rm", "-f", container], check=False, stdout=subprocess.DEVNULL)
        raise


def proxy(base, rate, sent):
    """Passes the requests on, at a pace, and keeps (name, status, body)."""
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def do_GET(self):
            try:
                with urllib.request.urlopen(base + self.path, timeout=60) as answer:
                    status, body = answer.status, answer.read()
                    kind = answer.headers.get("Content-Type", "")
            except urllib.error.HTTPError as error:
                status, body, kind = error.code, error.read(), ""
            sent.append((self.path.split("?")[0].split("/")[-1], status, body))
            try:
                self.send_response(status)
                self.send_header("Content-Type", kind)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                for i in range(0, len(body), 16384):
                    self.wfile.write(body[i:i + 16384])
                    time.sleep(16384 / rate)
            except OSError:
                self.close_connection = True

        def log_message(self, *_):
            pass

    class Server(http.server.ThreadingHTTPServer):
        def handle_error(self, request, client_address):
            # The player closes a connection it no longer needs.
            if not isinstance(sys.exc_info()[1], ConnectionError):
                super().handle_error(request, client_address)

    server = Server(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server.server_port


def read_all(mpv, track, stop=None):
    """The samples from the first, their number, the last status and the end."""
    data, at, end = bytearray(), 0, time.monotonic() + 90
    while time.monotonic() < end:
        got = mpv.command("mak-track-read", track["id"], at, 44100)
        expect(got is not None, "mak-track-read failed")
        data += got.get("data") or b""
        at += got.get("count", 0)
        if stop and at >= stop:
            break
        if got["status"] == "pending":
            time.sleep(0.05)
        elif got["status"] != "ok" or got.get("end"):
            return bytes(data), at, got["status"], bool(got.get("end"))
    return bytes(data), at, "stopped", False


def jellyfin(name, library, published, server, folder):
    query, rate, away = JELLYFIN[name]
    sent = []
    port = proxy(server["base"], rate, sent)
    mpv = Mpv(library, ao="null", pause="yes")
    mpv.set("waveform-enabled", "yes")
    mpv.set("loudness-scan-enabled", "yes")
    mpv.command("loadfile", f"http://127.0.0.1:{port}/Audio/{server['item']}/master.m3u8"
                f"?mediaSourceId={server['item']}&deviceId=mak-{name}&playSessionId={name}"
                f"&ApiKey={server['token']}&{query}&transcodingProtocol=hls")
    expect(mpv.until(RESTART, END) == RESTART,
           f"does not play: {[(n, s) for n, s, _ in sent]}")
    track = mpv.command("mak-track-open", "yes")
    expect(track and track.get("status") == "ok", f"mak-track-open: {track}")
    if away:
        read_all(mpv, track, stop=8 * track["rate"])
        for second in (70, 0):
            mpv.command("seek", second, "absolute")
            mpv.until(RESTART)
            time.sleep(2)
    data, count, status, end = read_all(mpv, track)

    def state(what):
        return (mpv.get(what) or {}).get("state")

    limit = time.monotonic() + 20
    while not away and time.monotonic() < limit and not (
            state("waveform-data") == state("loudness-scan-data") == "ready"):
        time.sleep(0.1)
    waveform, loudness = state("waveform-data"), state("loudness-scan-data")
    mpv.close()

    # The segments in their order, after the header of fMP4, make the file.
    header, segments = b"", {}
    for file, _, body in list(sent):
        number = re.match(r"(-?\d+)\.", file)
        if number and int(number[1]) >= 0:
            segments.setdefault(int(number[1]), body)
        elif "m3u8" not in file:
            header = body
    path = f"{folder}/{name}.bytes"
    with open(path, "wb") as out:
        out.write(header + b"".join(segments[k] for k in sorted(segments)))
    mpv = Mpv(published, ao="null", pause="yes")
    mpv.command("loadfile", path)
    mpv.until(RESTART)
    file, decoded, _, _ = read_all(mpv, mpv.command("mak-track-open", "yes"))
    mpv.close()

    size = 4 * track["channels"]
    shared = min(len(data), len(file))
    first = next((i // size for i in range(shared) if data[i] != file[i]), None) \
        if data[:shared] != file[:shared] else None
    twice = {n: c for n, c in Counter(n for n, _, _ in sent).items()
             if c > 1 and "m3u8" not in n}
    told = (f"{count} samples, {status}, end {end}, {decoded} in the file, "
            f"{'the same' if first is None else f'different at {first}'}, waveform {waveform}, "
            f"loudness {loudness}, {len(segments)} segments, asked for twice {twice}")
    expect(first is None and shared >= 8 * track["rate"] * size, told)
    if away:
        # What the cache dropped is said, never made up.
        expect(end or status == "not_kept", told)
    else:
        expect(end and status == "ok" and count == decoded and not twice, told)
        expect(waveform == loudness == "ready", told)
    return told


# --- the cases, each in a process of its own


def run_case(command, name):
    began = time.monotonic()
    try:
        run = subprocess.run([sys.executable, "-B", __file__, "--case", *command, name], text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=240)
        ok, told = run.returncode == 0, run.stdout.strip()
    except subprocess.TimeoutExpired as late:
        ok, told = False, f"still running after 240 s\n{late.stdout or ''}"
    print(f"{'ok ' if ok else 'RED'} {name} ({time.monotonic() - began:.0f} s): {told}", flush=True)
    return ok


def run_all(cases, command, at_once):
    with ThreadPoolExecutor(at_once) as pool:
        results = list(pool.map(lambda name: run_case(command, name), cases))
    print(f"{sum(results)} of {len(results)} ok")
    return 0 if all(results) else 1


def main():
    if sys.argv[1:2] == ["--case"]:
        part, library, folder, *rest, name = sys.argv[2:]
        try:
            if part == "gaps":
                print(gaps(name, library, folder))
            else:
                with open(f"{folder}/server.json") as server:
                    print(jellyfin(name, library, rest[0], json.load(server), folder))
            code = 0
        except outputs.Failed as error:
            print(error)
            code = 1
        sys.stdout.flush()
        # A thread that still reads a pipe or a socket does not hold the exit.
        os._exit(code)
    if len(sys.argv) < 3 or sys.argv[1] not in ("gaps", "jellyfin"):
        sys.exit(__doc__)
    part, library = sys.argv[1], os.path.abspath(sys.argv[2])
    with tempfile.TemporaryDirectory(prefix="streams-") as folder:
        if part == "gaps":
            gaps_files(folder)
            return run_all(sys.argv[3:] or list(GAPS), [part, library, folder], 3)
        published = os.path.abspath(sys.argv[3])
        container, server = jellyfin_start(folder)
        try:
            # The token is of a server that lives as long as this run.
            with open(f"{folder}/server.json", "w") as out:
                json.dump(server, out)
            # One at a time: Jellyfin 12.4 answers 500 to a transcode that starts
            # in the same instant as another ("used by another process").
            red = run_all(sys.argv[4:] or list(JELLYFIN), [part, library, folder, published], 1)
            if red:
                log = subprocess.run(["docker", "logs", container], check=False, text=True,
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT).stdout
                # The errors with what follows them, without the token.
                errors = re.findall(r"^.*\[(?:ERR|FTL)\].*(?:\n(?!\[).*){0,12}", log, re.M)
                print("\n".join(errors[:4]).replace(server["token"], "<token>"))
            return red
        finally:
            subprocess.run(["docker", "rm", "-f", container], check=False,
                           stdout=subprocess.DEVNULL)


if __name__ == "__main__":
    sys.exit(main())
