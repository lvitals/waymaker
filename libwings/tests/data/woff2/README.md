# WOFF 2.0 test font

`WaymakerSans-Regular.woff2` is `data/fonts/WaymakerSans-Regular.ttf`,
the project's own font, as WOFF 2.0 with all three table transforms of
the Recommendation (5):

- glyf and loca (version 0): written by `woff2_compress`, Google's
  reference encoder
- hmtx (version 1, flags 3: both side bearing arrays left out, every one
  being its glyph's xMin): the reference encoder does not write it, so
  its table was rewritten as 5.4 describes and the stream compressed
  again with `brotli -q 11`

Unpacked by Sextant (`core/woff2.c`), every table but glyf, loca and head
is the same, byte for byte, as `woff2_decompress` gives, and every glyph
the same points, contours, instructions and bounding box.
`../libsextant/examples/wmbrowser/tests/test_csslayout.c` lays text out in it.
