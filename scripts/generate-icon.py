#!/usr/bin/env python3
"""Generates a classic BeOS/Haiku-style HVIF vector icon for Remote Desktop.

Design:
- Classic BeOS/Haiku 3D beveled monitor in subtle 3/4 perspective with dark crisp
  outlines, silver-cream metallic chassis, and sturdy pedestal stand.
- Haiku sky-blue desktop screen featuring an iconic BeOS/Haiku yellow-tabbed
  application window and glossy diagonal screen reflection.
- Glossy emerald-teal circular remote-connection badge at bottom-right with
  crisp white broadcast/remote wave arcs.
"""

from __future__ import annotations

import math
import pathlib
import struct
import sys


def enc_coord(v: float) -> bytes:
    """Encode a 64x64 HVIF coordinate (1-byte integer or 2-byte fixed-point)."""
    iv = round(v)
    if abs(v - iv) < 0.01 and -32 <= iv <= 95:
        return bytes([iv + 32])
    # 2-byte fixed point: 102 * (v + 128), with high bit 0x8000 set
    fp = int(round((v + 128.0) * 102.0))
    assert 0 <= fp <= 0x7FFF, f"coord out of range: {v}"
    val = 0x8000 | fp
    return bytes([(val >> 8) & 0xFF, val & 0xFF])


def enc_float24(val: float) -> bytes:
    if val == 0.0:
        return b"\x00\x00\x00"
    bits = struct.unpack(">I", struct.pack(">f", float(val)))[0]
    sign = (bits >> 31) & 1
    exp = ((bits >> 23) & 0xFF) - 127 + 32
    mant = (bits >> 6) & 0x1FFFF
    if exp <= 0:
        return b"\x00\x00\x00"
    if exp > 63:
        exp = 63
    v24 = (sign << 23) | (exp << 17) | mant
    return bytes([(v24 >> 16) & 0xFF, (v24 >> 8) & 0xFF, v24 & 0xFF])


def style_rgb(r: int, g: int, b: int) -> bytes:
    return bytes([0x03, r, g, b])


def style_rgba(r: int, g: int, b: int, a: int) -> bytes:
    return bytes([0x01, r, g, b, a])


def style_linear_grad(x1: float, y1: float, x2: float, y2: float, stops) -> bytes:
    dx, dy = x2 - x1, y2 - y1
    sx, sy = dx / 128.0, dy / 128.0
    tx, ty = (x1 + x2) / 2.0, (y1 + y2) / 2.0
    mat = (sx, sy, -sy, sx, tx, ty)
    out = bytearray([0x02, 0x00, 0x06, len(stops)])
    for m in mat:
        out.extend(enc_float24(m))
    for off, (r, g, b) in stops:
        out.extend([off, r, g, b])
    return bytes(out)


def path_poly(pts, closed: bool = True) -> bytes:
    flags = 0x08 | (0x02 if closed else 0x00)
    out = bytearray([flags, len(pts)])
    for x, y in pts:
        out.extend(enc_coord(x))
        out.extend(enc_coord(y))
    return bytes(out)


def shape_fill(style_idx: int, path_indices) -> bytes:
    out = bytearray([0x0A, style_idx, len(path_indices)])
    out.extend(path_indices)
    out.append(0x00)
    return bytes(out)


def circle_pts(cx: float, cy: float, r: float, n: int = 20):
    return [
        (cx + r * math.cos(2 * math.pi * i / n), cy + r * math.sin(2 * math.pi * i / n))
        for i in range(n)
    ]


def arc_band(cx: float, cy: float, r_in: float, r_out: float, a1_deg: float, a2_deg: float, steps: int = 10):
    pts = []
    for i in range(steps + 1):
        a = math.radians(a1_deg + (a2_deg - a1_deg) * i / steps)
        pts.append((cx + r_out * math.cos(a), cy + r_out * math.sin(a)))
    for i in range(steps, -1, -1):
        a = math.radians(a1_deg + (a2_deg - a1_deg) * i / steps)
        pts.append((cx + r_in * math.cos(a), cy + r_in * math.sin(a)))
    return pts


