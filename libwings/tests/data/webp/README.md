# WebP test pictures

Synthetic pictures, made for these tests and free of any rights (CC0):
a fractal plasma with noise, a circle and a rectangle, made and
encoded by ImageMagick's WebP encoder (libwebp):

- `lossy.webp`: quality 70, 4 segments, 2 token partitions
- `simple.webp`: quality 40, the simple loop filter, sharpness 5
- `fine.webp`: quality 95, method 6
- `lossless.webp`: lossless, with transparency
- `palette.webp`: lossless, 7 colors (the color indexing transform)
- `alpha.webp`: lossy with an alpha channel (`ALPH`)
- `anim.webp`: an animation of two frames (`VP8X`, `ANMF`)

Each `.png` beside is the same picture decoded by libwebp (ImageMagick:
`magick X.webp -define png:color-type=6 X.png`; the first frame for the
animation), what `tests/test_raster.c` compares wraster's own decoder
with.
