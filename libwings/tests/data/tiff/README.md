# TIFF test pictures

The synthetic picture of `../gif` (CC0), encoded by ImageMagick (libtiff):

- `none.tif`, `packbits.tif`, `deflate.tif`: RGB, no compression,
  PackBits, Deflate
- `lzw.tif`: LZW with the horizontal predictor
- `bigendian.tif`: big-endian (MM), LZW
- `tiled.tif`: 16 × 16 tiles, Deflate
- `planar.tif`: PlanarConfiguration 2, LZW
- `palette4.tif`: a color map, 4 bits a sample
- `bilevel.tif`: 1 bit, no compression
- `gray16.tif`, `rgb16.tif`: 16 bits a sample (the second with the
  predictor)
- `alpha.tif`, `associated.tif`: an extra sample as alpha, unassociated
  and premultiplied
- `cmyk.tif`: separated (CMYK)

Each `.png` beside is ImageMagick's decoding of it, what
`tests/test_raster.c` compares wraster's own decoder with.
