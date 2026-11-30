"""P2 assets for the fake host (docs/PLAN.md, "P2 asset spec (v1)"): procedural pixel-art packs and
thumbnails (no real pet art), the APK1 / APT1 / RLE565 encoders, the "AP" chunk framing, and strict
decoders that tools/fake_client.py uses to check what it receives. Standard library only.
"""
import itertools
import struct

MOODS = ["idle", "working", "waiting", "done", "celebrate", "sleepy", "levelup"]
W = H = 192        # pack frame
TW = TH = 64       # thumbnail
GRID = 48          # the creature is drawn on a 48x48 grid and scaled 4x (chunky pixel art)
SCALE = W // GRID
FRAME_MAX = 8192   # one binary WebSocket frame, header included
MAX_LEN = 2 * 1024 * 1024
KIND_PACK, KIND_THUMB = 1, 2

# frames per mood clip; the clip-table fps is the spec's fixed default (8, or 2 for idle and sleepy):
# devices play at settings.animationFPS, so the slider never changes the hash
CLIPS = {"idle": 4, "working": 6, "waiting": 4, "done": 5, "celebrate": 6, "sleepy": 4, "levelup": 6}


def default_fps(mood):
    return 2 if mood in ("idle", "sleepy") else 8


def fnv1a64(data, h=0xcbf29ce484222325):
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h


def hexhash(data):
    return f"{fnv1a64(data):016x}"


def device_id(real_id):
    """Pet ids on the wire: "p" + 16 hex of FNV-1a 64 of the real id (as agentpet does)."""
    return "p" + hexhash(real_id.encode())


def rgb565be(r, g, b):
    """Pixel value whose big-endian bytes are panel byte order (what knob_rgb() puts in memory)."""
    return (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3


# ---- drawing on the 48x48 grid (None = transparent) ----

class Canvas:
    def __init__(self):
        self.px = [[None] * GRID for _ in range(GRID)]

    def dot(self, x, y, c):
        if 0 <= x < GRID and 0 <= y < GRID:
            self.px[y][x] = c

    def rect(self, x, y, w, h, c):
        for j in range(y, y + h):
            for i in range(x, x + w):
                self.dot(i, j, c)

    def ellipse(self, cx, cy, rx, ry, c):
        for j in range(-ry, ry + 1):
            hw = int(rx * (1 - (j / (ry + 0.5)) ** 2) ** 0.5 + 0.5)
            for i in range(cx - hw, cx + hw + 1):
                self.dot(i, cy + j, c)

    def outline(self, c):
        """Dark 1-pixel outline around everything drawn so far."""
        edge = [(x, y) for y in range(GRID) for x in range(GRID) if self.px[y][x] is None and any(
            0 <= x + dx < GRID and 0 <= y + dy < GRID and self.px[y + dy][x + dx] is not None
            for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)))]
        for x, y in edge:
            self.px[y][x] = c

    def scaled(self):
        """192x192 rows of pixel values."""
        rows = []
        for row in self.px:
            wide = [c for c in row for _ in range(SCALE)]
            rows.extend([wide] * SCALE)
        return rows


PALETTES = [  # body, shade, belly, accent
    ((120, 216, 200), (72, 160, 152), (208, 248, 240), (248, 144, 160)),
    ((248, 152, 72), (200, 104, 40), (255, 232, 200), (96, 64, 40)),
    ((176, 144, 248), (120, 96, 200), (232, 224, 255), (255, 208, 96)),
    ((144, 216, 96), (88, 160, 56), (224, 248, 192), (248, 120, 120)),
    ((96, 176, 248), (56, 120, 200), (216, 240, 255), (255, 240, 120)),
    ((248, 120, 160), (200, 72, 112), (255, 216, 232), (120, 216, 255)),
]
INK = rgb565be(24, 24, 36)
WHITE = rgb565be(255, 255, 255)


