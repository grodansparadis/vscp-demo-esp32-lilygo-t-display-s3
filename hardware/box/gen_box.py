"""
gen_box.py - 3D printable box for the LilyGO T-Display S3

  freecadcmd -c "exec(open('hardware/box/gen_box.py').read())"

(FreeCAD 1.0; run from the repository folder.) Writes two variants to
hardware/box/<variant>/:

  slim      the board only
  battery   with room for a LiPo cell (50 x 18 x 7 mm, LilyGO's advice)
            in a pocket on the inside of the cover

and in each:

  front.step / front.stl   the box: front with the display window, the
                           walls, the USB-C opening, two flexible tabs that
                           press the board's buttons, a pin hole for reset
  back.step  / back.stl    the cover: snaps in, two double keyholes for a wall
  stand.step / stand.stl   a desk stand the cover hangs on (both variants)

The measurements of the board come from LilyGO's 3D model
(t-display-s3-full.stp in github.com/Xinyuan-LilyGO/T-Display-S3,
"dimensions"), in its coordinates, which are used here as they are:

  x  across the board (-12.8 .. 12.8), y along it (0 .. 60.8, the USB-C
  end at 0), z through it: the circuit board is z -1.2 .. 0, the display
  is on the -z side (its glass at z -6.38), the parts are on the +z side.

How it goes together (from the front):

  front wall | display glass, display | circuit board | parts | cover

The display rests on the inside of the front wall. Four small ledges on
the long walls snap over the edges of the circuit board and hold it there.
The cover snaps into the walls (bumps on its lip, a groove in the walls).

Print: front with the window down (no supports needed), cover and stand
flat. PETG or PLA, 0.2 mm layers, 3 walls.
"""

import json
import os

import MeshPart
import Part
from FreeCAD import Vector as V

ROOT = os.path.abspath("hardware")
if not os.path.isdir(os.path.join(ROOT, "box")):
    raise SystemExit("Run from the repository folder")

# ---- The board (LilyGO model, mm) ------------------------------------------
GLASS_X = 12.975               # Half width of the display glass (widest part)
PCB_X = 12.8                   # Half width of the circuit board
PCB_Y = (0.0, 60.8)            # Circuit board, along
USB_FACE_Y = -1.2              # Front of the USB-C receptacle
GLASS_Z = -6.38                # Front of the display glass
ACTIVE = (-11.35, 11.35, 12.2, 54.9)  # Lit area of the display: x0, x1, y0, y1
USB = (-0.15, -2.78)           # Centre of the USB-C receptacle: x, z
BUTTONS = [(-9.3, 2.35), (8.8, 2.35)]  # Buttons (on the display side): x, y
BUTTON_TOP_Z = -3.6            # Top of their plungers
RESET = (13.3, 10.3, 1.0)      # Side reset button: x of the plunger, y, z
PARTS_Z = 3.5                  # Tallest part on the back (battery connector)
BATTERY = (50.0, 18.0, 7.0)    # LiPo cell: length (along y), width, thickness

# ---- The box ----------------------------------------------------------------
WALL = 1.6
GAP_X = 0.22                   # Glass to the long walls
GAP_Y = 0.25                   # USB-C end and far end
LID_LIP = 1.6                  # Depth of the cover's lip into the box
LID_RING = 1.2                 # Thickness of the lip
LID_CLEAR = 0.15               # Lip to the walls
KEYHOLE = (7.0, 3.6, 5.0)      # Head hole diameter, slot width, slot length (each way)
HEAD_ROOM = 2.6                # Behind the cover, for a screw head

VARIANTS = {
    # Inside of the cover (z): parts + room for the keyhole screw heads, or
    # the battery on top of the parts
    "slim": PARTS_Z + HEAD_ROOM + 0.4,
    "battery": PARTS_Z + 1.0 + BATTERY[2] + HEAD_ROOM + 0.4,
}


def rbox(x0, x1, y0, y1, z0, z1):
    return Part.makeBox(x1 - x0, y1 - y0, z1 - z0, V(x0, y0, z0))


def cyl(r, p, d, h):
    return Part.makeCylinder(r, h, V(*p), V(*d))