def build_hvif() -> bytes:
    # Classic BeOS/Haiku 3D isometric-tilt monitor + Haiku desktop with yellow window tab
    # + glossy emerald remote-signal badge at bottom-right.
    styles = [
        style_rgba(0, 0, 0, 68),  # 0: soft ground shadow
        style_rgb(32, 38, 46),  # 1: crisp BeOS dark outline
        style_linear_grad(
            6, 8, 52, 46, [(0, (242, 245, 248)), (255, (186, 194, 204))]
        ),  # 2: monitor front silver-cream bezel
        style_linear_grad(
            10, 4, 52, 14, [(0, (255, 255, 255)), (255, (216, 222, 230))]
        ),  # 3: monitor top 3D bevel
        style_linear_grad(
            48, 8, 58, 44, [(0, (164, 173, 184)), (255, (116, 126, 138))]
        ),  # 4: monitor right-side 3D depth
        style_linear_grad(
            20, 44, 42, 59, [(0, (206, 213, 222)), (255, (132, 142, 154))]
        ),  # 5: monitor neck & stand metallic gradient
        style_rgb(44, 54, 68),  # 6: recessed dark inner screen frame
        style_linear_grad(
            10, 12, 48, 42, [(0, (74, 158, 228)), (255, (32, 92, 168))]
        ),  # 7: Haiku blue desktop screen
        style_linear_grad(
            14, 18, 28, 23, [(0, (255, 224, 64)), (255, (245, 170, 0))]
        ),  # 8: Iconic BeOS/Haiku yellow window tab
        style_linear_grad(
            14, 22, 40, 38, [(0, (255, 255, 255)), (255, (232, 238, 245))]
        ),  # 9: Haiku window white body
        style_rgb(138, 152, 170),  # 10: subtle UI lines inside window
        style_rgba(255, 255, 255, 52),  # 11: glossy diagonal screen reflection
        style_linear_grad(
            40, 36, 58, 58, [(0, (46, 214, 136)), (255, (14, 144, 92))]
        ),  # 12: glossy emerald remote badge
        style_rgb(255, 255, 255),  # 13: crisp white remote signal arcs
        style_rgba(255, 255, 255, 80),  # 14: badge top specular highlight
    ]

    # Monitor geometry (subtle classic BeOS 3D perspective: front face + top/right depth)
    # Front face corners: TL(6,10) TR(50,10) BR(50,45) BL(6,45)
    # Depth offset: (+5, -4) for top-right extrusion
    paths = [
        # 0: ground shadow ellipse
        path_poly(
            [(30 + 21 * math.cos(2 * math.pi * i / 16), 57 + 4.5 * math.sin(2 * math.pi * i / 16)) for i in range(16)]
        ),
        # 1: stand base outer silhouette
        path_poly([(15, 52), (45, 52), (48, 57), (12, 57)]),
        # 2: stand base metallic fill
        path_poly([(17, 53.5), (43, 53.5), (45.5, 55.5), (14.5, 55.5)]),
        # 3: stand neck outer silhouette
        path_poly([(23, 44), (36, 44), (38, 53), (21, 53)]),
        # 4: stand neck metallic fill
        path_poly([(25, 45), (34, 45), (36, 52), (23, 52)]),
        # 5: monitor 3D outer silhouette (dark BeOS outline)
        path_poly([(5, 9.5), (10.5, 5.5), (55, 5.5), (56, 7), (56, 41), (50.5, 45.5), (6, 45.5), (5, 44)]),
        # 6: monitor top 3D bevel face
        path_poly([(7.5, 9), (11.5, 7), (53, 7), (49.5, 9)]),
        # 7: monitor right 3D side face
        path_poly([(50.5, 10), (54, 8), (54, 40), (50.5, 43.5)]),
        # 8: monitor front metallic bezel
        path_poly([(7, 10), (49, 10), (49, 44), (7, 44)]),
        # 9: dark recessed screen bezel
        path_poly([(10, 13), (46, 13), (46, 40), (10, 40)]),
        # 10: Haiku blue desktop screen
        path_poly([(11.5, 14.5), (44.5, 14.5), (44.5, 38.5), (11.5, 38.5)]),
        # 11: mini Haiku window outer outline (yellow tab + body)
        path_poly([(15, 18), (28, 18), (29, 21), (41, 21), (41, 35), (15, 35)]),
        # 12: mini Haiku yellow tab
        path_poly([(16, 19), (27, 19), (27.8, 21.5), (16, 21.5)]),
        # 13: mini Haiku white window body
        path_poly([(16, 22), (40, 22), (40, 34), (16, 34)]),
        # 14, 15: subtle content lines inside mini window
        path_poly([(19, 25), (36, 25), (36, 27), (19, 27)]),
        path_poly([(19, 29), (31, 29), (31, 31), (19, 31)]),
        # 16: glossy diagonal reflection on screen
        path_poly([(11.5, 14.5), (32, 14.5), (18, 38.5), (11.5, 38.5)]),
        # 17: remote badge outer dark border (bottom-right)
        path_poly(circle_pts(48, 46, 12.8, 20)),
        # 18: remote badge glossy emerald fill
        path_poly(circle_pts(48, 46, 11.2, 20)),
        # 19: remote badge top specular crescent
        path_poly(arc_band(48, 46, 7.5, 10.2, -145, -35, 8)),
        # 20, 21, 22: white remote signal wave arcs + center dot
        path_poly(arc_band(48, 51, 7.2, 9.4, -138, -42, 8)),
        path_poly(arc_band(48, 51, 3.8, 5.8, -135, -45, 6)),
        path_poly(circle_pts(48, 50.5, 1.9, 10)),
    ]

    shapes = [
        shape_fill(0, [0]),
        shape_fill(1, [1]),
        shape_fill(5, [2]),
        shape_fill(1, [3]),
        shape_fill(5, [4]),
        shape_fill(1, [5]),
        shape_fill(3, [6]),
        shape_fill(4, [7]),
        shape_fill(2, [8]),
        shape_fill(6, [9]),
        shape_fill(7, [10]),
        shape_fill(1, [11]),
        shape_fill(8, [12]),
        shape_fill(9, [13]),
        shape_fill(10, [14, 15]),
        shape_fill(11, [16]),
        shape_fill(1, [17]),
        shape_fill(12, [18]),
        shape_fill(14, [19]),
        shape_fill(13, [20, 21, 22]),
    ]

    out = bytearray(b"ncif")
    out.append(len(styles))
    for st in styles:
        out.extend(st)
    out.append(len(paths))
    for p in paths:
        out.extend(p)
    out.append(len(shapes))
    for sh in shapes:
        out.extend(sh)
    return bytes(out)


