#!/usr/bin/env python3
# Copyright (c) 2026 ihiroky
#
# SPDX-License-Identifier: MIT
"""Run the virtual touchpad on Linux without the keyboard.

Creates a HID device through /dev/uhid from the firmware's report descriptor,
feeds it frames from src/gesture.c, and checks what libinput makes of them.
The desktop does not see the events unless --visible is given.
"""

import argparse
import ctypes as C
import fcntl
import glob
import multiprocessing
import os
import select
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
NAME = "Virtual Touchpad Emulator"
WIDTH, HEIGHT, SCALE = 20000, 16000, 4  # as in gesture_test.c
ZOOM_COUNTS, ZOOM_DOUBLE = 1200, 65536  # default of zoom-counts, VTP_ZOOM_DOUBLE
NONE, SCROLL, ZOOM, SWIPE3, SWIPE4 = 0, 1, 2, 3, 4  # enum vtp_mode
FRAME = 0.008
WORKERS = 5  # devices that play scenarios at the same time
GESTURE_SIZE = 1024  # more than struct vtp_gesture

UHID_DESTROY, UHID_GET_REPORT, UHID_GET_REPORT_REPLY = 1, 9, 10
UHID_CREATE2, UHID_INPUT2, UHID_SET_REPORT, UHID_SET_REPORT_REPLY = 11, 12, 13, 14
UHID_EVENT_SIZE = 4380
EVIOCGRAB = 0x40044590

BUTTON, SCROLL_WHEEL, SCROLL_FINGER = 402, 404, 405
SWIPE_BEGIN, SWIPE_UPDATE, SWIPE_END = 800, 801, 802
PINCH_BEGIN, PINCH_UPDATE, PINCH_END = 803, 804, 805
EVENT_NAMES = {400: "motion", BUTTON: "button", SCROLL_WHEEL: "wheel", SCROLL_FINGER: "scroll",
               SWIPE_BEGIN: "swipe begin", SWIPE_UPDATE: "swipe", SWIPE_END: "swipe end",
               PINCH_BEGIN: "pinch begin", PINCH_UPDATE: "pinch", PINCH_END: "pinch end",
               806: "hold begin", 807: "hold end"}


class Config(C.Structure):
    _fields_ = [("width", C.c_int32), ("height", C.c_int32), ("start_threshold", C.c_int32),
                ("min_contact_ms", C.c_uint32), ("inertia_ms", C.c_uint32),
                ("coast_ms", C.c_uint32), ("coast_speed", C.c_int32), ("coast_drop_percent", C.c_int32),
                ("coast_boost_percent", C.c_int32), ("coast_stop", C.c_int32)]


class Frame(C.Structure):
    _fields_ = [("count", C.c_uint8), ("tip", C.c_bool),
                ("x", C.c_uint16 * 5), ("y", C.c_uint16 * 5)]


def build_gesture():
    out = ROOT / "build/libgesture.so"
    out.parent.mkdir(exist_ok=True)
    subprocess.run(["cc", "-shared", "-fPIC", "-o", out, ROOT / "src/gesture.c"], check=True)
    lib = C.CDLL(str(out))
    lib.vtp_gesture_step.restype = C.c_bool
    lib.vtp_gesture_step.argtypes = [C.c_void_p, C.POINTER(Config), C.c_uint32, C.c_int,
                                     C.c_int32, C.c_int32, C.POINTER(Frame)]
    return lib


