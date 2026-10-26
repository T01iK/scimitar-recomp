# Forge reader test (needs the game locally)

`forge_test` reads the real `DataMAC.forge` with the engine's own BigFile readers,
translated from the local AC2 `scimitar_sf` at build time (output in `build/gen/`,
never committed). CMake skips it when `AC2_APP` does not point at the game.

## What it runs

The engine's sequence from `BigFile::ReadAllFats` / `BigFileFat::ReadAllFats`,
driven by the test through the real functions:

1. `BigFile::HeaderFile::Read` — magic, version, offset of the table header
2. `BigFileFat::ReadHeader` → `File::Seek` + `BigFileFat::HeaderFat::Read`
3. `File::Seek` to the first description, then `BigFileFatDescription::Read` for each
   table, seeking to its "next" offset when it is not -1
4. `File::Seek` to the first table's entries and `FatFile::Read` for each entry

10 functions, 486 instructions; imports `read` and `lseek` (`platform/src/posix_io.cpp`).

## Checks

- **Recompiled vs original**: the scenario runs twice in separate guest memories —
  recompiled functions, and the original x86 in Unicorn (sharing the same import
  shims). Return values, the `read`/`lseek` call traces and every byte of the test's
  guest objects must be identical.
- **Against the raw archive**: header magic `scimitar` and version 25; every entry
  (offset u64, id u32, size u32) lies inside the file, ids are unique, and the data at
  each offset starts with a `FILEDATA` record.

Result on AC2 1.0.1 `DataMAC.forge`: 1 table, 75 entries, 250 `read`/`lseek` calls,
all identical. Mutating one constant in the generated code (the header's version
check) is caught by the trace and object comparison, not by the archive checks —
the engine comparison is the primary test.

## Layout learned from the readers

| Structure | Fields (offset: type) |
|---|---|
| `HeaderFile` (at `BigFile+0x8`) | 0: char[9] magic, 0xc: u32 version, 0x10: u64 table-header offset, 0x18: u32, 0x1c: u8 (version > 23) |
| `HeaderFat` | 8 × u32 (0x0 file count, 0x18 max files per table, 0x1c table count), 0x20: u64 first description offset |
| `BigFileFatDescription` (0x30 bytes) | 0x0: u32 entry count, 0x4: u32, 0x8: u64 entry table offset, 0x10/0x18: u64, 0x20: u64 next (-1 = none), 0x28/0x2c: u32 |
| `FatFile` (entry) | 0x0: u64 data offset, 0x8: u32 id, 0xc: u32 size (version > 24) |

`BigFile` holds its `scimitar::File` at `+0x22c`; a `File` is just a file descriptor
at offset 0.
