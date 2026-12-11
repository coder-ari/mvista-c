"""CRC-32/ISO-HDLC (a.k.a. CRC-32, zlib/PNG/Ethernet).

poly 0x04C11DB7 (reflected 0xEDB88320), init 0xFFFFFFFF, refin/refout true,
xorout 0xFFFFFFFF, check("123456789") = 0xCBF43926.

Independent table-driven implementation (does not call zlib) so the test-suite can
cross-check it against zlib and against the C implementation on the STM32.
"""

_POLY_REFLECTED = 0xEDB88320


def _make_table():
    table = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ _POLY_REFLECTED if c & 1 else c >> 1
        table.append(c)
    return tuple(table)


_TABLE = _make_table()


def crc32(data: bytes, crc: int = 0) -> int:
    """Return the CRC-32/ISO-HDLC of *data*. Pass a previous result as *crc* to continue."""
    c = crc ^ 0xFFFFFFFF
    for b in data:
        c = _TABLE[(c ^ b) & 0xFF] ^ (c >> 8)
    return c ^ 0xFFFFFFFF