class Touchpad:
    """The USB side of the firmware, on uhid."""

    def __init__(self, name, descriptor, lib):
        self.lib = lib
        self.config = Config(WIDTH, HEIGHT, 8, 350, 3000, 900, 70, 80, 100, 100)
        self.gesture = C.create_string_buffer(GESTURE_SIZE)
        self.touching = False
        self.contacts = []  # (fingers, seconds) of every contact
        self.zoom_rest = 0
        self.features = {2: b"\x02\x05", 3: b"\x03" + bytes(256), 4: b"\x04\x00", 5: b"\x05\x03"}
        self.fd = os.open("/dev/uhid", os.O_RDWR)
        self.write(UHID_CREATE2, struct.pack(
            "<128s64s64sHHIIII4096s", name.encode(), b"", b"", len(descriptor), 3,
            0x1D50, 0x615E, 0, 0, descriptor))
        threading.Thread(target=self.serve, daemon=True).start()

    def write(self, kind, payload):
        os.write(self.fd, struct.pack("<I", kind) + payload)

    def serve(self):
        while True:
            event = os.read(self.fd, UHID_EVENT_SIZE)
            kind, = struct.unpack_from("<I", event)
            if kind == UHID_GET_REPORT:
                request, number = struct.unpack_from("<IB", event, 4)
                data = self.features.get(number, b"")
                self.write(UHID_GET_REPORT_REPLY,
                           struct.pack("<IHH", request, 0 if data else 5, len(data)) + data)
            elif kind == UHID_SET_REPORT:
                request, number, _, size = struct.unpack_from("<IBBH", event, 4)
                self.features[number] = event[12:12 + size]
                self.write(UHID_SET_REPORT_REPLY, struct.pack("<IH", request, 0))

    @property
    def ready(self):
        return self.features[4][1] == 3 and self.features[5][1] & 1

    def reset(self):
        """Forget earlier scrolling; only valid while no finger is down."""
        C.memset(self.gesture, 0, GESTURE_SIZE)

    def step(self, held, dx, dy):
        """One firmware frame; dx and dy are sensor counts. Returns the tip state."""
        frame = Frame()
        now = time.monotonic()
        if held == ZOOM:
            counts = self.zoom_rest - dy * ZOOM_DOUBLE
            dy = int(counts / ZOOM_COUNTS)
            self.zoom_rest = counts - dy * ZOOM_COUNTS
        else:
            dx, dy = -dx * SCALE, -dy * SCALE
        if not self.lib.vtp_gesture_step(self.gesture, C.byref(self.config),
                                         int(now * 1000) & 0xFFFFFFFF, held, dx, dy, C.byref(frame)):
            return None
        report = b"\x01"
        for i in range(5):
            if i < frame.count:
                report += struct.pack("<BHH", 1 | frame.tip << 1 | i << 2, frame.x[i], frame.y[i])
            else:
                report += bytes(5)
        report += struct.pack("<HBB", int(now * 10000) & 0xFFFF, frame.count, 0)
        self.write(UHID_INPUT2, struct.pack("<H", len(report)) + report)
        if frame.tip and not self.touching:
            self.touched_at = now
        elif self.touching and not frame.tip:
            self.contacts.append((frame.count, now - self.touched_at))
        self.touching = bool(frame.tip)
        return self.touching

    def close(self):
        self.write(UHID_DESTROY, b"")


def find_event_node(wanted):
    for _ in range(100):
        for path in glob.glob("/sys/class/input/event*/device/name"):
            name = Path(path).read_text().strip()
            if name in (wanted, wanted + " Touchpad"):
                node = "/dev/input/" + path.split("/")[4]
                if os.access(node, os.R_OK):
                    time.sleep(0.5)  # let udev finish tagging the device
                    return node
        time.sleep(0.05)
    sys.exit("The kernel created no readable touchpad event node")


