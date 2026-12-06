"""Generate a clean 512x512 RGBA PNG icon for the PS5PinLocker websrv package."""
import os
import struct
import zlib


def write_chunk(fp, chunk_type: bytes, data: bytes) -> None:
    fp.write(struct.pack(">I", len(data)))
    fp.write(chunk_type)
    fp.write(data)
    crc = zlib.crc32(chunk_type + data) & 0xFFFFFFFF
    fp.write(struct.pack(">I", crc))


def main() -> None:
    w, h = 512, 512
    out_path = os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
        "websrv_pkg", "PS5PinLocker", "sce_sys", "icon0.png"
    )
    os.makedirs(os.path.dirname(out_path), exist_ok=True)

    rows = bytearray()
    cx, cy = w // 2, h // 2

    for y in range(h):
        rows.append(0)  # filter type 0
        for x in range(w):
            # Dark blue gradient background
            r = 10
            g = 22 + (y * 28) // h
            b = 48 + (y * 65) // h

            # Outer border
            if x < 12 or x >= w - 12 or y < 12 or y >= h - 12:
                r, g, b = 0, 112, 209

            # Padlock shackle (arc centered at cx, 190)
            dx = x - cx
            dy = y - 195
            dist2 = dx * dx + dy * dy
            if y <= 205 and 62 * 62 <= dist2 <= 88 * 88:
                r, g, b = 226, 232, 240
            elif 205 <= y <= 235 and (62 <= abs(dx) <= 88):
                r, g, b = 226, 232, 240

            # Padlock body (rounded-ish box)
            if cx - 108 <= x <= cx + 108 and 230 <= y <= 395:
                r, g, b = 0, 112, 209
                if cx - 98 <= x <= cx + 98 and 240 <= y <= 385:
                    r, g, b = 15, 42, 84
                # Keyhole
                kdx, kdy = x - cx, y - 295
                if kdx * kdx + kdy * kdy <= 22 * 22:
                    r, g, b = 56, 189, 248
                if abs(kdx) <= 10 and 295 <= y <= 345:
                    r, g, b = 56, 189, 248

            rows.extend((r, g, b, 255))

    compressed = zlib.compress(bytes(rows), level=6)
    with open(out_path, "wb") as fp:
        fp.write(b"\x89PNG\r\n\x1a\n")
        write_chunk(fp, b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
        write_chunk(fp, b"IDAT", compressed)
        write_chunk(fp, b"IEND", b"")

    print(f"Generated {out_path} ({os.path.getsize(out_path)} bytes)")


if __name__ == "__main__":
    main()
