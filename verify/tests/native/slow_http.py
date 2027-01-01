#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
Minimal HTTP file server with Range support and a byte rate limit, for the
native tests that read a file over HTTP. Logs one line per GET to stderr.

Usage: slow_http.py <dir> <port> <bytes per second> [cut] [option ...]
On port 0 it takes a free one, and prints it once it listens.

With cut, the first response that reaches byte offset cut of the file stops
there and closes the connection, and a request to resume from cut gets 503
with Content-Length 0 (a download cut short for good). The options:

  resume          a request that resumes from cut is served, so the
                  client's reconnect repairs the drop
  cutfrom=<byte>  cut stops only a response that starts at or past that
                  byte: the range of a seek, whatever the client read from
                  the start before it
  drop            a request that resumes from cut gets no reply: the
                  connection closes before the status line
  down            the server exits once the cut is sent, so every reconnect
                  is refused (the network is gone)
  outage          once the cut is sent, every request gets no reply, as with
                  drop, until a request for /up (answered 204) ends the
                  outage: a server that comes back
  hang            with outage, a request gets no reply and its connection
                  stays open until /up: a server that does not answer
  outagefrom=<name>
                  the outage starts with the first request for that file,
                  which gets no reply, with no cut (a segment of a stream
                  the network loses); /up ends it
  live=<name>     that playlist is served live: the segments it lists (1 s
                  each) enter one per second from the first request on, with
                  the last 6 of them in it and no end
  event           with live, all the segments so far stay in the playlist, of
                  type EVENT: a transcode under way
  outageat=<s>    the outage starts <s> seconds after the first request of
                  the live playlist, and lasts outagefor=<s> seconds. Its
                  requests get no reply, or outagecode=<code> with no body;
                  outageonly=<suffix> keeps it to the files with that suffix
  norange         no Accept-Ranges, and a Range header is ignored (200 with
                  the whole file); cut stops every response
  fakerange       a Range header is ignored as with norange, but the server
                  says Accept-Ranges: bytes
  reset           the cut ends with a reset of the connection, not a close
  refuseonce=<n>  the first request after the cut gets 503 with a body of n
                  bytes, the ones after it are served
  nolength        the size is never told: no Content-Length, the body ends
                  when the connection closes, a range from 0 gets 200 and a
                  range past the end 416 without Content-Range
  chunked         a live stream: 200 with Transfer-Encoding: chunked (chunks
                  of 16384 bytes, then the last chunk of size 0), no
                  Content-Length, no Range support; cut stops every
                  response inside the chunk that holds it
  between         with chunked, cut stops at the last chunk boundary before
                  it instead
  close           with chunked, the response says Connection: close
  ranges          with chunked, the response says Accept-Ranges: bytes, and
                  a request with a range from past 0 gets 503 with
                  Content-Length 0 (with resume: 206 with the rest,
                  chunked); a range that starts at or past the end gets 416
  missing=<name>  that file answers 404
  restarted       a file asked for again is another one, <name>.b.<ext>,
                  where there is one: the segments of a transcode the server
                  started again
  s<code>=<name>  that file answers with that status and no body (s403,
                  s500 ...), whether it exists or not
  page=<name>     that file answers 200 with a short text/html page, as a
                  captive portal does
  html=<pattern>  the files whose name matches the regular expression are
                  served as text/html, whatever they are
  loop=<name>     that file answers with a redirect to itself
  wait=<name>:<byte>
                  the first response for that file stops at that byte, and goes
                  on after a request for /up: the amount that came is known
  cutfile=<name>  every response for that file stops at half of it
  badchunk=<name> that file is sent chunked, in chunks of a quarter of it,
                  and the third chunk says a size of 2^64 - 1, which http.c
                  takes for an invalid one (EINVAL): a read error that is
                  not the network's, at half of the file
  refuse=<code>   once the cut is sent, every request gets that status with
                  Content-Length 0 (404, 403, 503 ...), until a request for
                  /up: a file gone, a signed URL that expired, a server
                  that is down for a while
  retryafter=<s>  with refuse or s<code>, the refused reply says Retry-After: <s>
  seekfail        a request with a range that starts past 0 gets no reply
                  (the connection closes before the status line) until a
                  request for /up: the response from the start goes on, a
                  seek of the client fails

  deny=<code>:<pattern>
                  the files whose name matches the regular expression get
                  that status with no body, until a request for /up; with
                  denytimes=<n> only the first n requests for each, with
                  denyafter=<n> only the ones after the first n, with denyup
                  only once /up was asked for (a server that comes back
                  without the session). The code page is that of page=
  http11          the connections are kept open (HTTP/1.1)

  key             a file is served to a request whose header X-Key is its
                  name without the extension, any other gets 403

  gzip=<what>     every file is sent with Content-Encoding: gzip, without
                  Content-Length: ok, header (its first 10 bytes, then the
                  rest 0.2 s later), bad (the data after that header is
                  invalid), mid (invalid from half of the file on), raw (a
                  deflate stream with no gzip or zlib header), members (a
                  gzip of three members), trailing (zeros after the gzip),
                  ranges (with Content-Length, and at most 64 KiB in a 206,
                  whatever the range asked for), rangedmembers (both)