class Libinput:
    OPEN = C.CFUNCTYPE(C.c_int, C.c_char_p, C.c_int, C.c_void_p)
    CLOSE = C.CFUNCTYPE(None, C.c_int, C.c_void_p)

    def __init__(self, node, grab):
        lib = self.lib = C.CDLL("libinput.so.10")
        for name in ("path_create_context", "path_add_device", "get_event",
                     "event_get_pointer_event", "event_get_gesture_event"):
            getattr(lib, "libinput_" + name).restype = C.c_void_p
        lib.libinput_event_pointer_get_scroll_value.restype = C.c_double
        lib.libinput_event_gesture_get_scale.restype = C.c_double
        lib.libinput_event_gesture_get_dx.restype = C.c_double
        lib.libinput_event_gesture_get_dy.restype = C.c_double

        def open_node(path, flags, _):
            fd = os.open(path, flags)
            if grab:
                fcntl.ioctl(fd, EVIOCGRAB, 1)
            return fd

        self.callbacks = (self.OPEN(open_node), self.CLOSE(lambda fd, _: os.close(fd)))
        self.interface = (C.c_void_p * 2)(*(C.cast(f, C.c_void_p) for f in self.callbacks))
        self.context = C.c_void_p(lib.libinput_path_create_context(self.interface, None))
        device = lib.libinput_path_add_device(self.context, node.encode())
        if not device:
            sys.exit(f"libinput rejected {node}")
        device = C.c_void_p(device)
        self.is_touchpad = lib.libinput_device_config_tap_get_finger_count(device) >= 2
        lib.libinput_device_config_tap_set_enabled(device, 1)
        # The firmware moves the fingers for "natural" scrolling, the usual touchpad setting.
        lib.libinput_device_config_scroll_set_natural_scroll_enabled(device, 1)
        self.fd = lib.libinput_get_fd(self.context)
        self.read()

    def read(self):
        """Returns (type, horizontal, vertical) for the events since the last call.

        For a pinch, horizontal is the scale since its begin. For the begin of a swipe,
        it is the number of fingers.
        """
        lib, events = self.lib, []
        if select.select([self.fd], [], [], 0)[0]:
            lib.libinput_dispatch(self.context)
        while event := lib.libinput_get_event(self.context):
            event = C.c_void_p(event)
            kind = lib.libinput_event_get_type(event)
            x = y = 0.0
            if kind == SCROLL_FINGER:
                pointer = C.c_void_p(lib.libinput_event_get_pointer_event(event))
                value = lib.libinput_event_pointer_get_scroll_value
                if lib.libinput_event_pointer_has_axis(pointer, 1):
                    x = value(pointer, 1)
                if lib.libinput_event_pointer_has_axis(pointer, 0):
                    y = value(pointer, 0)
            elif kind in (PINCH_BEGIN, PINCH_UPDATE, PINCH_END):
                gesture = C.c_void_p(lib.libinput_event_get_gesture_event(event))
                x = lib.libinput_event_gesture_get_scale(gesture)
            elif kind in (SWIPE_BEGIN, SWIPE_UPDATE):
                gesture = C.c_void_p(lib.libinput_event_get_gesture_event(event))
                if kind == SWIPE_BEGIN:
                    x = lib.libinput_event_gesture_get_finger_count(gesture)
                else:
                    x = lib.libinput_event_gesture_get_dx(gesture)
                    y = lib.libinput_event_gesture_get_dy(gesture)
            events.append((kind, x, y))
            lib.libinput_event_destroy(event)
        return events


def play(pad, libinput, moves):
    """Runs (frames, held, dx, dy) steps in real time and sums up libinput's view."""
    result = {"events": {}, "x": 0.0, "y": 0.0, "stops": 0, "lifts": 0, "gap": 0.0,
              "zoom": 1.0, "slack": None, "swipes": [], "contacts": pad.contacts}
    pad.contacts.clear()
    counts = 0
    last_scroll = None
    due = time.monotonic()
    for frames, held, dx, dy in moves:
        for _ in range(frames):
            due += FRAME
            time.sleep(max(0, due - time.monotonic()))
            counts += abs(dy)
            result["lifts"] += pad.step(held, dx, dy) is False
            time.sleep(0.001)
            for kind, x, y in libinput.read():
                name = EVENT_NAMES.get(kind, str(kind))
                result["events"][name] = result["events"].get(name, 0) + 1
                if kind == PINCH_BEGIN and result["slack"] is None:
                    result["slack"] = counts
                if kind == SWIPE_BEGIN:
                    result["swipes"].append([x, 0.0, 0.0])
                if kind == SWIPE_UPDATE:
                    result["swipes"][-1][1] += x
                    result["swipes"][-1][2] += y
                if kind == PINCH_END:
                    result["zoom"] *= x
                if kind == SCROLL_FINGER:
                    result["x"] += x
                    result["y"] += y
                    if x == 0 and y == 0:
                        result["stops"] += 1
                    else:
                        now = time.monotonic()
                        if last_scroll and held and (dx or dy):
                            result["gap"] = max(result["gap"], now - last_scroll)
                        last_scroll = now
    return result


REST = (60, NONE, 0, 0)
# As recorded: the ball stops about 0.2 s after its top speed.
FLICK = [(1, SCROLL, 0, n) for n in (4, 15, 30, 45, 50, 50, 50, 50, 45, 40, 35, 30, 25, 20, 15,
                                   12, 9, 6, 4, 2, 1)]


def flick(mode, sign_x, sign_y):
    return [(1, mode, n * sign_x, n * sign_y) for _, _, _, n in FLICK]


def swiped(result, *expected):
    """expected: (fingers, x, y) for each swipe, with the signs of the finger motion."""
    def matches(swipe, fingers, x, y):
        along, across = (swipe[1] * x, swipe[2]) if x else (swipe[2] * y, swipe[1])
        return swipe[0] == fingers and along > 100 and abs(across) < along / 10
    return (len(result["swipes"]) == len(expected) == result["lifts"] and
            all(matches(s, *e) for s, e in zip(result["swipes"], expected)))


