# recomp

## Tools

```bash
# One self-contained function from raw bytes (fixtures):
build/scimitar-recomp --bin CODE.bin --addr 0xADDR --name NAME --out OUT.cpp

# Functions from the game executable plus everything they call:
build/scimitar-recomp --image scimitar_sf --root SYMBOL... [--override SYMBOL]... --out OUT.cpp

# Call closure report (what translating some functions would involve):
build/scimitar-analyze scimitar_sf ROOT_SYMBOL... [--stop NAME_OR_PREFIX]... [--list]
```

Image-mode output contains translated game code: it goes to `build/gen/`, never to git.

## How it works

- `macho.cpp` reads the i386 Mach-O: sections, function extents from the symbol
  table, import stubs and pointer slots from the indirect symbol table (stubs bound
  to the image's own weak definitions resolve to those functions).
- `flow.cpp` decodes a function with Zydis by following control flow from its
  entry, and classifies each transfer: internal jump, tail call, call, import call,
  `call next` (PIC base), indirect call, indirect jump. The compiler emits nothing
  after calls that never return, so falling into the next function right after a
  call ends the function quietly.
- `emit.cpp` emits `void f_XXXXXXXX(scimitar::Context& c)` per function:
  - registers in `c`, guest memory via `M = c.mem->base()` and `rd*/wr*`;
  - internal branches as `goto`;
  - calls push the real return address on the guest stack, then call `f_target(c)`;
    the callee's `ret` pops it. Tail calls become `f_target(c); return;`;
  - import calls go to `scimitar::imports::imp_*` shims (platform layer);
  - indirect calls go through `call_indirect`, which looks up the registry of
    translated functions (each generated file registers its functions);
  - flags are local booleans kept only where a later instruction reads them;
    calls clobber flags; immediates are sized by the operand width.
- Each emitted block carries the original instruction as a comment.

Supported: `mov movzx movsx lea push pop leave ret jmp call`, all `jcc`/`setcc`,
`add adc sub sbb cmp and or xor test inc dec neg not shl shr sar`, `nop` forms.
Not yet: indirect jumps (switch tables), `mul`/`imul`, `cmov`, string instructions,
x87, SSE, `lock`. Anything unsupported stops the translator with an error.

## Results so far

| Code | Functions / instructions | Result |
|---|---|---|
| `lzo1x_decompress_safe` fixture | 1 / 431 | 286/286 vectors identical to the original x86 |
| AC2 forge readers (`tests/forge`) | 10 / 486, imports `read`, `lseek` | identical to the original x86 on the real `DataMAC.forge` |
