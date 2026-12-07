# Template editor

The template editor makes and changes the [layout](templates.md). It runs in
the browser, with a live preview of the display, and works in two ways:

- **On the node**: **Configuration → Display templates** (`/editor`). It
  loads the node's layout and saves to it.
- **As a file**: open `tools/template-editor.html` from the repository in a
  browser. Enter the node's address, user and password to load from and save
  to a node, or work with files only, without a node.

![Editor](images/editor.png ':size=900')

## Buttons

| Button | Does |
| ------ | ---- |
| Load from node | Get the layout and the display size from the node |
| Save to node | Check and save the layout on the node. It is used at once. The node's error message is shown if something is wrong |
| Open file / Download | Load or save a layout as a `.json` file |
| Built in layout | Load the layout the firmware comes with (save to use it) |

## Tabs

| Tab | What you edit |
| --- | ------------- |
| Screens | Name, seconds, font, colour, *Only with data*, up to eight rows with alignment, scrolling and colour, images placed on cells, and [widgets](templates.md#widgets): bars, gauges, charts and boxes, and the transition it comes in with |
| Alarms | The start event, the clear event, colour, blinking, time out and the rows |
| Variables | Filter, value kind, offset, scale, format, unit, stale time, value-to-text map, and a **sample** value for the preview |
| Glyphs & images | Click pixels in a 5x8 grid per cell. Images can be several cells and have frames (animations) |
| Settings | Scroll speed, delay and gap, message time, the text for "no value", the [screen transition](templates.md#transitions) and its time |
| JSON | The whole layout as text, to copy or change by hand |
| Markers | A list of all [markers](templates.md#markers) |

## Preview

The preview draws the display as the TFT does: the 320 x 170 pixels in
the grid of cells, the font size the node picks for it, user glyphs, big
digits, rolling rows, animated images and widgets (a chart gets a made up
history around the sample value), the colours in the chosen theme
and, for alarms, the blinking. It uses the
**sample** values of the variables and the computer's clock.

When you choose another screen in the preview, it comes in with its
[transition](templates.md#transitions), as on the display. Tick **Cycle**
to show the screens one after the other, each for its seconds.

Under the preview the editor shows how many of the eight user glyphs the
screen needs, and warns about unknown markers. Choose another display
size (columns and rows) or theme to see how the layout looks then.

[filename](./bottom-copyright.md ':include')
