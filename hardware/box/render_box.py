"""
render_box.py - Pictures of the box parts for the documentation

  python3 hardware/box/render_box.py

Reads the STL files that gen_box.py wrote and draws them with matplotlib
(no FreeCAD needed) to docs/images/box-<variant>.png.
"""

import os
import struct
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402
from mpl_toolkits.mplot3d.art3d import Poly3DCollection  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))


def read_stl(path):
    data = open(path, "rb").read()
    if data[:5] == b"solid" and b"facet" in data[:300]:
        tris = []
        cur = []
        for line in data.decode(errors="replace").splitlines():
            line = line.strip()
            if line.startswith("vertex"):
                cur.append([float(v) for v in line.split()[1:4]])
                if len(cur) == 3:
                    tris.append(cur)
                    cur = []
        return np.array(tris)
    n = struct.unpack("<I", data[80:84])[0]
    arr = np.frombuffer(data[84:84 + n * 50], dtype=np.dtype([("n", "<3f4"), ("v", "<9f4"), ("a", "<u2")]))
    return arr["v"].reshape(-1, 3, 3).astype(float)


def draw(ax, tris, color, elev, azim, light=(0.3, -0.5, -0.8)):
    # Box coordinates (gen_box.py): x across, y along (USB-C end at 0), z
    # backwards from the display. Landscape, as it hangs: plot y, z, -x
    t = tris[:, :, [1, 2, 0]].copy()
    t[:, :, 2] *= -1
    n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
    n /= np.linalg.norm(n, axis=1)[:, None] + 1e-12
    shade = 0.45 + 0.55 * np.abs(n @ (np.array(light) / np.linalg.norm(light)))
    base = np.array(matplotlib.colors.to_rgb(color))
    cols = np.clip(base[None, :] * shade[:, None], 0, 1)
    pc = Poly3DCollection(t, facecolors=cols, edgecolors="none", linewidths=0)
    ax.add_collection3d(pc)
    mn, mx = t.reshape(-1, 3).min(0), t.reshape(-1, 3).max(0)
    return mn, mx


def finish(ax, mn, mx, elev, azim, title):
    c = (mn + mx) / 2
    r = (mx - mn).max() / 2 * 1.05
    ax.set_xlim(c[0] - r, c[0] + r)
    ax.set_ylim(c[1] - r, c[1] + r)
    ax.set_zlim(c[2] - r, c[2] + r)
    ax.set_box_aspect((1, 1, 1))
    ax.view_init(elev=elev, azim=azim)
    ax.set_axis_off()
    ax.set_title(title, fontsize=10)


def main(variants=("slim", "battery")):
    for v in variants:
        d = os.path.join(ROOT, "hardware", "box", v)
        front = read_stl(os.path.join(d, "front.stl"))
        back = read_stl(os.path.join(d, "back.stl"))
        stand = read_stl(os.path.join(d, "stand.stl"))
        fig = plt.figure(figsize=(14, 9), dpi=100)
        views = [
            (front, "#5b8fd6", 20, -70, "Front: the window and the button tabs"),
            (front, "#5b8fd6", 10, 200, "End: USB-C opening"),
            (front, "#5b8fd6", 35, 110, "Inside: ledges for the board, snap groove"),
            (back, "#d6a35b", 30, 110, "Cover, outside: double keyholes"),
        ]
        for i, (tris, col, el, az, title) in enumerate(views, start=1):
            ax = fig.add_subplot(2, 3, i, projection="3d")
            mn, mx = draw(ax, tris, col, el, az)
            finish(ax, mn, mx, el, az, title)
        ax = fig.add_subplot(2, 3, 6, projection="3d")
        mn, mx = draw(ax, back, "#d6a35b", -40, -70)
        finish(ax, mn, mx, -40, -70, "Cover, inside: lip, snap bumps" + (", battery frame" if v == "battery" else ""))
        ax = fig.add_subplot(2, 3, 5, projection="3d")
        # The stand is in its own coordinates (z up): draw it as it is
        t = stand.copy()
        n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
        n /= np.linalg.norm(n, axis=1)[:, None] + 1e-12
        shade = 0.45 + 0.55 * np.abs(n @ np.array([0.3, -0.5, 0.8]) / np.linalg.norm([0.3, -0.5, 0.8]))
        cols = np.clip(np.array(matplotlib.colors.to_rgb("#7fb069"))[None, :] * shade[:, None], 0, 1)
        ax.add_collection3d(Poly3DCollection(t, facecolors=cols, edgecolors="none"))
        finish(ax, t.reshape(-1, 3).min(0), t.reshape(-1, 3).max(0), 15, -20, "Desk stand (the box hangs on the pegs)")
        fig.suptitle("Box for the LilyGO T-Display S3 (%s)" % ("with a LiPo cell" if v == "battery" else "slim"))
        fig.tight_layout()
        out = os.path.join(ROOT, "docs", "images", "box-%s.png" % v)
        fig.savefig(out)
        print("Wrote", out)


if __name__ == "__main__":
    main(sys.argv[1:] or ("slim", "battery"))