def format_rdef_icon(hvif: bytes) -> str:
    hex_str = hvif.hex().upper()
    chunks = [hex_str[i : i + 64] for i in range(0, len(hex_str), 64)]
    return "\n".join(f'\t$"{c}"' for c in chunks)


def main() -> None:
    hvif = build_hvif()
    if len(sys.argv) >= 2 and sys.argv[1] == "--write-hvif":
        out = pathlib.Path(sys.argv[2])
        out.write_bytes(hvif)
        print(f"[OK] Wrote {out} ({len(hvif)} HVIF bytes)")
        return

    icon_lines = format_rdef_icon(hvif)
    root = pathlib.Path(__file__).resolve().parent.parent

    server_rdef = f"""resource app_signature "application/x-vnd.Haiku-ScreenCaster";

resource app_flags B_SINGLE_LAUNCH | B_BACKGROUND_APP;

resource app_version {{
\tmajor  = 1,
\tminor  = 0,
\tvariety = B_APPV_FINAL,
\tinternal = 4,
\tshort_info = "Remote Desktop",
\tlong_info = "Remote Desktop — Web Remote Desktop Server"
}};

resource vector_icon {{
{icon_lines}
}};
"""

    prefs_rdef = f"""resource app_signature "application/x-vnd.Haiku-RemoteDesktopPreflet";

resource app_flags B_SINGLE_LAUNCH;

resource app_version {{
\tmajor  = 1,
\tminor  = 0,
\tvariety = B_APPV_FINAL,
\tinternal = 4,
\tshort_info = "Remote Desktop",
\tlong_info = "Remote Desktop Preferences"
}};

resource vector_icon {{
{icon_lines}
}};
"""

    server_path = root / "src" / "UserlandServer" / "HaikuRemoteDesktop.rdef"
    prefs_path = root / "src" / "Preferences" / "RemoteDesktopPreferences.rdef"
    server_path.write_text(server_rdef, encoding="utf-8")
    prefs_path.write_text(prefs_rdef, encoding="utf-8")
    print(f"[OK] Wrote {server_path} and {prefs_path} ({len(hvif)} HVIF bytes)")


if __name__ == "__main__":
    main()
