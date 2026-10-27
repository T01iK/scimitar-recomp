#include "flow.h"

#include <cstdio>

#include "macho.h"

namespace recomp {

bool is_jcc(ZydisMnemonic m) {
    switch (m) {
    case ZYDIS_MNEMONIC_JO: case ZYDIS_MNEMONIC_JNO: case ZYDIS_MNEMONIC_JB:
    case ZYDIS_MNEMONIC_JNB: case ZYDIS_MNEMONIC_JZ: case ZYDIS_MNEMONIC_JNZ:
    case ZYDIS_MNEMONIC_JBE: case ZYDIS_MNEMONIC_JNBE: case ZYDIS_MNEMONIC_JS:
    case ZYDIS_MNEMONIC_JNS: case ZYDIS_MNEMONIC_JP: case ZYDIS_MNEMONIC_JNP:
    case ZYDIS_MNEMONIC_JL: case ZYDIS_MNEMONIC_JNL: case ZYDIS_MNEMONIC_JLE:
    case ZYDIS_MNEMONIC_JNLE:
        return true;
    default:
        return false;
    }
}

bool supported_mnemonic(ZydisMnemonic m) {
    if (is_jcc(m)) return true;
    if (m >= ZYDIS_MNEMONIC_CMOVB && m <= ZYDIS_MNEMONIC_CMOVZ) return true;
    if (m == ZYDIS_MNEMONIC_MUL || m == ZYDIS_MNEMONIC_IMUL) return true;
    if (m == ZYDIS_MNEMONIC_DIV || m == ZYDIS_MNEMONIC_IDIV) return true;
    switch (m) {
    case ZYDIS_MNEMONIC_SETO: case ZYDIS_MNEMONIC_SETNO: case ZYDIS_MNEMONIC_SETB:
    case ZYDIS_MNEMONIC_SETNB: case ZYDIS_MNEMONIC_SETZ: case ZYDIS_MNEMONIC_SETNZ:
    case ZYDIS_MNEMONIC_SETBE: case ZYDIS_MNEMONIC_SETNBE: case ZYDIS_MNEMONIC_SETS:
    case ZYDIS_MNEMONIC_SETNS: case ZYDIS_MNEMONIC_SETP: case ZYDIS_MNEMONIC_SETNP:
    case ZYDIS_MNEMONIC_SETL: case ZYDIS_MNEMONIC_SETNL: case ZYDIS_MNEMONIC_SETLE:
    case ZYDIS_MNEMONIC_SETNLE:
    case ZYDIS_MNEMONIC_NOP: case ZYDIS_MNEMONIC_MOV: case ZYDIS_MNEMONIC_MOVZX:
    case ZYDIS_MNEMONIC_MOVSX: case ZYDIS_MNEMONIC_LEA: case ZYDIS_MNEMONIC_PUSH:
    case ZYDIS_MNEMONIC_POP: case ZYDIS_MNEMONIC_LEAVE: case ZYDIS_MNEMONIC_RET:
    case ZYDIS_MNEMONIC_JMP: case ZYDIS_MNEMONIC_CALL: case ZYDIS_MNEMONIC_NOT:
    case ZYDIS_MNEMONIC_ADD: case ZYDIS_MNEMONIC_ADC: case ZYDIS_MNEMONIC_SUB:
    case ZYDIS_MNEMONIC_SBB: case ZYDIS_MNEMONIC_CMP: case ZYDIS_MNEMONIC_AND:
    case ZYDIS_MNEMONIC_OR: case ZYDIS_MNEMONIC_XOR: case ZYDIS_MNEMONIC_TEST:
    case ZYDIS_MNEMONIC_INC: case ZYDIS_MNEMONIC_DEC: case ZYDIS_MNEMONIC_NEG:
    case ZYDIS_MNEMONIC_SHL: case ZYDIS_MNEMONIC_SHR: case ZYDIS_MNEMONIC_SAR:
        return true;
    default:
        return false;
    }
}

namespace {

std::string fmt_err(const char* f, uint32_t a, const char* s = "") {
    char buf[256];
    std::snprintf(buf, sizeof buf, f, a, s);
    return buf;
}

}  // namespace

DecodedFunction decode_function(const uint8_t* code, uint32_t start, uint32_t end,
                                const Image* image) {
    DecodedFunction fn;
    fn.start = start;
    fn.end = end;
    fn.labels.insert(start);

    ZydisDecoder dec;
    ZydisDecoderInit(&dec, kMode, ZYDIS_STACK_WIDTH_32);
    ZydisFormatter att;
    ZydisFormatterInit(&att, ZYDIS_FORMATTER_STYLE_ATT);

    std::vector<uint32_t> work{start};
    while (!work.empty()) {
        uint32_t a = work.back();
        work.pop_back();
        bool after_call = false;
        while (!fn.insns.count(a)) {
            if (a < start || a >= end) {
                // The compiler emits nothing after a call that never returns
                // (abort, __cxa_throw...), so the next function follows directly.
                if (!after_call)
                    fn.errors.push_back(fmt_err("falls out of the function at %08x", a));
                break;
            }
            Insn i;
            i.addr = a;
            if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&dec, code + (a - start), end - a, &i.in,
                                                     i.ops))) {
                fn.errors.push_back(fmt_err("cannot decode at %08x", a));
                break;
            }
            char text[160];
            ZydisFormatterFormatInstruction(&att, &i.in, i.ops, i.in.operand_count_visible, text,
                                            sizeof text, a, nullptr);
            i.text = text;
            const auto m = i.in.mnemonic;
            const uint32_t next = a + i.in.length;
            const bool direct = i.in.operand_count_visible > 0 &&
                                i.ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE &&
                                i.ops[0].imm.is_relative;
            uint32_t t = 0;
            if (direct) {
                ZyanU64 abs;
                ZydisCalcAbsoluteAddress(&i.in, &i.ops[0], a, &abs);
                t = static_cast<uint32_t>(abs);
            }
            const bool inside = t >= start && t < end;
            const bool is_stub = image && image->stubs().count(t);
            const bool is_func = image && image->function_at(t);

