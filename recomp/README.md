# recomp

`scimitar-recomp` translates one i386 function into one C++ function:

```bash
build/scimitar-recomp --bin CODE.bin --addr 0xADDR --name NAME --out OUT.cpp
```

## How it works (v1)

- Decodes with Zydis, following control flow from the entry point (padding and
  data after the function are never treated as code). Overlapping instructions and
  branches leaving the function are errors.
- Emits `void NAME(scimitar::Context& c)`: registers live in `c`, guest memory is
  reached through `M = c.mem->base()` with `rd8/16/32` and `wr8/16/32`
  (`runtime/include/scimitar/guest_ops.h`), branch targets become `goto` labels.
- Condition flags (CF, PF, ZF, SF, OF) are local booleans. A backward liveness pass
  keeps only flag computations a later instruction can read; flags are assumed
  dead across `ret`. Shifts by a register count only *may* write flags (count 0
  leaves them unchanged), so they never hide an earlier value.
- Immediates are sized by the instruction's operand width (an encoded imm8 is
  sign-extended), not by their encoded size.
- Each emitted block carries the original instruction as a comment.

Supported: `mov movzx movsx lea push pop leave ret jmp`, all `jcc`/`setcc`,
`add adc sub sbb cmp and or xor test inc dec neg not shl shr sar`, `nop` forms.
Not yet: calls, indirect jumps (switch tables), string instructions, x87, SSE.
Anything unsupported stops the translator with an error.

## Results so far

| Function | Instructions | Flag writes kept | Result |
|---|---|---|---|
| `lzo1x_decompress_safe` (AC2) | 431 reachable | 89 of 749 | 286/286 vectors identical to the original x86 |

The one bug found by the tests so far: sign-extended imm8 operands were truncated
to 8 bits (`and $-4, %eax` became `& 0xfc`), affecting 24 damaged-input cases.
