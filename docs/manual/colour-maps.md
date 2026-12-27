# Colour maps

The gradient bar at the right of the image is the colour map, and can be edited
in place. **Right-click it** for the presets (grey, viridis, inferno, magma,
plasma, thermal, flame, bipolar) and *Reverse*.

| To | Do this |
|---|---|
| Move a colour stop | Drag its marker beside the bar |
| Add one | Click the bar |
| Change its colour | Double-click its marker |
| Remove it | Right-click its marker |
| Reverse the map | Press **⇅** below the bar |

Reversed grey is the astronomers' convention of brighter values drawn darker. In
Python it is `colormap="grey_r"`; `_r` works after any map's name.

To have the area around the image follow, set File ▸ Settings ▸ Display ▸
*Background* to the colour map's low end.

## Your own colour maps

In the same menu:

- **Load Colour Map…** reads a file, applies it and offers to keep it.
- **Save to My Colour Maps…** keeps the map shown, with your edits, under a name.
- **My Colour Maps** lists yours. They work by name wherever presets do, also
  from Python.
- **Export Colour Map…** saves the map shown as a ParaView JSON file anywhere.

| Format | Extensions |
|---|---|
| ds9 | `.sao`, `.lut` |
| ImageJ, binary or text | `.lut` |
| GMT (RGB) | `.cpt` |
| ParaView | `.json` |
| Plain tables: r g b (a) on each line, 0–1 or 0–255, as Crameri's Scientific colour maps, colorcet and exports from matplotlib come | `.txt`, `.csv`, `.tsv`, `.dat` |

Yours are kept as ParaView JSON files in a folder (*My Colour Maps ▸ Open Colour
Map Folder*; on Linux `~/.local/share/FVoyager/FVoyager/colormaps`). You can also
copy files of any of these formats there: they show up straight away, named by
their file name (a ParaView file by its own `Name`). The names of presets, and
names ending in `_r`, cannot be used.