            if (m == ZYDIS_MNEMONIC_RET) {
                i.xfer = Xfer::Ret;
                i.falls_through = false;
            } else if (m == ZYDIS_MNEMONIC_CALL) {
                if (!direct) i.xfer = Xfer::CallIndirect;
                else if (t == next) i.xfer = Xfer::CallNext;
                else if (is_stub) i.xfer = Xfer::CallImport;
                else if (is_func) i.xfer = Xfer::Call;
                else fn.errors.push_back(fmt_err("call to a non-function address at %08x", a));
                i.target = t;
            } else if (m == ZYDIS_MNEMONIC_JMP || is_jcc(m)) {
                const bool cond = m != ZYDIS_MNEMONIC_JMP;
                i.target = t;
                i.falls_through = cond;
                if (!direct) {
                    i.xfer = Xfer::JumpIndirect;
                } else if (inside) {
                    i.xfer = cond ? Xfer::CondJump : Xfer::Jump;
                    fn.labels.insert(t);
                    work.push_back(t);
                } else if (!cond && is_stub) {
                    i.xfer = Xfer::TailImport;
                } else if (!cond && is_func) {
                    i.xfer = Xfer::TailCall;
                } else {
                    fn.errors.push_back(fmt_err("branch leaves the function at %08x", a));
                }
            }
            for (unsigned k = 0; k < i.in.operand_count_visible; k++) {
                const auto& op = i.ops[k];
                if (op.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && !op.imm.is_relative &&
                    op.imm.value.u >= 0x1000 && op.imm.value.u <= 0xffffffffu)
                    fn.refs.insert(static_cast<uint32_t>(op.imm.value.u));
                if (op.type == ZYDIS_OPERAND_TYPE_MEMORY && op.mem.disp.value >= 0x1000)
                    fn.refs.insert(static_cast<uint32_t>(op.mem.disp.value));
            }
            if (!supported_mnemonic(m))
                fn.errors.push_back(fmt_err("unsupported instruction at %08x: %s", a, text));
            const bool ft = i.falls_through;
            after_call = m == ZYDIS_MNEMONIC_CALL && i.xfer != Xfer::CallNext;
            fn.insns[a] = i;
            if (!ft) break;
            a = next;
        }
    }
    uint32_t prev_end = 0;
    for (auto& [a, i] : fn.insns) {
        if (a < prev_end) fn.errors.push_back(fmt_err("overlapping instructions at %08x", a));
        prev_end = a + i.in.length;
    }
    return fn;
}

}  // namespace recomp
