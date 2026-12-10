# GIF test pictures

A synthetic picture (48 × 32: a fractal plasma and a circle, made for
these tests and free of any rights, CC0), encoded by ImageMagick:

- `plain.gif`: 200 colors
- `interlaced.gif`: 64 colors, interlaced (the four passes)
- `transparent.gif`: a transparent index (Graphic Control Extension)
- `anim.gif`: an animation of two frames (the first is shown)
- `offset.gif`: a 30 × 20 frame at (9, 6) of a 48 × 32 screen

Each `.png` beside is the same picture decoded by ImageMagick (its first
frame, flattened on a transparent screen), what `tests/test_raster.c`
compares wraster's own decoder with.
