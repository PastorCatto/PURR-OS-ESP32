"""The messages between PURR Studio (in its virtual machine) and the host helper (Studio/SPEC.md)."""
import ctypes
import json
import struct
import threading

PORT = 47810                    # TCP for the session, UDP for pairing; this computer only
MAGIC = b"PRS1"                 # a secure stream starts as the remote display's does (RemoteDisplay/SPEC.md)
VERSION = 1

HELLO, WELCOME, REQUEST, REPLY, OUTPUT, DONE, PING, PONG = range(1, 9)
MORE = 1                        # flags: the message goes on in the next record
CHUNK = 3000                    # payload bytes in one record (the link seals at most 4096 at once)
MAX_RECORD = 4200
MAX_FROM_STUDIO = 16 * 1024     # one whole message
MAX_FROM_HELPER = 256 * 1024


class ProtocolError(Exception):
    pass


def recv_exact(sock, n):
    out = bytearray()
    while len(out) < n:
        part = sock.recv(n - len(out))
        if not part:
            raise ConnectionError("the connection closed")
        out += part
    return bytes(out)


class Channel:
    """Whole JSON messages over one sealed stream: records of [u16 length][sealed: type, flags, seq, length, payload]."""

    def __init__(self, link, sock, handle, limit):
        self.link, self.sock, self.handle, self.limit = link, sock, handle, limit
        self.seq = 0
        self.wlock = threading.Lock()

    def send(self, typ, obj=None):
        data = b"" if obj is None else json.dumps(obj, separators=(",", ":")).encode()
        with self.wlock:
            for at in range(0, max(len(data), 1), CHUNK):
                part = data[at:at + CHUNK]
                msg = struct.pack("<BBHI", typ, MORE if at + CHUNK < len(data) else 0, self.seq & 0xFFFF, len(part)) + part
                self.seq += 1
                out = ctypes.create_string_buffer(len(msg) + 64)
                with self.link.lock:
                    n = self.link.lib.pxs_stream_seal(self.handle, 0, msg, len(msg), out, len(out))
                if n <= 0:
                    raise ProtocolError("could not seal a message")
                self.sock.sendall(struct.pack("<H", n) + out.raw[:n])

    def _record(self):
        (length,) = struct.unpack("<H", recv_exact(self.sock, 2))
        if length > MAX_RECORD:
            raise ProtocolError("a record too long")
        record = recv_exact(self.sock, length)
        ch, out = ctypes.create_string_buffer(1), ctypes.create_string_buffer(length + 16)
        with self.link.lock:
            n = self.link.lib.pxs_stream_open(self.handle, record, length, ch, out, len(out))
        if n < 8:
            raise ProtocolError("a message that did not check out")
        typ, flags, _, size = struct.unpack("<BBHI", out.raw[:8])
        if size != n - 8:
            raise ProtocolError("a message of the wrong length")
        return typ, flags, out.raw[8:n]

    def recv(self):
        """(type, object). Raises ProtocolError for anything that does not check out, ConnectionError when the other end is gone."""
        typ, flags, part = self._record()
        data = bytearray(part)
        while flags & MORE:
            more, flags, part = self._record()
            data += part
            if more != typ or not part:
                raise ProtocolError("a message broken into pieces wrongly")
            if len(data) > self.limit:
                raise ProtocolError("a message too long")
        if len(data) > self.limit:
            raise ProtocolError("a message too long")
        if not data:
            return typ, {}
        try:
            obj = json.loads(data.decode("utf-8"))
        except (UnicodeDecodeError, ValueError, RecursionError):
            raise ProtocolError("not a message") from None
        if not isinstance(obj, dict):
            raise ProtocolError("not a message")
        return typ, obj
