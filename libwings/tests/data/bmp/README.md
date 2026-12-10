# BMP test pictures

The synthetic picture of `../gif` (CC0), encoded by ImageMagick:

- `1bit.bmp`, `4bit.bmp`, `8bit.bmp`: through a color table
- `rle4.bmp`, `rle8.bmp`: run-length coded
- `565.bmp`: 16 bits, BI_BITFIELDS (5-6-5)
- `24bit.bmp`: blue, green, red
- `32alpha.bmp`: 32 bits with an alpha mask (a V5 header)
- `os2.bmp`: OS/2's 12 byte core header

Each `.png` beside is ImageMagick's decoding of it, what
`tests/test_raster.c` compares wraster's own decoder with.