def draw_creature(pet, mood, f, n):
    """One frame (f of n) of a creature; pet varies colours and head features, mood the animation."""
    body, shade, belly, accent = (rgb565be(*c) for c in PALETTES[pet % len(PALETTES)])
    cv = Canvas()
    cx, base = 24, 44          # centre x, feet row (bottom-aligned)
    rx, ry, dy, dx = 13, 12, 0, 0
    eyes, arms_up = "open", False
    phase = f / n
    if mood == "idle":
        ry += (0, 1, 0, -1)[f % 4]
        eyes = "closed" if f == 3 else "open"
    elif mood == "working":
        dy = -(f % 2)
    elif mood == "waiting":
        dx = (-1, 0, 1, 0)[f % 4]
    elif mood == "done":
        dy = -(0, 2, 4, 2, 0)[f % 5]
        eyes = "happy"
    elif mood == "celebrate":
        dy = -(0, 3, 6, 8, 6, 3)[f % 6]
        eyes, arms_up = "happy", True
    elif mood == "sleepy":
        ry -= 1
        rx += 1
        eyes = "closed"
    elif mood == "levelup":
        dy = -(f % 3)
        eyes = "happy" if f % 2 else "open"
        arms_up = f % 2 == 1
    cy = base - ry + dy
    cx += dx

    # head features per pet
    style = pet % 5
    if style == 0:    # pointy ears
        for k in range(5):
            cv.rect(cx - 10 + k // 2, cy - ry - 4 + k, 3, 1, shade)
            cv.rect(cx + 8 - k // 2, cy - ry - 4 + k, 3, 1, shade)
    elif style == 1:  # round ears
        cv.ellipse(cx - 9, cy - ry + 1, 4, 4, shade)
        cv.ellipse(cx + 9, cy - ry + 1, 4, 4, shade)
    elif style == 2:  # antenna
        cv.rect(cx, cy - ry - 6, 1, 6, shade)
        cv.ellipse(cx, cy - ry - 7, 2, 2, accent)
    elif style == 3:  # horns
        cv.rect(cx - 8, cy - ry - 3, 2, 4, accent)
        cv.rect(cx + 7, cy - ry - 3, 2, 4, accent)
    else:             # tuft
        for k in range(3):
            cv.rect(cx - 2 + 2 * k, cy - ry - 3 + (k % 2), 1, 3, shade)

    # arms
    if arms_up:
        cv.rect(cx - rx - 2, cy - 8, 2, 6, shade)
        cv.rect(cx + rx + 1, cy - 8, 2, 6, shade)
    elif mood == "working":
        tap = f % 2
        cv.rect(cx - rx + 1, cy + 4 + tap, 4, 2, shade)
        cv.rect(cx + rx - 4, cy + 5 - tap, 4, 2, shade)
    # body, belly, feet
    cv.ellipse(cx, cy, rx, ry, body)
    cv.ellipse(cx, cy + ry // 2, rx - 5, ry // 2, belly)
    cv.rect(cx - 8, base - 1 + dy, 5, 2, shade)
    cv.rect(cx + 4, base - 1 + dy, 5, 2, shade)

    # eyes
    ey = cy - 3
    look = 0
    if mood == "working":
        look = (-1, 0, 1, 1, 0, -1)[f % 6]
    for s in (-1, 1):
        ex = cx + s * 5
        if eyes == "closed":
            cv.rect(ex - 1, ey, 3, 1, INK)
        elif eyes == "happy":
            cv.dot(ex - 1, ey, INK)
            cv.dot(ex, ey - 1, INK)
            cv.dot(ex + 1, ey, INK)
        else:
            cv.rect(ex - 1, ey - 1, 3, 3, WHITE)
            cv.rect(ex + look, ey, 1, 2, INK)
    # cheeks and mouth
    cv.dot(cx - 8, ey + 3, accent)
    cv.dot(cx + 8, ey + 3, accent)
    if mood in ("sleepy", "waiting"):
        cv.dot(cx, ey + 4, INK)
    else:
        cv.rect(cx - 1, ey + 4, 3, 1, INK)
    cv.outline(INK)

    # mood extras (no outline)
    if mood == "waiting" and f % 2 == 0:   # "?"
        q = ["111", "001", "010", "000", "010"]
        for j, row in enumerate(q):
            for i, b in enumerate(row):
                if b == "1":
                    cv.dot(cx + 12 + i, cy - ry - 8 + j, rgb565be(248, 192, 64))
    elif mood == "sleepy":                 # rising Z
        zy = cy - ry - 2 - f * 2
        for i in range(3):
            cv.dot(cx + 10 + i, zy, WHITE)
            cv.dot(cx + 12 - i, zy + i, WHITE)
            cv.dot(cx + 10 + i, zy + 2, WHITE)
    elif mood == "celebrate":              # confetti
        cols = [rgb565be(255, 96, 96), rgb565be(96, 200, 255), rgb565be(255, 224, 96), rgb565be(160, 255, 128)]
        for k in range(8):
            x = (k * 13 + f * 5) % 44 + 2
            y = (k * 7 + f * 4) % 20 + 2
            cv.rect(x, y, 2, 2, cols[k % 4])
    elif mood == "levelup":                # sparkles
        star = rgb565be(255, 224, 96)
        for k, (sx, sy) in enumerate(((6, 10), (40, 8), (8, 28), (41, 26))):
            if (k + f) % 2 == 0:
                cv.dot(sx, sy, star)
                for d in (1, 2):
                    for ox, oy in ((d, 0), (-d, 0), (0, d), (0, -d)):
                        cv.dot(sx + ox, sy + oy, star)
    elif mood == "done" and f >= 2:        # check mark
        green = rgb565be(96, 216, 128)
        for i, (x, y) in enumerate(((0, 2), (1, 3), (2, 2), (3, 1), (4, 0))):
            cv.rect(cx + 12 + x, cy - ry - 6 + y, 1, 2, green)
    return cv


# ---- encoders ----

def rle_encode(rows):
    """RLE565 of a list of rows of pixel values (None = transparent). Runs cross rows."""
    out = bytearray()
    flat = itertools.chain.from_iterable(rows)
    for transparent, grp in itertools.groupby(flat, key=lambda p: p is None):
        px = list(grp)
        for i in range(0, len(px), 0x7FFF):
            part = px[i:i + 0x7FFF]
            if transparent:
                out += struct.pack("<H", 0x8000 | len(part))
            else:
                out += struct.pack("<H", len(part)) + struct.pack(f">{len(part)}H", *part)
    return bytes(out)


def encode_pack(frames_by_mood):
    """frames_by_mood: {mood: (fps, [rle frame bytes])} -> APK1 blob."""
    frames, clips = [], []
    for m in MOODS:
        fps, fr = frames_by_mood[m]
        clips.append(struct.pack("<BBBB", fps, len(frames), len(fr), 0))
        frames.extend(fr)
    head = struct.pack("<4sHHBBH", b"APK1", W, H, len(MOODS), 0, len(frames)) + b"".join(clips)
    off = len(head) + 8 * len(frames)
    table = bytearray()
    for fr in frames:
        table += struct.pack("<II", off, len(fr))
        off += len(fr)
    return head + bytes(table) + b"".join(frames)


def encode_thumb(rows192):
    """APT1 of the first idle frame, nearest-neighbour 192 -> 64 (every third pixel)."""
    small = [row[1::3] for row in rows192[1::3]]
    return struct.pack("<4sHH", b"APT1", TW, TH) + rle_encode(small)


def make_pet_assets(pet_index):
    """(pack blob, thumbnail blob) for the pet_index-th fake pet."""
    by_mood, first = {}, None
    for m in MOODS:
        n, fps = CLIPS[m], default_fps(m)
        fr = []
        for f in range(n):
            rows = draw_creature(pet_index, m, f, n).scaled()
            if first is None:
                first = rows
            fr.append(rle_encode(rows))
        by_mood[m] = (fps, fr)
    pack = encode_pack(by_mood)
    assert len(pack) <= MAX_LEN, "pack over the 2 MiB limit"
    return pack, encode_thumb(first)


def chunk_frames(kind, blob, hash_hex, dev_id):
    """Binary WebSocket frames for one asset, each <= FRAME_MAX bytes including the header."""
    idb = dev_id.encode()
    assert len(idb) <= 23 and len(hash_hex) == 16
    room = FRAME_MAX - 29 - len(idb)
    for off in range(0, len(blob), room):
        part = blob[off:off + room]
        yield (b"AP" + struct.pack("<BBII", 1, kind, len(blob), off) + hash_hex.encode()
               + bytes([len(idb)]) + idb + part)


# ---- strict decoders (for the client check) ----

class Bad(ValueError):
    pass


def parse_chunk(frame):
    if len(frame) > FRAME_MAX or len(frame) < 30 or frame[:2] != b"AP" or frame[2] != 1 or frame[3] not in (1, 2):
        raise Bad("chunk header")
    total, off = struct.unpack_from("<II", frame, 4)
    h = frame[12:28].decode("ascii")
    n = frame[28]
    if not 1 <= n <= 23 or 29 + n >= len(frame) or any(c not in "0123456789abcdef" for c in h):
        raise Bad("chunk id/hash")
    payload = frame[29 + n:]
    if not 1 <= total <= MAX_LEN or off + len(payload) > total:
        raise Bad("chunk bounds")
    return {"kind": frame[3], "total": total, "offset": off, "hash": h,
            "id": frame[29:29 + n].decode("ascii"), "payload": payload}


def rle_check(data, w, h):
    """Decode fully: runs >= 1, summing to exactly w*h, no data past the end. Returns opaque pixel count."""
    p = i = opaque = 0
    while p < w * h:
        if len(data) - i < 2:
            raise Bad("truncated run header")
        hdr, = struct.unpack_from("<H", data, i)
        i += 2
        n = hdr & 0x7FFF
        if n == 0 or n > w * h - p:
            raise Bad("bad run length")
        if not hdr & 0x8000:
            if len(data) - i < 2 * n:
                raise Bad("literal past the end")
            i += 2 * n
            opaque += n
        p += n
    if i != len(data):
        raise Bad("bytes after the last run")
    return opaque


def check_pack(blob):
    if len(blob) < 12 or blob[:4] != b"APK1":
        raise Bad("pack magic")
    w, h, nclips, _, nframes = struct.unpack_from("<HHBBH", blob, 4)
    if (w, h, nclips) != (W, H, 7) or not 1 <= nframes <= 64:
        raise Bad("pack header")
    end = 12 + 28 + 8 * nframes
    if end > len(blob):
        raise Bad("pack tables")
    for k in range(7):
        fps, first, count, _ = blob[12 + 4 * k:16 + 4 * k]
        if not 1 <= fps <= 30 or count < 1 or first + count > nframes:
            raise Bad(f"clip {k}")
    opaque = 0
    for i in range(nframes):
        off, ln = struct.unpack_from("<II", blob, 40 + 8 * i)
        if off < end or off + ln > len(blob):
            raise Bad(f"frame {i} bounds")
        opaque += rle_check(blob[off:off + ln], W, H)
    return nframes, opaque


def check_thumb(blob):
    if len(blob) < 8 or blob[:4] != b"APT1" or struct.unpack_from("<HH", blob, 4) != (TW, TH):
        raise Bad("thumb header")
    return rle_check(blob[8:], TW, TH)