def tapped(result, fingers):
    return ([n for n, _ in result["contacts"]] == [fingers] and
            0.045 < result["contacts"][0][1] < 0.075 and not result["swipes"])


# name, moves, check
SCENARIOS = [
    ("key without motion", [(60, SCROLL, 0, 0)], lambda r: not r["events"]),
    ("ball down", [(25, SCROLL, 0, 10)], lambda r: r["y"] > 0 and r["stops"] >= 1),
    ("ball up", [(25, SCROLL, 0, -10)], lambda r: r["y"] < 0 and r["stops"] >= 1),
    ("ball right", [(25, SCROLL, 10, 0)], lambda r: r["x"] > 0 and r["stops"] >= 1),
    ("long scroll over the edge", [(500, SCROLL, 0, 20)], lambda r: r["y"] > 0 and r["lifts"] > 2),
    ("short touch", [(1, SCROLL, 0, 5)], lambda r: r["lifts"] == 1),
    ("press again to stop inertia", [(25, SCROLL, 0, 10), (20, NONE, 0, 0), (2, SCROLL, 0, 0)],
     lambda r: r["lifts"] == 2),
    ("push with the key held", FLICK + [(5, SCROLL, 0, 0), (1, SCROLL, 0, 1)] * 10,
     lambda r: r["lifts"] == 1 and r["stops"] == 1),
    ("inertia ends in time", FLICK + [(180, SCROLL, 0, 0)], lambda r: r["lifts"] == 2),
    ("stop the inertia with the ball", FLICK + [(40, SCROLL, 0, 0), (15, SCROLL, 0, 5)],
     lambda r: r["lifts"] == 2),
    ("zoom key without motion", [(60, ZOOM, 0, 0)], lambda r: not r["events"]),
    ("zoom, ball up", [(100, ZOOM, 0, -10)], lambda r: 1.2 < r["zoom"] < 1.8),
    ("zoom, ball down", [(100, ZOOM, 0, 10)], lambda r: 1 / 1.8 < r["zoom"] < 1 / 1.2),
    ("zoom in slowly", [(150, ZOOM, 0, -3)], lambda r: 1.1 < r["zoom"] < 1.3),
    ("zoom out slowly", [(150, ZOOM, 0, 3)], lambda r: 1 / 1.3 < r["zoom"] < 1 / 1.1),
    ("zoom in very slowly", [(200, ZOOM, 0, -1)], lambda r: 1.02 < r["zoom"] < 1.13),
    ("zoom out very slowly", [(200, ZOOM, 0, 1)], lambda r: 1 / 1.13 < r["zoom"] < 1 / 1.02),
    ("zoom, ball sideways", [(50, ZOOM, 10, 0)], lambda r: not r["events"]),
    ("short zoom", [(1, ZOOM, 0, -20)], lambda r: r["lifts"] == 1 and "pinch begin" not in r["events"]),
    ("zoom in over the edge", [(500, ZOOM, 0, -20)], lambda r: r["zoom"] > 50 and r["lifts"] >= 3),
    ("zoom out over the edge", [(500, ZOOM, 0, 20)], lambda r: r["zoom"] < 1 / 50 and r["lifts"] >= 3),
    ("zoom in and back", [(75, ZOOM, 0, -20), (75, ZOOM, 0, 20)], lambda r: 0.7 < r["zoom"] < 1.3),
    ("scroll, then zoom", FLICK + [(3, NONE, 0, 0), (60, ZOOM, 0, -20)],
     lambda r: r["stops"] == 1 and r["zoom"] > 1.3),
]
for n, mode in ((3, SWIPE3), (4, SWIPE4)):
    SCENARIOS += [
        # The fingers move against the ball, as for scrolling.
        (f"{n} fingers, ball down", flick(mode, 0, 1), lambda r, n=n: swiped(r, (n, 0, -1))),
        (f"{n} fingers, ball up", flick(mode, 0, -1), lambda r, n=n: swiped(r, (n, 0, 1))),
        (f"{n} fingers, ball right", flick(mode, 1, 0), lambda r, n=n: swiped(r, (n, -1, 0))),
        (f"{n} fingers, ball left", flick(mode, -1, 0), lambda r, n=n: swiped(r, (n, 1, 0))),
        (f"{n} fingers, slowly", [(120, mode, 4, 0)], lambda r, n=n: swiped(r, (n, -1, 0))),
        (f"{n} fingers, two pushes with the key held",
         flick(mode, 1, 0) + [(60, mode, 0, 0)] + flick(mode, -1, 0) + [(60, mode, 0, 0)],
         lambda r, n=n: swiped(r, (n, -1, 0), (n, 1, 0))),
        (f"{n} fingers, tap", [(10, mode, 0, 0)], lambda r, n=n: tapped(r, n)),
        (f"{n} fingers, tap after a scroll", FLICK + [(3, NONE, 0, 0), (10, mode, 0, 0)],
         lambda r, n=n: [c for c, _ in r["contacts"]] == [2, n] and r["contacts"][1][1] < 0.075),
        (f"{n} fingers, key without motion", [(60, mode, 0, 0)], lambda r: not r["events"]),
    ]


