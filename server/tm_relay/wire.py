"""Wire formats shared with the thermostat (firmware/lib/tm_sync). tests/test_wire.py checks both sides."""
import re
import struct
import zlib

PIECE = 1024
NAME = re.compile(r"(\d{4}-\d{2}-\d{2}|ev-\d{4}-\d{2}-\d{2}|nt-\d{1,10}|ev-nt-\d{1,10}|events|events-old|notime)\.csv")
CARD = re.compile(r"[0-9a-f]{8}")


def name_ok(name):
    return NAME.fullmatch(name) is not None


def parse_piece(b):
    """(card, name, offset, data) or None if the message is damaged or not a piece."""
    if len(b) < 17 or b[:3] != b"TL\x01":
        return None
    n = b[3]
    card, off, crc = struct.unpack_from("<III", b, 4)
    if len(b) < 16 + n or len(b) > 16 + n + PIECE:
        return None
    try:
        name = b[16:16 + n].decode("ascii")
    except UnicodeDecodeError:
        return None
    data = b[16 + n:]
    if not data or not name_ok(name) or zlib.crc32(data) != crc:
        return None
    return "%08x" % card, name, off, data


def want_list():
    return b"L"


def want_file(card, name, offset, count):
    return ("W;%s;%s;%d;%d" % (card, name, offset, count)).encode()


def parse_list(b):
    """(card, page, last, {name: size}) or None."""
    try:
        head, _, rest = b.decode("ascii").partition("\n")
        card, page, last = head.split(";")
        if not CARD.fullmatch(card):
            return None
        files = {}
        for line in rest.splitlines():
            name, size = line.split(";")
            if name_ok(name):
                files[name] = int(size)
        return card, int(page), last == "1", files
    except ValueError:
        return None


def command(seq, issued, expires, kind, value):
    v = "" if value is None else "%g" % value if kind != "return" else "%d" % value
    return ("%d;%d;%d;%s;%s" % (seq, issued, expires, kind, v)).encode()


def parse_ack(b):
    try:
        seq, verdict = b.decode("ascii").split(";")
        return int(seq), verdict
    except ValueError:
        return None
