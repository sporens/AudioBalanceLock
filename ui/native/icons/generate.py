"""Build the tray resources with Python's standard library."""
from math import hypot
from pathlib import Path
from struct import pack

COLORS = {"idle": (255, 255, 255), "active": (255, 48, 56), "unknown": (183, 189, 199)}
INK = (16, 18, 23)
WHITE = (255, 255, 255)
SIZES = (16, 20, 24, 28, 32, 40, 48, 64)


def speaker(x, y):
    # Speaker cone and two sound waves above a centered balance slider.
    cone = max(1.5 - x, x - 8, abs(y - 5) - max(2, x - 3.5))
    waves = min(abs(hypot(x - 8, y - 5) - r) for r in (3, 5.75))
    waves = max(waves - 0.7, abs(y - 5) - (x - 8))
    thumb = hypot(x - 8, y - 13)
    track = hypot(x - max(1, min(15, x)), y - 13)
    if thumb <= 2.3:
        return (91, 214, 255)
    if thumb < 2.95:
        return INK
    distance = min(cone, waves, track - 0.75)
    if distance <= 0:
        return WHITE
    return INK if distance <= 0.55 else None


def sample(x, y, color, muted):
    if color is None:
        return speaker(x, y)
    if muted:
        t = max(2, min(14, (x + y) / 2))
        slash = hypot(x - t, y - t)
        if slash < 1.05:
            return WHITE
        if slash < 2.05:
            return INK

    # Windows uses the full 16-pixel height, a thin U-shaped support and
    # a short vertical stem without a horizontal foot.
    x = abs(x - 8)
    capsule = hypot(x, y - max(3, min(8, y))) - 2.5
    if color == COLORS["idle"]:
        capsule = abs(capsule)
    if y >= 8.5:
        support = abs(hypot(x, y - 8.5) - 5)
    else:
        support = hypot(x - 5, max(0, 7.5 - y))
    stem = hypot(x, y - max(13.5, min(15.5, y)))
    distance = min(capsule, min(support, stem) - 0.08)
    if distance <= 0.5:
        return color
    # Keep the white idle outline legible on a light taskbar.
    return INK if distance <= 1.0 else None


def pixel(x, y, size, color, muted):
    # Supersample edges and store straight alpha for the icon bitmap.
    points = [sample((4*x+i+0.5)*4/size, (4*y+j+0.5)*4/size, color, muted)
              for i in range(4) for j in range(4)]
    visible = [p for p in points if p]
    if not visible:
        return bytes(4)
    return bytes(round(sum(c)/len(visible)) for c in zip(*visible)) + bytes([round(len(visible)*255/16)])


def bitmap(size, color, muted):
    # Win32 icons store BGRA rows bottom-up followed by a DWORD-aligned AND mask.
    pixels = bytearray()
    stride = ((size + 31) // 32) * 4
    mask = bytearray(size * stride)
    for row in range(size):
        for x in range(size):
            r, g, b, a = pixel(x, size - row - 1, size, color, muted)
            pixels.extend((b, g, r, a))
            if not a:
                mask[row * stride + x // 8] |= 128 >> (x % 8)
    header = pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, len(pixels), 0, 0, 0, 0)
    return header + pixels + mask


def icon(color, muted):
    directory = pack("<HHH", 0, 1, len(SIZES))
    images = b""
    for size in SIZES:
        image = bitmap(size, color, muted)
        offset = 6 + 16 * len(SIZES) + len(images)
        directory += pack("<BBBBHHII", size, size, 0, 0, 1, 32, len(image), offset)
        images += image
    return directory + images


if __name__ == "__main__":
    Path(__file__).with_name("speaker.ico").write_bytes(icon(None, False))
    for name, color in COLORS.items():
        for muted in (False, True):
            suffix = "-muted" if muted else ""
            Path(__file__).with_name(f"{name}{suffix}.ico").write_bytes(icon(color, muted))