def build():
    """Returns the report descriptor and the gesture library."""
    text = subprocess.run([ROOT / "tests/run.sh", "descriptor"], check=True,
                          capture_output=True, text=True).stdout
    return bytes.fromhex(text), build_gesture()


def run_scenarios(index, scenarios, descriptor, lib, visible=False):
    """Plays the scenarios on a device of its own. Exits with 1 if one fails."""
    name = f"{NAME} {os.getpid()}-{index}"
    pad = Touchpad(name, descriptor, lib)
    failed = False
    try:
        node = find_event_node(name)
        libinput = Libinput(node, grab=not visible)
        for _ in range(100):
            if pad.ready:
                break
            time.sleep(0.02)
        print(f"{node}: touchpad={libinput.is_touchpad} input mode={pad.features[4][1]}")
        if not (libinput.is_touchpad and pad.ready):
            sys.exit("Linux did not enable the touchpad mode")
        if visible:
            print("Put the pointer over a long page; starting in 3 s", flush=True)
            time.sleep(3)
        for name, moves, check in scenarios:
            while pad.touching:  # the end of the previous scenario
                play(pad, libinput, [(1, NONE, 0, 0)])
            pad.reset()
            zooming = any(held == ZOOM for _, held, _, _ in moves)
            scrolling = any(held == SCROLL for _, held, _, _ in moves)
            r = play(pad, libinput, moves + [REST])
            swiping = any(held in (SWIPE3, SWIPE4) for _, held, _, _ in moves)
            unwanted = {"wheel", "motion"}
            # libinput turns a three-finger tap into a middle click.
            unwanted |= set() if "tap" in name else {"button"}
            unwanted |= set() if swiping else {"swipe begin"}
            unwanted |= set() if scrolling else {"scroll"}
            unwanted |= set() if zooming else {"pinch begin"}
            ok = check(r) and not unwanted & r["events"].keys()
            failed |= not ok
            print(f"{'ok  ' if ok else 'FAIL'} {name}: scroll=({r['x']:.0f}, {r['y']:.0f}) "
                  f"zoom={r['zoom']:.3f} after {r['slack']} counts "
                  f"swipes={[[round(v) for v in s] for s in r['swipes']]} "
                  f"lifts={r['lifts']} longest gap={r['gap'] * 1000:.0f} ms events={r['events']}",
                  flush=True)
    finally:
        pad.close()
    sys.exit(failed)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--visible", action="store_true",
                        help="let the desktop see the events; scrolls and zooms what is under the "
                             "pointer. Runs one scenario at a time.")
    parser.add_argument("filter", nargs="?", default="", help="run only scenarios with this text")
    args = parser.parse_args()

    if not os.access("/dev/uhid", os.R_OK | os.W_OK):
        sys.exit("No access to /dev/uhid. Allow it until the next reboot with:\n"
                 "  sudo setfacl -m u:$USER:rw /dev/uhid")
    scenarios = [s for s in SCENARIOS if args.filter in s[0]]
    built = build()
    if args.visible:
        run_scenarios(0, scenarios, *built, visible=True)
    context = multiprocessing.get_context("fork")
    workers = [context.Process(target=run_scenarios, args=(i, scenarios[i::WORKERS], *built))
               for i in range(min(WORKERS, len(scenarios)))]
    for worker in workers:
        worker.start()
    for worker in workers:
        worker.join()
    sys.exit(any(worker.exitcode for worker in workers))


if __name__ == "__main__":
    main()
