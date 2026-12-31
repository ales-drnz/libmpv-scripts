#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Plays through the real sound servers of Linux, and listens to them.

Each case starts a PipeWire or a PulseAudio of its own, with sinks that write
what they play to a pipe. The library plays 440 Hz, and another app 1000 Hz.
A case then changes what a user can change: the default sink, a sink that goes
away, a server that stops, the exclusive mode with the sink free or in use. It
reads the properties of mpv, and the two tones in the pipe say who is heard.

Needs pipewire, wireplumber, pipewire-pulse, pulseaudio, pulseaudio-utils,
libasound2-plugins and dbus-run-session. The cases run side by side.

Usage: linux_outputs_test.py <libmpv.so> [case ...]
"""

import array
import ctypes
import math
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import wave

RATE = 48000
MUSIC, OTHER = 440, 1000
AMPLITUDE = 6000
HEARD, SILENT = AMPLITUDE // 2, AMPLITUDE // 50
DEADLINE = 12  # seconds for a change to be heard


class Failed(Exception):
    pass


def tone(path, hz, seconds=30):
    samples = array.array("h")
    for i in range(RATE * seconds):
        value = round(AMPLITUDE * math.sin(2 * math.pi * hz * i / RATE))
        samples.extend((value, value))
    with wave.open(path, "wb") as out:
        out.setparams((2, 2, RATE, 0, "NONE", ""))
        out.writeframes(samples.tobytes())


def level(samples, hz):
    """The amplitude of one frequency, by Goertzel."""
    if not samples:
        return 0
    turn = 2 * math.pi * hz / RATE
    a = b = 0.0
    for sample in samples:
        a, b = sample + 2 * math.cos(turn) * a - b, a
    power = a * a + b * b - 2 * math.cos(turn) * a * b
    return 2 * math.sqrt(max(power, 0)) / len(samples)


class Sink:
    """A sink of the server and the last tenths of a second it played."""

    def __init__(self, server, name):
        self.name = name
        self.path = os.path.join(server.dir, name + ".pipe")
        self.data = b""
        # The sink makes the pipe, unless it is there already.
        if not os.path.exists(self.path):
            os.mkfifo(self.path)
        self.fd = os.open(self.path, os.O_RDWR)
        self.module = server.pactl(
            "load-module", "module-pipe-sink", f"sink_name={name}",
            f"file={self.path}", "format=s16le", f"rate={RATE}", "channels=2")
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        # The pipe of PulseAudio has no clock but its reader.
        start, total = time.monotonic(), 0
        while True:
            data = os.read(self.fd, RATE // 25 * 4)
            self.data = (self.data + data)[-RATE:]
            total += len(data)
            early = start + total / (RATE * 4) - time.monotonic()
            if early > 0:
                time.sleep(early)
            else:
                start -= early

    def levels(self):
        """The music and the other app, in the next 0.1 s of sound."""
        self.data = b""
        end = time.monotonic() + 1
        size = RATE // 10 * 4
        while len(self.data) < size and time.monotonic() < end:
            time.sleep(0.02)
        data = self.data[:size]
        left = array.array("h", data[: len(data) // 4 * 4])[::2]
        return tuple(round(level(left, hz)) for hz in (MUSIC, OTHER))


class Server:
    """PipeWire or PulseAudio, in a runtime dir of its own."""

    def __init__(self, kind):
        self.kind = kind
        self.dir = tempfile.mkdtemp(prefix="outputs-")
        self.env = {**os.environ, "XDG_RUNTIME_DIR": self.dir, "HOME": self.dir,
                    "PULSE_SERVER": f"unix:{self.dir}/pulse/native"}
        self.log = open(os.path.join(self.dir, "server.log"), "ab")
        self.processes = []
        self.start()

    def _spawn(self, *command):
        self.processes.append(subprocess.Popen(
            command, env=self.env, stdout=self.log, stderr=self.log,
            start_new_session=True))

    def start(self):
        if self.kind == "pipewire":
            self._spawn("pipewire")
            self._wait(lambda: os.path.exists(f"{self.dir}/pipewire-0"), "pipewire")
            self._spawn("dbus-run-session", "--", "wireplumber")
            self._spawn("pipewire-pulse")
        else:
            self._spawn("pulseaudio", "-n", "--daemonize=no", "--exit-idle-time=-1",
                        "-L", "module-native-protocol-unix")
        self._wait(lambda: self.pactl("info", check=False), self.kind)

    def stop(self):
        for process in reversed(self.processes):
            os.killpg(process.pid, signal.SIGKILL)
            process.wait()
        self.processes.clear()
        for name in ("pipewire-0", "pipewire-0.lock", "pulse"):
            path = os.path.join(self.dir, name)
            shutil.rmtree(path) if os.path.isdir(path) else (
                os.path.exists(path) and os.remove(path))

    def close(self):
        self.stop()
        shutil.rmtree(self.dir, ignore_errors=True)

    def _wait(self, ready, what):
        end = time.monotonic() + 10
        while not ready():
            if time.monotonic() > end:
                raise Failed(f"{what} did not start")
            time.sleep(0.05)

    def pactl(self, *arguments, check=True):
        run = subprocess.run(["pactl", *arguments], env=self.env, text=True,
                             capture_output=True, timeout=10)
        if run.returncode:
            if check:
                raise Failed(f"pactl {' '.join(arguments)}: {run.stderr.strip()}")
            return None
        return run.stdout.strip()

    def sink(self, name, default=False):
        sink = Sink(self, name)
        if default:
            self.default(sink)
        return sink

    def default(self, sink):
        # WirePlumber keeps the default, and can start after the server answers.
        self._wait(lambda: self.pactl("set-default-sink", sink.name, check=False)
                   is not None, "the default sink")

    def unplug(self, sink):
        self.pactl("unload-module", sink.module)

    def other_app(self, sink):
        return subprocess.Popen(["paplay", "-d", sink.name, self.dir + "/other.wav"],
                                env=self.env, stderr=subprocess.DEVNULL)


class Event(ctypes.Structure):
    _fields_ = [("id", ctypes.c_int), ("error", ctypes.c_int),
                ("userdata", ctypes.c_uint64), ("data", ctypes.c_void_p)]


class LogMessage(ctypes.Structure):
    _fields_ = [("prefix", ctypes.c_char_p), ("level", ctypes.c_char_p),
                ("text", ctypes.c_char_p), ("log_level", ctypes.c_int)]


class Player:
    """mpv through its client API, as the kit starts it."""

    def __init__(self, server, driver, **options):
        self.mpv = ctypes.CDLL(LIBRARY)
        self.mpv.mpv_create.restype = ctypes.c_void_p
        self.mpv.mpv_get_property_string.restype = ctypes.c_void_p
        self.mpv.mpv_wait_event.restype = ctypes.POINTER(Event)
        self.mpv.mpv_wait_event.argtypes = [ctypes.c_void_p, ctypes.c_double]
        self.handle = ctypes.c_void_p(self.mpv.mpv_create())
        self.opened = 0
        self.log = []
        settings = {"vid": "no", "config": "no", "idle": "yes", "loop-file": "inf",
                    "audio-fallback-to-null": "yes", "ao": driver}
        settings.update({k.replace("_", "-"): v for k, v in options.items()})
        for name, value in settings.items():
            self.mpv.mpv_set_option_string(self.handle, name.encode(), value.encode())
        if self.mpv.mpv_initialize(self.handle) < 0:
            raise Failed("mpv_initialize")
        self.mpv.mpv_request_log_messages(self.handle, b"info")
        self.command("loadfile", server.dir + "/music.wav")

    def command(self, *words):
        line = (ctypes.c_char_p * (len(words) + 1))(*[w.encode() for w in words], None)
        if self.mpv.mpv_command(self.handle, line) < 0:
            raise Failed(f"mpv_command {words}")

    def set(self, name, value):
        self.mpv.mpv_set_property_string(self.handle, name.encode(), value.encode())

    def get(self, name):
        raw = self.mpv.mpv_get_property_string(self.handle, name.encode())
        if not raw:
            return None
        value = ctypes.string_at(raw).decode()
        self.mpv.mpv_free(ctypes.c_void_p(raw))
        return value

    def drain(self):
        while True:
            event = self.mpv.mpv_wait_event(self.handle, 0).contents
            if event.id == 0:
                return
            if event.id == 2:
                message = ctypes.cast(event.data, ctypes.POINTER(LogMessage)).contents
                text = message.text.decode(errors="replace").strip()
                self.log.append(f"[{message.prefix.decode()}] {text}")
                self.opened += text.startswith("AO: [")

    def close(self):
        self.mpv.mpv_terminate_destroy(self.handle)


class Case:
    def __init__(self, server, driver):
        self.server = Server(server)
        self.driver = driver
        self.player = None
        shutil.copy(os.path.join(TONES, "music.wav"), self.server.dir)
        shutil.copy(os.path.join(TONES, "other.wav"), self.server.dir)

    def play(self, **options):
        os.environ.update({k: self.server.env[k]
                           for k in ("XDG_RUNTIME_DIR", "PULSE_SERVER", "HOME")})
        self.player = Player(self.server, self.driver, **options)

    def expect(self, what, sink=None, music=True, other=False, **properties):
        """Waits until the properties and the sound of [sink] are these."""
        properties = {k.replace("_", "-"): v for k, v in properties.items()}
        end = time.monotonic() + DEADLINE
        while True:
            self.player.drain()
            seen = {name: self.player.get(name) for name in properties}
            heard = sink.levels() if sink else None
            good = seen == properties and (sink is None or all(
                value > HEARD if wanted else value < SILENT
                for value, wanted in zip(heard, (music, other))))
            if good or time.monotonic() > end:
                break
            time.sleep(0.05)
        text = f"{what}: {seen or ''} {'' if heard is None else heard}"
        print(("  ok   " if good else "  FAIL ") + text, flush=True)
        if not good:
            raise Failed(what)

    def close(self):
        if self.player:
            self.player.close()
        self.server.close()


def default_sink(case):
    one, two = case.server.sink("one", default=True), case.server.sink("two")
    case.play()
    case.expect("the default sink", one)
    case.server.default(two)
    case.expect("another default sink", two)
    case.expect("the first one is silent", one, music=False)


def unplugged(case):
    one, two = case.server.sink("one"), case.server.sink("two", default=True)
    case.play(audio_device=f"{case.driver}/one")
    case.expect("the sink asked for", one, current_ao=case.driver)
    case.server.unplug(one)
    case.expect("without it, the other one", two, current_ao=case.driver)


def last_sink(case):
    case.server.sink("one", default=True)
    case.play()
    case.expect("it plays", current_ao=case.driver, audio_output_state="active")
    case.server.stop()
    case.expect("without a server the position runs", current_ao="null")
    case.server.start()
    one = case.server.sink("again", default=True)
    case.player.command("ao-reload")
    case.expect("the server is back", one, current_ao=case.driver)


def exclusive_free(case):
    one = case.server.sink("one", default=True)
    case.play(audio_exclusive="yes")
    case.expect("the sink is free", one, audio_exclusive_state="active")
    other = case.server.other_app(one)
    time.sleep(1)
    case.expect("another app is not heard", one, audio_exclusive_state="active")
    other.kill()
    case.player.set("pause", "yes")
    case.expect("paused", one, music=False, audio_exclusive_state="active")
    case.player.set("pause", "no")
    case.expect("resumed", one, audio_exclusive_state="active")
    case.player.set("audio-exclusive", "no")
    case.expect("not any more", one, audio_exclusive_state="off")
    other = case.server.other_app(one)
    case.expect("another app is heard", one, other=True)
    other.kill()


def exclusive_in_use(case):
    one = case.server.sink("one", default=True)
    other = case.server.other_app(one)
    time.sleep(1)
    case.play(audio_exclusive="yes")
    case.expect("the sink is in use", one, other=True, audio_exclusive_state="in-use")
    if case.player.opened != 1:
        raise Failed(f"the output opened {case.player.opened} times")
    other.kill()
    other.wait()
    case.expect("the other app is gone", one, audio_exclusive_state="in-use")
    case.player.command("ao-reload")
    case.expect("asked again", one, audio_exclusive_state="active")


def exclusive_unsupported(case):
    one = case.server.sink("one", default=True)
    case.play(audio_exclusive="yes")
    case.expect("a driver without it", one, current_ao=case.driver,
                audio_exclusive_state="unsupported")


def alsa_default(case):
    """ALSA with its default device on the server, as distributions set it."""
    with open(case.server.dir + "/.asoundrc", "w", encoding="ascii") as out:
        out.write("pcm.!default { type pulse }\nctl.!default { type pulse }\n")
    exclusive_unsupported(case)


CASES = {
    f"{name}:{driver}": (server, driver, run)
    for name, run, drivers in (
        ("default", default_sink, ("pipewire", "pulse")),
        ("unplugged", unplugged, ("pipewire", "pulse")),
        ("restart", last_sink, ("pipewire", "pulse")),
        ("exclusive-free", exclusive_free, ("pipewire",)),
        ("exclusive-in-use", exclusive_in_use, ("pipewire",)),
        ("exclusive", exclusive_unsupported, ("pulse",)),
        ("exclusive", alsa_default, ("alsa",)),
    )
    for driver in drivers
    for server in ("pipewire" if driver == "pipewire" else "pulseaudio",)
}


def run_case(name):
    server, driver, run = CASES[name]
    case = None
    try:
        case = Case(server, driver)
        run(case)
        return 0
    except Failed as error:
        print(f"  {name}: {error}")
        if case and case.player:
            case.player.drain()
            print("\n".join("    " + line for line in case.player.log[-15:]))
        return 1
    finally:
        if case:
            case.close()


def main():
    names = sys.argv[2:] or list(CASES)
    if len(names) == 1:
        return run_case(names[0])
    # A process for each case: the environment names its server.
    runs = [(name, subprocess.Popen(
        [sys.executable, __file__, LIBRARY, name], stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT, text=True, env={**os.environ, "TONES": TONES}))
        for name in names]
    failed = 0
    for name, process in runs:
        output = process.communicate()[0]
        failed += process.returncode != 0
        print(f"{'FAIL' if process.returncode else 'ok  '} {name}\n{output}", end="")
    print(f"{len(runs) - failed} passed, {failed} failed")
    return failed != 0


if __name__ == "__main__":
    LIBRARY = os.path.abspath(sys.argv[1])
    TONES = os.environ.get("TONES") or tempfile.mkdtemp(prefix="tones-")
    if "TONES" not in os.environ:
        tone(os.path.join(TONES, "music.wav"), MUSIC)
        tone(os.path.join(TONES, "other.wav"), OTHER)
    sys.exit(main())
