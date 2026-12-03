"""Small standard-keymap client for isolated Wayland interoperability tests."""

import array
import os
import socket
import struct
import time
from pathlib import Path

from gui_smoke import require


class PhysicalKeyboard:
    """Independent Wayland virtual keyboard using ordinary evdev keycodes.

    wtype assigns transient compact keymaps. IBus caches its first grabbed map,
    so interoperability checks need one stable US map with ordinary keycodes.
    It connects only to the scenario's private compositor socket.
    """

    def __init__(self, env):
        self.socket = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.socket.settimeout(5)
        self.socket.connect(str(Path(env["XDG_RUNTIME_DIR"]) / env["WAYLAND_DISPLAY"]))
        self.buffer = b""
        self.next_id = 7
        self.send(1, 1, struct.pack("=I", 2))  # wl_display.get_registry
        self.send(1, 0, struct.pack("=I", 3))  # wl_display.sync
        globals_ = {}
        while True:
            obj, opcode, body = self.event()
            if obj == 2 and opcode == 0:
                name, length = struct.unpack_from("=II", body)
                interface = body[8 : 8 + length - 1].decode()
                version = struct.unpack_from("=I", body, 8 + ((length + 3) & ~3))[0]
                globals_[interface] = (name, version)
            if obj == 3:
                break
        for interface, object_id in (
            ("wl_seat", 4),
            ("zwp_virtual_keyboard_manager_v1", 5),
        ):
            name, version = globals_[interface]
            encoded = interface.encode() + b"\0"
            encoded += b"\0" * (-len(encoded) % 4)
            self.send(
                2,
                0,
                struct.pack("=II", name, len(interface) + 1)
                + encoded
                + struct.pack("=II", min(version, 1), object_id),
            )
        self.send(5, 0, struct.pack("=II", 4, 6))
        self.keymap = (
            b'xkb_keymap { xkb_keycodes { include "evdev+aliases(qwerty)" }; '
            b'xkb_types { include "complete" }; xkb_compatibility { include "complete" }; '
            b'xkb_symbols { include "pc+us+inet(evdev)" }; };\0'
        )
        self.upload()

    def send(self, obj, opcode, body=b"", fd=None):
        message = struct.pack("=II", obj, ((len(body) + 8) << 16) | opcode) + body
        if fd is None:
            self.socket.sendall(message)
        else:
            sent = self.socket.sendmsg(
                [message],
                [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array("i", [fd]))],
            )
            require(sent == len(message), "Short Wayland keymap send")

    def event(self):
        while (
            len(self.buffer) < 8
            or len(self.buffer) < struct.unpack_from("=I", self.buffer, 4)[0] >> 16
        ):
            part = self.socket.recv(65536)
            require(bool(part), "Private keyboard compositor disconnected")
            self.buffer += part
        obj, header = struct.unpack_from("=II", self.buffer)
        size, opcode = header >> 16, header & 0xFFFF
        body, self.buffer = self.buffer[8:size], self.buffer[size:]
        if obj == 1 and opcode == 0:
            raise RuntimeError("Private keyboard Wayland protocol error: " + repr(body))
        return obj, opcode, body

    def sync(self):
        callback = self.next_id
        self.next_id += 1
        self.send(1, 0, struct.pack("=I", callback))
        while self.event()[0] != callback:
            pass

    def upload(self):
        fd = os.memfd_create("notaker-ime-keymap", os.MFD_CLOEXEC)
        try:
            os.write(fd, self.keymap)
            self.send(6, 0, struct.pack("=II", 1, len(self.keymap)), fd)
        finally:
            os.close(fd)
        self.send(6, 2, struct.pack("=IIII", 0, 0, 0, 0))
        self.sync()

    def type(self, text):
        self.upload()
        keys = dict(zip("qwertyuiop", range(16, 26)))
        keys.update(zip("asdfghjkl", range(30, 39)))
        keys.update(zip("zxcvbnm", range(44, 51)))
        keys[" "] = 57
        for letter in text:
            for pressed in (1, 0):
                stamp = int(time.monotonic() * 1000) & 0xFFFFFFFF
                self.send(6, 1, struct.pack("=III", stamp, keys[letter], pressed))
                self.sync()
                time.sleep(0.05)

    def press(self, code, modifiers=0):
        self.upload()
        self.send(6, 2, struct.pack("=IIII", modifiers, 0, 0, 0))
        for pressed in (1, 0):
            stamp = int(time.monotonic() * 1000) & 0xFFFFFFFF
            self.send(6, 1, struct.pack("=III", stamp, code, pressed))
            self.sync()
            time.sleep(0.05)
        self.send(6, 2, struct.pack("=IIII", 0, 0, 0, 0))
        self.sync()

    def close(self):
        self.send(6, 3)
        self.sync()
        self.socket.close()