def make(variant, z_back):
    cx = GLASS_X + GAP_X                       # Cavity half width
    cy0, cy1 = USB_FACE_Y - GAP_Y, PCB_Y[1] + GAP_Y
    cz0 = GLASS_Z - 0.1                        # Inside of the front wall
    ox, oy0, oy1, oz0 = cx + WALL, cy0 - WALL, cy1 + WALL, cz0 - WALL

    # ---- Front part: shell, open at the back ----------------------------------
    front = rbox(-ox, ox, oy0, oy1, oz0, z_back)
    front = front.cut(rbox(-cx, cx, cy0, cy1, cz0, z_back + 1))
    # Round the four long edges a little (nicer in the hand)
    front = front.makeFillet(1.5, [e for e in front.Edges
                                   if abs(e.Vertexes[0].Point.z - e.Vertexes[-1].Point.z) > 5
                                   and abs(abs(e.Vertexes[0].Point.x) - ox) < 1e-6
                                   and min(abs(e.Vertexes[0].Point.y - oy0), abs(e.Vertexes[0].Point.y - oy1)) < 1e-6])

    # Window: the lit area + 0.5 mm, bevelled 45° to the outside
    x0, x1, y0, y1 = ACTIVE
    m = 0.5

    def rect(d, z):
        return Part.makePolygon([V(x0 - d, y0 - d, z), V(x1 + d, y0 - d, z), V(x1 + d, y1 + d, z),
                                 V(x0 - d, y1 + d, z), V(x0 - d, y0 - d, z)])

    front = front.cut(Part.makeLoft([rect(m + WALL + 0.01, oz0 - 0.01), rect(m, cz0 + 0.01)], True))

    # USB-C: opening for the plug (overmould up to 12.4 x 7 mm), rounded ends
    ux, uz = USB
    w, h = 12.4, 7.0
    slot = rbox(ux - (w - h) / 2, ux + (w - h) / 2, oy0 - 0.1, cy0 + 0.1, uz - h / 2, uz + h / 2)
    for sx in (ux - (w - h) / 2, ux + (w - h) / 2):
        slot = slot.fuse(cyl(h / 2, (sx, oy0 - 0.1, uz), (0, 1, 0), WALL + 0.2))
    front = front.cut(slot)

    # Buttons: a tab in the front wall over each, cut free on three sides
    # (hinge towards the display), thinned so it bends, with a nub that
    # reaches the button's plunger
    tab_w, s = 5.6, 0.6
    for bx, by in BUTTONS:
        ta, tb = cy0 + 0.6, by + 4.5           # Free end, hinge
        front = front.cut(rbox(bx - tab_w / 2 - s, bx + tab_w / 2 + s, ta - s, ta, oz0 - 0.1, cz0 + 0.1))
        front = front.cut(rbox(bx - tab_w / 2 - s, bx - tab_w / 2, ta, tb, oz0 - 0.1, cz0 + 0.1))
        front = front.cut(rbox(bx + tab_w / 2, bx + tab_w / 2 + s, ta, tb, oz0 - 0.1, cz0 + 0.1))
        front = front.cut(rbox(bx - tab_w / 2, bx + tab_w / 2, ta, tb, oz0 - 0.1, oz0 + 0.5))  # Thinner
        nub = (BUTTON_TOP_Z - 0.3) - cz0
        front = front.fuse(cyl(1.2, (bx, by, cz0 - 0.01), (0, 0, 1), nub + 0.01))

    # Reset: a pin hole in the long wall at the side button (a paper clip)
    rx, ry, rz = RESET
    front = front.cut(cyl(1.3, (cx - 0.1, ry, rz), (1, 0, 0), WALL + 0.2))

    # Ledges that snap over the edges of the circuit board (on its back,
    # z = 0), chamfered so the board pushes past them
    for ly in (17.0, 57.0):
        for side in (-1, 1):
            led = Part.makePolygon([V(side * cx, ly, 0.05), V(side * (PCB_X - 0.6), ly, 0.05),
                                    V(side * cx, ly, 0.05 + 1.2), V(side * cx, ly, 0.05)])
            led = Part.Face(led).extrude(V(0, 3.0, 0))
            front = front.fuse(led)

    # Groove for the cover's snap bumps, in both long walls
    gz = z_back - LID_LIP / 2
    for side in (-1, 1):
        front = front.cut(rbox(min(side * cx, side * (cx + 0.5)), max(side * cx, side * (cx + 0.5)),
                               12.0, 48.0, gz - 0.5, gz + 0.5))

    # ---- Cover --------------------------------------------------------------------
    back = rbox(-ox, ox, oy0, oy1, z_back, z_back + WALL)
    lx, ly0, ly1 = cx - LID_CLEAR, cy0 + LID_CLEAR, cy1 - LID_CLEAR
    lip = rbox(-lx, lx, ly0, ly1, z_back - LID_LIP, z_back + 0.01)
    lip = lip.cut(rbox(-lx + LID_RING, lx - LID_RING, ly0 + LID_RING, ly1 - LID_RING, z_back - LID_LIP - 0.1, z_back + 0.1))
    back = back.fuse(lip)
    for side in (-1, 1):  # Snap bumps: half cylinders on the lip
        for yb in (18.0, 34.0):
            back = back.fuse(cyl(0.45, (side * lx, yb, gz), (0, 1, 0), 8.0))
    back = back.cut(rbox(-3.0, 3.0, oy1 - WALL - 0.01, oy1 + 0.1, z_back - 0.01, z_back + 0.6))  # Pry slot

    # Double keyholes (slot both ways across the box, so it hangs either
    # way up), on the centre line
    kd, kw, kl = KEYHOLE
    keyholes = []
    for ky in (14.0, 46.0):
        keyholes.append(ky)
        back = back.cut(cyl(kd / 2, (0, ky, z_back - 0.1), (0, 0, 1), WALL + 0.2))
        back = back.cut(rbox(-kl, kl, ky - kw / 2, ky + kw / 2, z_back - 0.1, z_back + WALL + 0.1))
        for sx in (-kl, kl):
            back = back.cut(cyl(kw / 2, (sx, ky, z_back - 0.1), (0, 0, 1), WALL + 0.2))

    if variant == "battery":
        # A frame for the cell on the inside of the cover. The cell rests on
        # two shelves HEAD_ROOM from the cover, so the keyhole screw heads
        # fit behind it (stick it on with double sided tape). The cable goes
        # to the connector at the USB end.
        bl, bw, bt = BATTERY
        fy0 = (PCB_Y[1] - bl) / 2 + 2.0
        fz = z_back - HEAD_ROOM - 4.0
        frame = rbox(-bw / 2 - 1.2, bw / 2 + 1.2, fy0 - 1.2, fy0 + bl + 1.2, fz, z_back + 0.01)
        frame = frame.cut(rbox(-bw / 2 - 0.3, bw / 2 + 0.3, fy0 - 0.3, fy0 + bl + 0.3, fz - 1, z_back + 0.1))
        frame = frame.cut(rbox(-4, 4, fy0 - 2, fy0 + 0.1, fz - 1, z_back + 0.1))  # Cable
        for side in (-1, 1):  # Shelves
            frame = frame.fuse(rbox(min(side * (bw / 2 + 0.3), side * (bw / 2 - 2.0)), max(side * (bw / 2 + 0.3), side * (bw / 2 - 2.0)),
                                    fy0, fy0 + bl, z_back - HEAD_ROOM - 1.0, z_back - HEAD_ROOM))
        back = back.fuse(frame)

    # ---- Desk stand ---------------------------------------------------------------
    # Its own coordinates: z up, y backwards, x along the box (landscape). A
    # base and an upright leaning back 15° with two pegs; the box hangs on
    # them by its keyholes, 12 mm above the desk.
    H = 2 * ox                                 # Box height when standing (landscape)
    W = oy1 - oy0
    lift, tilt, t = 12.0, 15.0, 3.0
    peg_z = lift + H / 2 + kl                  # The pegs end up in the slot ends above the holes
    up_h = peg_z + 8.0
    sx0 = -W / 2 + 6.0
    upright = rbox(sx0, -sx0, 0, t, 0, up_h)
    for ky in keyholes:
        px = ky - (oy0 + oy1) / 2
        upright = upright.fuse(cyl(kw / 2 - 0.3, (px, 0.01, peg_z), (0, -1, 0), WALL + 0.4))
        upright = upright.fuse(cyl(kd / 2 - 0.6, (px, -WALL - 0.4 + 0.01, peg_z), (0, -1, 0), 1.5))
    upright.rotate(V(0, 0, 0), V(1, 0, 0), -tilt)
    base = rbox(sx0, sx0 + 8, -45.0, 30.0, -t, 0)
    base = base.fuse(rbox(-sx0 - 8, -sx0, -45.0, 30.0, -t, 0))
    base = base.fuse(rbox(sx0, -sx0, 20.0, 30.0, -t, 0))
    base = base.fuse(rbox(sx0, -sx0, -3.0, 5.0, -t, 0))
    stand = upright.fuse(base)

    out = os.path.join(ROOT, "box", variant)
    os.makedirs(out, exist_ok=True)
    for name, shape in (("front", front), ("back", back), ("stand", stand)):
        shape = shape.removeSplitter()
        shape.exportStep(os.path.join(out, name + ".step"))
        mesh = MeshPart.meshFromShape(Shape=shape, LinearDeflection=0.05, AngularDeflection=0.3)
        mesh.write(os.path.join(out, name + ".stl"))
        print(variant, name, "volume %.1f cm3" % (shape.Volume / 1000), "valid", shape.isValid())
    size = [round(2 * ox, 1), round(oy1 - oy0, 1), round(z_back + WALL - oz0, 1)]
    print(variant, "outside %.1f x %.1f x %.1f mm" % tuple(size))
    json.dump({"outside": size, "z_back": round(z_back, 2), "front": round(oz0, 2)},
              open(os.path.join(out, "box.json"), "w"), indent=2)


for v, zb in VARIANTS.items():
    make(v, zb)