A range that starts at or past the end of the file gets 416. A request for
/asked/<name> is answered with how many there were for that file.
"""
import gzip, http.server, os, socket, struct, sys, time, re, zlib
ROOT, PORT, RATE = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
CUT = 0
OPTS = {}
for a in sys.argv[4:]:
    if a.isdigit():
        CUT = int(a)
    elif a:
        k, _, v = a.partition('=')
        OPTS[k] = v
RESUME, NORANGE, NOLENGTH = 'resume' in OPTS, 'norange' in OPTS, 'nolength' in OPTS
DROP, DOWN = 'drop' in OPTS, 'down' in OPTS
OUTAGE = 'outage' in OPTS or 'outagefrom' in OPTS
CHUNKED, BETWEEN, CLOSE = 'chunked' in OPTS, 'between' in OPTS, 'close' in OPTS
RANGES = 'ranges' in OPTS
FAKERANGE, RESET = 'fakerange' in OPTS, 'reset' in OPTS
refuse_once = int(OPTS.get('refuseonce', 0))
SEEKFAIL = 'seekfail' in OPTS
CUTFROM = int(OPTS.get('cutfrom', 0))
REFUSE = int(OPTS['refuse']) if OPTS.get('refuse') else 0
LIVE_WINDOW = 6
WAIT = OPTS['wait'].partition(':') if 'wait' in OPTS else None
DENY = OPTS['deny'].partition(':') if 'deny' in OPTS else None
live_start = 0.0
counts = {}
asked = set()
TYPES = {'.flac': 'audio/flac', '.mp3': 'audio/mpeg', '.opus': 'audio/ogg', '.m3u8': 'application/vnd.apple.mpegurl',
         '.ts': 'video/mp2t', '.aac': 'audio/aac', '.mp4': 'audio/mp4', '.mpd': 'application/dash+xml', '.m4s': 'audio/mp4'}
cut_done = False
outage_over = False
class H(http.server.BaseHTTPRequestHandler):
    def send_page(self):
        body = b'<!DOCTYPE html><html><body>Sign in to the network</body></html>\n'
        sys.stderr.write(f'GET {self.path} page\n')
        self.send_response(200); self.send_header('Content-Type', 'text/html; charset=utf-8')
        self.send_header('Content-Length', str(len(body))); self.end_headers()
        self.wfile.write(body)
    def do_GET(self):
        global cut_done, outage_over, live_start, refuse_once
        name = os.path.basename(self.path)
        if self.path.startswith('/asked/'):
            body = str(counts.get(name, 0)).encode()
            self.send_response(200); self.send_header('Content-Length', str(len(body))); self.end_headers()
            self.wfile.write(body)
            return
        counts[name] = counts.get(name, 0) + 1
        if name == OPTS.get('live') and not live_start:
            live_start = time.time()
        if self.timed_outage(name):
            return
        if name == OPTS.get('live'):
            self.send_live(os.path.join(ROOT, name))
            return
        if 'key' in OPTS and self.headers.get('X-Key') != os.path.splitext(name)[0]:
            sys.stderr.write(f'GET {self.path} key {self.headers.get("X-Key")} 403\n')
            self.send_response(403); self.send_header('Content-Length', '0'); self.end_headers()
            return
        if (OUTAGE or SEEKFAIL or REFUSE or DENY or WAIT) and self.path == '/up':
            outage_over = True
            sys.stderr.write('GET /up: outage over\n')
            self.send_response(204); self.send_header('Content-Length', '0'); self.end_headers()
            return
        if DENY and ('denyup' in OPTS) == outage_over and re.fullmatch(DENY[2], name) and \
                int(OPTS.get('denyafter', 0)) < counts[name] <= int(OPTS.get('denytimes', 1 << 30)):
            if DENY[0] == 'page':
                self.send_page()
                return
            sys.stderr.write(f'GET {self.path} {DENY[0]}\n')
            self.send_response(int(DENY[0])); self.send_header('Content-Length', '0'); self.end_headers()
            return
        if name == OPTS.get('outagefrom') and not outage_over:
            cut_done = True
        m0 = re.match(r'bytes=(\d+)-', self.headers.get('Range', ''))
        if SEEKFAIL and not outage_over and m0 and int(m0.group(1)) > 0:
            sys.stderr.write(f'GET {self.path} {self.headers.get("Range", "")} dropped (seekfail)\n')
            self.close_connection = True
            return
        if REFUSE and cut_done and not outage_over:
            sys.stderr.write(f'GET {self.path} {self.headers.get("Range", "")} {REFUSE}\n')
            self.send_response(REFUSE)
            if OPTS.get('retryafter'):
                self.send_header('Retry-After', OPTS['retryafter'])
            self.send_header('Content-Length', '0'); self.end_headers()
            return
        if refuse_once and cut_done:
            sys.stderr.write(f'GET {self.path} {self.headers.get("Range", "")} 503 with a body\n')
            self.send_response(503); self.send_header('Content-Length', str(refuse_once)); self.end_headers()
            self.wfile.write(b'x' * refuse_once)
            refuse_once = 0
            return
        if OUTAGE and cut_done and not outage_over:
            sys.stderr.write(f'GET {self.path} {self.headers.get("Range", "")} dropped (outage)\n')
            while 'hang' in OPTS and not outage_over:
                time.sleep(0.05)
            self.close_connection = True
            return
        for k, v in OPTS.items():
            if re.fullmatch(r's\d{3}', k) and v == name:
                sys.stderr.write(f'GET {self.path} {k[1:]}\n')
                self.send_response(int(k[1:])); self.send_header('Content-Length', '0')
                if OPTS.get('retryafter'):
                    self.send_header('Retry-After', OPTS['retryafter'])
                self.end_headers()
                return
        if name == OPTS.get('loop'):
            sys.stderr.write(f'GET {self.path} 302\n')
            self.send_response(302); self.send_header('Location', self.path)
            self.send_header('Content-Length', '0'); self.end_headers()
            return
        if name == OPTS.get('page'):
            self.send_page()
            return
        p = os.path.join(ROOT, name)
        if 'restarted' in OPTS and name in asked and os.path.isfile('.b'.join(os.path.splitext(p))):
            p = '.b'.join(os.path.splitext(p))
            sys.stderr.write(f'RESTARTED {name}\n')
        asked.add(name)
        if name == OPTS.get('missing') or not os.path.isfile(p):
            sys.stderr.write(f'GET {self.path} 404\n')
            self.send_response(404); self.send_header('Content-Length', '0'); self.end_headers()
            return
        size = os.path.getsize(p)
        if 'gzip' in OPTS:
            self.send_gzip(p, OPTS['gzip'])
            return
        if name == OPTS.get('badchunk'):
            self.send_badchunk(p, size)
            return
        if CHUNKED:
            m = re.match(r'bytes=(\d+)-', self.headers.get('Range', '')) if RANGES else None
            start = int(m.group(1)) if m else 0
            if m and start >= size:
                sys.stderr.write(f'GET {self.path} range={start}- 416\n')
                self.send_response(416); self.send_header('Content-Range', f'bytes */{size}')
                self.send_header('Content-Length', '0'); self.end_headers()
            elif start and not RESUME:
                sys.stderr.write(f'GET {self.path} range={start}- refused\n')
                self.send_response(503); self.send_header('Content-Length', '0'); self.end_headers()
            else:
                self.send_chunked(p, size, start, size if start else CUT)
            return
        start, end = 0, size - 1
        m = None if NORANGE or FAKERANGE else re.match(r'bytes=(\d+)-(\d*)', self.headers.get('Range', ''))
        if m and NOLENGTH and int(m.group(1)) == 0:
            m = None
        if m:
            start = int(m.group(1)); end = int(m.group(2)) if m.group(2) else size - 1
        if m and start >= size:
            sys.stderr.write(f'GET {self.path} range={start}- 416\n')
            self.send_response(416)
            if not NOLENGTH:
                self.send_header('Content-Range', f'bytes */{size}')
            self.send_header('Content-Length', '0'); self.end_headers()
            return
        if CUT and cut_done and start == CUT and not RESUME:
            sys.stderr.write(f'GET {self.path} range={start}- {"dropped" if DROP else "refused"}\n')
            if DROP:
                self.close_connection = True
            else:
                self.send_response(503); self.send_header('Content-Length', '0'); self.end_headers()
            return
        # The offset this response stops at, 0 for none.
        stop = size // 2 if name == OPTS.get('cutfile') else 0
        if CUT and start >= CUTFROM and (NORANGE or FAKERANGE or not cut_done):
            stop = CUT
        if m:
            self.send_response(206)
            self.send_header('Content-Range', f'bytes {start}-{end}/{"*" if NOLENGTH else size}')
        else:
            self.send_response(200)
        if not NOLENGTH:
            self.send_header('Content-Length', str(end - start + 1))
        else:
            self.send_header('Connection', 'close')
        if not NORANGE:
            self.send_header('Accept-Ranges', 'bytes')
        self.send_header('Content-Type', 'text/html' if re.fullmatch(OPTS.get('html', ''), name) else
                         TYPES.get(os.path.splitext(name)[1], 'application/octet-stream'))
        self.end_headers()
        sys.stderr.write(f'GET {self.path} range={start}-{end}\n')
        wait = int(WAIT[2]) if WAIT and name == WAIT[0] and counts[name] == 1 else 0
        with open(p, 'rb') as f:
            f.seek(start); left = end - start + 1; pos = start
            try:
                while left > 0:
                    n = min(16384, left)
                    if pos < wait:
                        n = min(n, wait - pos)
                    elif wait:
                        sys.stderr.write(f'WAIT at {pos}\n')
                        while not outage_over:
                            time.sleep(0.01)
                        wait = 0
                    if stop and pos < stop <= pos + n:
                        cut_done = cut_done or stop == CUT
                        self.wfile.write(f.read(stop - pos))
                        sys.stderr.write(f'CUT at {stop}\n')
                        if RESET:
                            time.sleep(0.2)
                            self.connection.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
                            os.close(self.connection.detach())
                            self.close_connection = True
                            return
                        if DOWN and stop == CUT:
                            self.wfile.flush(); sys.stderr.write('DOWN\n'); sys.stderr.flush()
                            os._exit(0)
                        break
                    b = f.read(n); self.wfile.write(b); left -= len(b); pos += len(b); time.sleep(len(b) / RATE)
            except (BrokenPipeError, ConnectionResetError):
                pass
    def timed_outage(self, name):
        if 'outageat' not in OPTS or not live_start:
            return False
        t = time.time() - live_start - float(OPTS['outageat'])
        if not 0 <= t < float(OPTS['outagefor']) or not name.endswith(OPTS.get('outageonly', '')):
            return False
        sys.stderr.write(f'GET {self.path} {OPTS.get("outagecode", "dropped")} (outage)\n')
        if 'outagecode' in OPTS:
            self.send_response(int(OPTS['outagecode']))
            self.send_header('Content-Length', '0'); self.end_headers()
        else:
            self.close_connection = True
        return True
    def send_live(self, p):
        with open(p, encoding='utf-8') as f:
            lines = f.read().splitlines()
        first = next(i for i, s in enumerate(lines) if s.startswith('#EXTINF'))
        head = [s for s in lines[:first] if 'MEDIA-SEQUENCE' not in s and 'PLAYLIST-TYPE' not in s]
        if 'event' in OPTS:
            head.append('#EXT-X-PLAYLIST-TYPE:EVENT')
        segs = [f'{a}\n{b}' for a, b in zip(lines[first:], lines[first + 1:]) if a.startswith('#EXTINF')]
        end = min(len(segs), LIVE_WINDOW + int(time.time() - live_start))
        seq = 0 if 'event' in OPTS else max(0, end - LIVE_WINDOW)
        body = '\n'.join(head + [f'#EXT-X-MEDIA-SEQUENCE:{seq}'] + segs[seq:end] + ['']).encode()
        sys.stderr.write(f'GET {self.path} live {seq}-{end}\n')
        self.send_response(200); self.send_header('Content-Type', TYPES['.m3u8'])
        self.send_header('Content-Length', str(len(body))); self.end_headers()
        self.wfile.write(body)
    def send_chunked(self, p, size, start, cut):
        self.protocol_version = 'HTTP/1.1'
        self.close_connection = True
        if start:
            self.send_response(206); self.send_header('Content-Range', f'bytes {start}-{size - 1}/{size}')
        else:
            self.send_response(200)
        self.send_header('Transfer-Encoding', 'chunked')
        if RANGES:
            self.send_header('Accept-Ranges', 'bytes')
        if CLOSE:
            self.send_header('Connection', 'close')
        self.send_header('Content-Type', TYPES.get(os.path.splitext(p)[1], 'application/octet-stream'))
        self.end_headers()
        sys.stderr.write(f'GET {self.path} chunked{f" range={start}-" if start else ""}\n')
        with open(p, 'rb') as f:
            try:
                f.seek(start); pos = start
                while pos < size:
                    b = f.read(16384)
                    if cut and pos + len(b) > cut:
                        if not BETWEEN:
                            self.wfile.write(b'%x\r\n' % len(b) + b[:cut - pos])
                        sys.stderr.write(f'CUT at {cut if not BETWEEN else pos}\n')
                        return
                    self.wfile.write(b'%x\r\n' % len(b) + b + b'\r\n')
                    pos += len(b); time.sleep(len(b) / RATE)
                self.wfile.write(b'0\r\n\r\n')
            except (BrokenPipeError, ConnectionResetError):
                pass
    def send_gzip(self, p, what):
        with open(p, 'rb') as f:
            data = f.read()
        half = len(data) // 2
        c = zlib.compressobj(6, zlib.DEFLATED, -15 if what == 'raw' else 31)
        body = c.compress(data[:half]) + c.flush(zlib.Z_FULL_FLUSH)
        # A block of type 3 does not exist: inflate() fails on it.
        body = body[:10] + b'\xff' * 4096 if what == 'bad' else \
            body + b'\xff' * 4096 if what == 'mid' else body + c.compress(data[half:]) + c.flush()
        if what in ('members', 'rangedmembers'):
            third = len(data) // 3
            body = b''.join(gzip.compress(d, 6, mtime=0) for d in
                            (data[:third], data[third:2 * third], data[2 * third:]))
        elif what == 'trailing':
            body += bytes(1000)
        if what.startswith('ranged') or what == 'ranges':
            m = re.match(r'bytes=(\d+)-(\d*)', self.headers.get('Range', 'bytes=0-'))
            start = int(m.group(1))
            end = min(int(m.group(2) or len(body)), start + 65535, len(body) - 1)
            sys.stderr.write(f'GET {self.path} gzip {what} range={start}-{end} of {len(body)}\n')
            if start >= len(body):
                self.send_response(416); self.send_header('Content-Range', f'bytes */{len(body)}')
                self.send_header('Content-Length', '0'); self.end_headers()
                return
            self.send_response(206); self.send_header('Content-Encoding', 'gzip')
            self.send_header('Content-Range', f'bytes {start}-{end}/{len(body)}')
            self.send_header('Content-Length', str(end - start + 1)); self.send_header('Accept-Ranges', 'bytes')
            self.send_header('Content-Type', TYPES.get(os.path.splitext(p)[1], 'application/octet-stream'))
            self.end_headers()
            try:
                self.wfile.write(body[start:end + 1])
            except (BrokenPipeError, ConnectionResetError):
                pass
            return
        sys.stderr.write(f'GET {self.path} gzip {what}\n')
        self.close_connection = True
        self.send_response(200); self.send_header('Content-Encoding', 'gzip'); self.send_header('Connection', 'close')
        self.send_header('Content-Type', TYPES.get(os.path.splitext(p)[1], 'application/octet-stream'))
        self.end_headers()
        try:
            if what == 'header':
                self.wfile.write(body[:10]); self.wfile.flush(); time.sleep(0.2)
                body = body[10:]
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass
    def send_badchunk(self, p, size):
        self.protocol_version = 'HTTP/1.1'
        self.close_connection = True
        self.send_response(200); self.send_header('Transfer-Encoding', 'chunked')
        self.send_header('Content-Type', TYPES.get(os.path.splitext(p)[1], 'application/octet-stream'))
        self.end_headers()
        sys.stderr.write(f'GET {self.path} badchunk\n')
        n = (size + 3) // 4
        with open(p, 'rb') as f:
            try:
                for _ in range(2):
                    b = f.read(n)
                    self.wfile.write(b'%x\r\n' % len(b) + b + b'\r\n')
                self.wfile.write(b'ffffffffffffffff\r\n')
                self.wfile.flush()
                sys.stderr.write(f'BAD CHUNK at {2 * n}\n')
            except (BrokenPipeError, ConnectionResetError):
                pass
    def log_message(self, *a): pass
if 'http11' in OPTS:
    H.protocol_version = 'HTTP/1.1'
server = http.server.ThreadingHTTPServer(('127.0.0.1', PORT), H)
if not PORT:
    print(server.server_port, flush=True)
server.serve_forever()
