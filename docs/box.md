# The box

A small two part box for the T-Display S3, for the wall or the desk, made
to be 3D printed. There are two variants:

| Variant | Outside | For |
| ------- | ------- | --- |
| `slim` | 66 x 30 x 16 mm | The board on USB power |
| `battery` | 66 x 30 x 24 mm | The board and a LiPo cell (50 x 18 x 7 mm) |

![The box with room for a battery](images/box-battery.png)

- **Front**: the display window (bevelled), two flexible tabs that press the
  board's buttons (BOOT and KEY), the USB-C opening in the end wall, a pin
  hole in the side wall for the reset button (use a paper clip).
- **Cover**: snaps in (a lip with bumps, a groove in the walls; a slot at
  the far end to open it with a screwdriver), two double keyholes for a
  wall. In the `battery` variant a frame on the inside holds the cell.
- **Desk stand**: the box hangs on its two pegs (the same keyholes),
  leaning back 15°, high enough for the USB cable under it.

The keyholes have a slot both ways, so the box hangs with the USB connector
on the left or on the right. Set **Turned** on the display page so the
picture is the right way up.

## Print

Print the front with the window face down (no supports), the cover and the
stand flat. PETG or PLA, 0.2 mm layers, three walls. The files are in
`hardware/box/<variant>/`: `front.stl`, `back.stl`, `stand.stl` (and STEP
files to change them in CAD).

?> Check the fit of the cover before printing many: printers differ. If it
is too tight, sand the bumps; if too loose, change `LID_CLEAR` in
`hardware/box/gen_box.py` and make the box again.

## Assemble

1. The board must have **no pin headers** soldered on (they would stick
   out of the back).
2. Put the board in the front, display first, the USB connector at the
   opening. Press its edges past the four small ledges on the long walls;
   they snap over the circuit board and hold it against the front.
3. `battery` variant: put the cell in the frame on the inside of the cover
   with double sided tape, the cable at the USB end, and plug it in.
4. Press the cover in until it snaps.

For a wall: two screws 32 mm apart (horizontal), shaft at most 3.4 mm,
heads at most 6.5 mm, standing 2 mm out of the wall. Put the heads through
the round holes and let the box slide down.

## Change it

The box is made by a script from the board's measurements, taken from
LilyGO's 3D model of the board. Change the numbers at the top of the
script, then:

```bash
freecadcmd -c "exec(open('hardware/box/gen_box.py').read())"   # FreeCAD 1.0
python3 hardware/box/render_box.py                              # the pictures
```

[filename](./bottom-copyright.md ':include')
