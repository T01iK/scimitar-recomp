# recomp

The x86 (i386) → C++ translator. Not written yet.

First target: `fixtures/ac2-1.0.1/lzo1x_decompress_safe` (439 instructions, 39
distinct integer mnemonics, no calls, no indirect jumps, no data references).
Output must decompress every case in `tests/lzo/vectors/` exactly like the original.
