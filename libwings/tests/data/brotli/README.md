# Brotli test streams

Made for these tests and free of any rights (CC0):

- `page.html`: a small made-up web page, in English with a few words of
  other scripts, so that the encoder takes words from the static
  dictionary through many of its transforms
- `noise.bin`: 24,000 pseudo-random bytes (awk's `rand()`, seed 7), which
  the encoder keeps in stored meta-blocks

Encoded by the `brotli` command (Google's reference encoder):

- `page.q11.br`: `brotli -q 11 -w 22`
- `page.q5.br`: `brotli -q 5 -w 16`
- `page.q1.br`: `brotli -q 1 -w 10`
- `noise.br`: `brotli -q 11`

`tests/test_raster.c` reads each back with `WMBrotliDecode` and compares
the result with its source.
