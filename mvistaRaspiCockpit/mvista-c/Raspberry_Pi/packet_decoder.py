"""Frame validation and decoding (STM32 -> host).

Validation order (matches the C implementation): magic, version, payload length, CRC32.

``decode_frame`` validates ONE 256-byte frame (unchanged from the SPI version). ``StreamDecoder`` adds the
framing that SPI got for free from NSS: it accepts arbitrary byte chunks from a UART, finds the magic
sequence, validates the header incrementally, accumulates 256 bytes, checks CRC32 and recovers after
noise / partial / corrupted data. It is the Python twin of firmware App/Src/cdc_stream_parser.c: on any
rejected candidate only the FIRST byte is dropped and scanning restarts, so a genuine frame that began
inside a corrupted candidate is still found.
"""
from __future__ import annotations

from dataclasses import dataclass
from typing import Callable, List, Optional

from crc32 import crc32
from protocol import (CRC_OFFSET, FRAME_SIZE, HEADER_SIZE, HEADER_STRUCT, MAGIC, PAYLOAD_CLASSES,
                      PAYLOAD_MAX, VERSION, Header)


class FrameError(Exception):
    """Base class for rejected frames."""


class BadLengthFrame(FrameError):
    pass


class BadMagic(FrameError):
    pass


class BadVersion(FrameError):
    pass


class BadPayloadLength(FrameError):
    pass


class BadCrc(FrameError):
    pass


@dataclass
class Frame:
    header: Header
    payload: bytes

    def decode(self):
        """Return the payload as the matching dataclass, or the raw bytes for unknown/empty types."""
        cls = PAYLOAD_CLASSES.get(self.header.msg_type)
        if cls is None or self.header.payload_len == 0:
            return self.payload
        return cls.unpack(self.payload)


def decode_frame(raw: bytes) -> Frame:
    """Validate a 256-byte frame and return it. Raises a FrameError subclass on failure."""
    if len(raw) != FRAME_SIZE:
        raise BadLengthFrame(f"frame is {len(raw)} bytes, expected {FRAME_SIZE}")
    raw = bytes(raw)
    hdr = Header(*HEADER_STRUCT.unpack_from(raw, 0))
    if hdr.magic != MAGIC:
        raise BadMagic(f"magic 0x{hdr.magic:04X}")
    if hdr.version != VERSION:
        raise BadVersion(f"version {hdr.version}")
    if hdr.payload_len > PAYLOAD_MAX:
        raise BadPayloadLength(f"payload_len {hdr.payload_len}")
    rx_crc = int.from_bytes(raw[CRC_OFFSET:], "little")
    calc = crc32(raw[:CRC_OFFSET])
    if rx_crc != calc:
        raise BadCrc(f"crc 0x{rx_crc:08X} != 0x{calc:08X}")
    return Frame(hdr, raw[HEADER_SIZE:HEADER_SIZE + hdr.payload_len])


_MAGIC_B0 = MAGIC & 0xFF          # 0x44 on the wire (little endian)
_MAGIC_B1 = MAGIC >> 8            # 0x43


class StreamDecoder:
    """Incremental frame extractor for a byte stream. Not thread safe (use from one thread)."""

    def __init__(self, on_reject: Optional[Callable[[str, bytes], None]] = None) -> None:
        self._buf = bytearray()
        self._on_reject = on_reject
        self.frames_ok = 0
        self.crc_errors = 0        # complete 256-byte candidates whose CRC32 failed
        self.bad_version = 0       # magic matched, version did not
        self.bad_length = 0        # payload_len > 236
        self.noise_bytes = 0       # bytes skipped while hunting for a frame start
        self.discarded = 0         # candidates abandoned for any reason

    def reset(self) -> None:
        """Drop a partial candidate (link re-opened / reset)."""
        if self._buf:
            self.discarded += 1
        self._buf.clear()

    @property
    def pending_bytes(self) -> int:
        return len(self._buf)

    def _reject(self, kind: str) -> None:
        self.discarded += 1
        if self._on_reject is not None:
            self._on_reject(kind, bytes(self._buf[:HEADER_SIZE]))

    def feed(self, data: bytes) -> List[Frame]:
        """Add *data* (any length, any alignment); return the complete valid frames it completed."""
        buf = self._buf
        buf.extend(data)
        out: List[Frame] = []
        while buf:
            i = buf.find(_MAGIC_B0)
            if i < 0:
                self.noise_bytes += len(buf)
                buf.clear()
                break
            if i > 0:
                self.noise_bytes += i
                del buf[:i]
            n = len(buf)
            if n >= 2 and buf[1] != _MAGIC_B1:
                self.noise_bytes += 1
                del buf[:1]
                continue
            if n >= 3 and buf[2] != VERSION:
                self.bad_version += 1
                self._reject("version")
                del buf[:1]
                continue
            if n >= 8 and (buf[6] | (buf[7] << 8)) > PAYLOAD_MAX:
                self.bad_length += 1
                self._reject("length")
                del buf[:1]
                continue
            if n < FRAME_SIZE:
                break
            try:
                out.append(decode_frame(bytes(buf[:FRAME_SIZE])))
            except BadCrc:
                self.crc_errors += 1
                self._reject("crc")
                del buf[:1]                    # NOT the whole candidate: a real frame may start inside it
                continue
            self.frames_ok += 1
            del buf[:FRAME_SIZE]
        return out

    def stats(self) -> dict:
        return dict(frames_ok=self.frames_ok, crc_errors=self.crc_errors, bad_version=self.bad_version,
                    bad_length=self.bad_length, noise_bytes=self.noise_bytes, discarded=self.discarded)
