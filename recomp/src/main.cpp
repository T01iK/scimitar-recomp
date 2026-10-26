// scimitar-recomp: translates one i386 function into a C++ function.
//
//   scimitar-recomp --bin CODE.bin --addr 0xADDR --name NAME --out OUT.cpp
//
// CODE.bin holds the function's bytes as loaded at ADDR. Control flow is followed
// from the entry point; every reachable instruction becomes a block of C++ that
// operates on a scimitar::Context and guest memory. Condition flags are local
// booleans, computed only where a later instruction can read them.
//
// v1 scope: integer instructions, direct branches, no calls, no indirect jumps.
// Anything outside that is reported as an error rather than guessed.

#include <Zydis/Zydis.h>

#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

constexpr ZydisMachineMode kMode = ZYDIS_MACHINE_MODE_LEGACY_32;

// Flag bits tracked for liveness. AF is not modelled (nothing here reads it).
enum : uint8_t { CF = 1, PF = 2, ZF = 4, SF = 8, OF = 16, ALL = 31 };

[[noreturn]] void die(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::fputs("scimitar-recomp: ", stderr);
    std::vfprintf(stderr, fmt, ap);
    std::fputc('\n', stderr);
    va_end(ap);
    std::exit(1);
}

std::string fmt(const char* f, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

struct Insn {
    uint32_t addr = 0;
    ZydisDecodedInstruction in{};
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT]{};
    std::string text;
    uint32_t target = 0;      // branch target, if any
    bool has_target = false;
    bool falls_through = true;
    uint8_t use = 0, def = 0, live_out = 0;
    uint8_t may_def = 0;  // flags written only sometimes (shift by a register count)
};

// ---- conditions ----

struct Cond {
    const char* expr;
    uint8_t use;
};

bool condition(ZydisMnemonic m, Cond* out) {
    switch (m) {
#define C(J, S, E, U) \
    case ZYDIS_MNEMONIC_##J: \
    case ZYDIS_MNEMONIC_##S: *out = {E, U}; return true;
        C(JO, SETO, "of", OF)
        C(JNO, SETNO, "!of", OF)
        C(JB, SETB, "cf", CF)
        C(JNB, SETNB, "!cf", CF)
        C(JZ, SETZ, "zf", ZF)
        C(JNZ, SETNZ, "!zf", ZF)
        C(JBE, SETBE, "(cf || zf)", CF | ZF)
        C(JNBE, SETNBE, "(!cf && !zf)", CF | ZF)
        C(JS, SETS, "sf", SF)
        C(JNS, SETNS, "!sf", SF)
        C(JP, SETP, "pf", PF)
        C(JNP, SETNP, "!pf", PF)
        C(JL, SETL, "(sf != of)", SF | OF)
        C(JNL, SETNL, "(sf == of)", SF | OF)
        C(JLE, SETLE, "(zf || sf != of)", ZF | SF | OF)
        C(JNLE, SETNLE, "(!zf && sf == of)", ZF | SF | OF)
#undef C
    default:
        return false;
    }
}

bool is_jcc(ZydisMnemonic m) {
    Cond c;
    return condition(m, &c) && ZydisMnemonicGetString(m)[0] == 'j';
}

// ---- operands ----

const char* reg_field(ZydisRegister r) {
    switch (ZydisRegisterGetLargestEnclosing(kMode, r)) {
    case ZYDIS_REGISTER_EAX: return "c.eax";
    case ZYDIS_REGISTER_ECX: return "c.ecx";
    case ZYDIS_REGISTER_EDX: return "c.edx";
    case ZYDIS_REGISTER_EBX: return "c.ebx";
    case ZYDIS_REGISTER_ESP: return "c.esp";
    case ZYDIS_REGISTER_EBP: return "c.ebp";
    case ZYDIS_REGISTER_ESI: return "c.esi";
    case ZYDIS_REGISTER_EDI: return "c.edi";
    default: die("unsupported register %s", ZydisRegisterGetString(r));
    }
}

bool is_high8(ZydisRegister r) {
    return r == ZYDIS_REGISTER_AH || r == ZYDIS_REGISTER_CH || r == ZYDIS_REGISTER_DH ||
           r == ZYDIS_REGISTER_BH;
}

const char* ctype(unsigned bits) {
    switch (bits) {
    case 8: return "uint8_t";
    case 16: return "uint16_t";
    case 32: return "uint32_t";
    default: die("unsupported operand width %u", bits);
    }
}

std::string ea(const ZydisDecodedOperand& op) {
    const auto& m = op.mem;
    if (m.segment != ZYDIS_REGISTER_DS && m.segment != ZYDIS_REGISTER_SS &&
        m.segment != ZYDIS_REGISTER_ES && m.segment != ZYDIS_REGISTER_NONE)
        die("unsupported segment %s", ZydisRegisterGetString(m.segment));
    std::string e;
    if (m.base != ZYDIS_REGISTER_NONE) e += reg_field(m.base);
    if (m.index != ZYDIS_REGISTER_NONE) {
        if (!e.empty()) e += " + ";
        e += reg_field(m.index);
        if (m.scale > 1) e += fmt(" * %u", m.scale);
    }
    const uint32_t disp = static_cast<uint32_t>(m.disp.value);
    if (disp || e.empty()) {
        if (!e.empty()) e += " + ";
        e += fmt("0x%" PRIx32 "u", disp);
    }
    return "(uint32_t)(" + e + ")";
}

// `as_width` sizes immediates by the instruction's operand width: an encoded imm8
// is sign-extended (Zydis already did so in value.u) and must not be cut back
// to 8 bits.
std::string read(const ZydisDecodedOperand& op, unsigned as_width = 0) {
    const unsigned w = op.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && as_width ? as_width : op.size;
    switch (op.type) {
    case ZYDIS_OPERAND_TYPE_REGISTER:
        if (is_high8(op.reg.value)) return fmt("(uint8_t)(%s >> 8)", reg_field(op.reg.value));
        if (w == 32) return reg_field(op.reg.value);
        return fmt("(%s)%s", ctype(w), reg_field(op.reg.value));
    case ZYDIS_OPERAND_TYPE_MEMORY:
        return fmt("rd%u(M, %s)", w, ea(op).c_str());
    case ZYDIS_OPERAND_TYPE_IMMEDIATE: {
        const uint64_t mask = w == 32 ? 0xffffffffull : (1ull << w) - 1;
        return fmt("(%s)0x%" PRIx64 "u", ctype(w), op.imm.value.u & mask);
    }
    default:
        die("unsupported operand type %d", op.type);
    }
}

std::string write(const ZydisDecodedOperand& op, const std::string& v) {
    const unsigned w = op.size;
    switch (op.type) {
    case ZYDIS_OPERAND_TYPE_REGISTER: {
        const char* r = reg_field(op.reg.value);
        if (is_high8(op.reg.value))
            return fmt("%s = (%s & ~0xff00u) | ((uint32_t)(uint8_t)(%s) << 8);", r, r, v.c_str());
        if (w == 8) return fmt("%s = (%s & ~0xffu) | (uint8_t)(%s);", r, r, v.c_str());
        if (w == 16) return fmt("%s = (%s & ~0xffffu) | (uint16_t)(%s);", r, r, v.c_str());
        return fmt("%s = %s;", r, v.c_str());
    }
    case ZYDIS_OPERAND_TYPE_MEMORY:
        return fmt("wr%u(M, %s, %s);", w, ea(op).c_str(), v.c_str());
    default:
        die("cannot write to operand type %d", op.type);
    }
}

// ---- translation of one instruction ----

class Emitter {
public:
    explicit Emitter(std::string* out) : out_(out) {}

    void line(const std::string& s) { *out_ += "        " + s + "\n"; }

    // Flags from a result `r` of width w: only those in `want`.
    void szp(unsigned w, uint8_t want) {
        if (want & ZF) line("zf = r == 0;");
        if (want & SF) line(fmt("sf = (r >> %u) & 1;", w - 1));
        if (want & PF) line("pf = parity(r);");
    }

    void insn(const Insn& i, std::map<uint32_t, bool>& labels_used) {
        const auto m = i.in.mnemonic;
        const auto* o = i.ops;
        const unsigned n = i.in.operand_count_visible;
        const uint8_t want = (i.def | i.may_def) & i.live_out;
        const unsigned w = n ? o[0].size : 32;
        const char* T = n && o[0].size ? ctype(o[0].size) : "uint32_t";
        Cond cond;

        switch (m) {
        case ZYDIS_MNEMONIC_NOP:
            return;
        case ZYDIS_MNEMONIC_MOV:
            line(write(o[0], read(o[1], w)));
            return;
        case ZYDIS_MNEMONIC_MOVZX:
            line(write(o[0], fmt("(%s)%s", T, read(o[1]).c_str())));
            return;
        case ZYDIS_MNEMONIC_MOVSX: {
            const char* S = o[1].size == 8 ? "int8_t" : "int16_t";
            line(write(o[0], fmt("(%s)(int32_t)(%s)%s", T, S, read(o[1]).c_str())));
            return;
        }
        case ZYDIS_MNEMONIC_LEA:
            line(write(o[0], ea(o[1])));
            return;
        case ZYDIS_MNEMONIC_PUSH:
            line(fmt("uint32_t v = %s;", read(o[0], 32).c_str()));
            line("c.esp -= 4;");
            line("wr32(M, c.esp, v);");
            return;
        case ZYDIS_MNEMONIC_POP:
            if (o[0].type != ZYDIS_OPERAND_TYPE_REGISTER) die("pop to memory unsupported");
            line("uint32_t v = rd32(M, c.esp);");
            line("c.esp += 4;");
            line(write(o[0], "v"));
            return;
        case ZYDIS_MNEMONIC_LEAVE:
            line("c.esp = c.ebp;");
            line("c.ebp = rd32(M, c.esp);");
            line("c.esp += 4;");
            return;
        case ZYDIS_MNEMONIC_RET:
            line(fmt("c.esp += %u;", 4 + (n ? (unsigned)o[0].imm.value.u : 0)));
            line("return;");
            return;
        case ZYDIS_MNEMONIC_JMP:
            line(fmt("goto L_%08x;", i.target));
            labels_used[i.target] = true;
            return;
        case ZYDIS_MNEMONIC_NOT:
            line(write(o[0], fmt("(%s)~%s", T, read(o[0]).c_str())));
            return;
        case ZYDIS_MNEMONIC_ADD:
        case ZYDIS_MNEMONIC_ADC:
        case ZYDIS_MNEMONIC_SUB:
        case ZYDIS_MNEMONIC_SBB:
        case ZYDIS_MNEMONIC_CMP: {
            const bool add = m == ZYDIS_MNEMONIC_ADD || m == ZYDIS_MNEMONIC_ADC;
            const bool carry_in = m == ZYDIS_MNEMONIC_ADC || m == ZYDIS_MNEMONIC_SBB;
            line(fmt("%s a = %s;", T, read(o[0]).c_str()));
            line(fmt("%s b = %s;", T, read(o[1], w).c_str()));
            line(fmt("uint32_t ci = %s;", carry_in ? "cf" : "0"));
            line(fmt("%s r = (%s)(a %c b %c ci);", T, T, add ? '+' : '-', add ? '+' : '-'));
            if (m != ZYDIS_MNEMONIC_CMP) line(write(o[0], "r"));
            if (want & CF)
                line(add ? fmt("cf = (((uint64_t)a + b + ci) >> %u) & 1;", w)
                         : "cf = (uint64_t)a < (uint64_t)b + ci;");
            if (want & OF)
                line(add ? fmt("of = (((a ^ r) & (b ^ r)) >> %u) & 1;", w - 1)
                         : fmt("of = (((a ^ b) & (a ^ r)) >> %u) & 1;", w - 1));
            szp(w, want);
            return;
        }
        case ZYDIS_MNEMONIC_AND:
        case ZYDIS_MNEMONIC_OR:
        case ZYDIS_MNEMONIC_XOR:
        case ZYDIS_MNEMONIC_TEST: {
            const char op = m == ZYDIS_MNEMONIC_OR ? '|' : m == ZYDIS_MNEMONIC_XOR ? '^' : '&';
            line(fmt("%s r = (%s)(%s %c %s);", T, T, read(o[0]).c_str(), op, read(o[1], w).c_str()));
            if (m != ZYDIS_MNEMONIC_TEST) line(write(o[0], "r"));
            if (want & CF) line("cf = false;");
            if (want & OF) line("of = false;");
            szp(w, want);
            return;
        }
        case ZYDIS_MNEMONIC_INC:
        case ZYDIS_MNEMONIC_DEC: {
            const bool inc = m == ZYDIS_MNEMONIC_INC;
            line(fmt("%s a = %s;", T, read(o[0]).c_str()));
            line(fmt("%s r = (%s)(a %c 1);", T, T, inc ? '+' : '-'));
            line(write(o[0], "r"));
            if (want & OF)
                line(fmt("of = %s == (%s)0x%xu;", inc ? "r" : "a", T, 1u << (w - 1)));
            szp(w, want);
            return;
        }
        case ZYDIS_MNEMONIC_NEG:
            line(fmt("%s a = %s;", T, read(o[0]).c_str()));
            line(fmt("%s r = (%s)(0u - a);", T, T));
            line(write(o[0], "r"));
            if (want & CF) line("cf = a != 0;");
            if (want & OF) line(fmt("of = a == (%s)0x%xu;", T, 1u << (w - 1)));
            szp(w, want);
            return;
        case ZYDIS_MNEMONIC_SHL:
        case ZYDIS_MNEMONIC_SHR:
        case ZYDIS_MNEMONIC_SAR: {
            line(fmt("%s a = %s;", T, read(o[0]).c_str()));
            line(fmt("uint32_t n = (uint32_t)%s & 31;", read(o[1]).c_str()));
            line("if (n) {");
            if (m == ZYDIS_MNEMONIC_SHL) {
                line(fmt("    %s r = (%s)((uint32_t)a << n);", T, T));
                if (want & (CF | OF)) line(fmt("    cf = n <= %u ? ((uint32_t)a >> (%u - n)) & 1 : 0;", w, w));
                if (want & OF) line(fmt("    of = ((r >> %u) & 1) ^ cf;", w - 1));
            } else if (m == ZYDIS_MNEMONIC_SHR) {
                line(fmt("    %s r = (%s)((uint32_t)a >> n);", T, T));
                if (want & CF) line("    cf = ((uint32_t)a >> (n - 1)) & 1;");
                if (want & OF) line(fmt("    of = (a >> %u) & 1;", w - 1));
            } else {
                const char* S = w == 8 ? "int8_t" : w == 16 ? "int16_t" : "int32_t";
                line(fmt("    uint32_t k = n < %u ? n : %u;", w, w - 1));
                line(fmt("    %s r = (%s)((int32_t)(%s)a >> k);", T, T, S));
                if (want & CF)
                    line(fmt("    cf = ((int32_t)(%s)a >> (n - 1 < 31 ? n - 1 : 31)) & 1;", S));
                if (want & OF) line("    of = false;");
            }
            line("    " + write(o[0], "r"));
            if (want & ZF) line("    zf = r == 0;");
            if (want & SF) line(fmt("    sf = (r >> %u) & 1;", w - 1));
            if (want & PF) line("    pf = parity(r);");
            line("}");
            return;
        }
        default:
            break;
        }
        if (condition(m, &cond)) {
            if (is_jcc(m)) {
                line(fmt("if %s goto L_%08x;", cond.expr[0] == '(' ? cond.expr
                         : fmt("(%s)", cond.expr).c_str(), i.target));
                labels_used[i.target] = true;
            } else {
                line(write(o[0], fmt("%s ? 1 : 0", cond.expr)));
            }
            return;
        }
        die("unsupported instruction at %08x: %s", i.addr, i.text.c_str());
    }

private:
    std::string* out_;
};

// Flags each instruction reads (use) and fully defines (def).
void flag_effects(Insn& i) {
    const auto m = i.in.mnemonic;
    Cond c;
    if (condition(m, &c)) {
        i.use = c.use;
        return;
    }
    switch (m) {
    case ZYDIS_MNEMONIC_ADC:
    case ZYDIS_MNEMONIC_SBB:
        i.use = CF;
        i.def = ALL;
        return;
    case ZYDIS_MNEMONIC_ADD:
    case ZYDIS_MNEMONIC_SUB:
    case ZYDIS_MNEMONIC_CMP:
    case ZYDIS_MNEMONIC_AND:
    case ZYDIS_MNEMONIC_OR:
    case ZYDIS_MNEMONIC_XOR:
    case ZYDIS_MNEMONIC_TEST:
    case ZYDIS_MNEMONIC_NEG:
        i.def = ALL;
        return;
    case ZYDIS_MNEMONIC_INC:
    case ZYDIS_MNEMONIC_DEC:
        i.def = ALL & ~CF;  // CF is preserved
        return;
    case ZYDIS_MNEMONIC_SHL:
    case ZYDIS_MNEMONIC_SHR:
    case ZYDIS_MNEMONIC_SAR:
        // A zero count leaves every flag unchanged, so only a constant non-zero
        // count kills earlier flag values.
        if (i.ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
            if (i.ops[1].imm.value.u & 31) i.def = ALL;
        } else {
            i.may_def = ALL;
        }
        return;
    default:
        return;
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string bin, name, out_path;
    uint32_t base = 0;
    for (int k = 1; k + 1 < argc; k += 2) {
        std::string a = argv[k];
        if (a == "--bin") bin = argv[k + 1];
        else if (a == "--addr") base = (uint32_t)std::stoul(argv[k + 1], nullptr, 0);
        else if (a == "--name") name = argv[k + 1];
        else if (a == "--out") out_path = argv[k + 1];
        else die("unknown option %s", a.c_str());
    }
    if (bin.empty() || name.empty() || out_path.empty() || !base)
        die("usage: scimitar-recomp --bin CODE.bin --addr 0xADDR --name NAME --out OUT.cpp");

    std::ifstream f(bin, std::ios::binary);
    std::vector<uint8_t> code{std::istreambuf_iterator<char>(f), {}};
    if (code.empty()) die("cannot read %s", bin.c_str());
    const uint32_t end = base + (uint32_t)code.size();

    ZydisDecoder dec;
    ZydisDecoderInit(&dec, kMode, ZYDIS_STACK_WIDTH_32);
    ZydisFormatter att;
    ZydisFormatterInit(&att, ZYDIS_FORMATTER_STYLE_ATT);

    // Follow control flow from the entry point.
    std::map<uint32_t, Insn> insns;
    std::vector<uint32_t> work{base};
    std::set<uint32_t> targets{base};
    while (!work.empty()) {
        uint32_t a = work.back();
        work.pop_back();
        while (!insns.count(a)) {
            if (a < base || a >= end) die("control flow leaves the function at %08x", a);
            Insn i;
            i.addr = a;
            if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&dec, code.data() + (a - base), end - a,
                                                     &i.in, i.ops)))
                die("cannot decode at %08x", a);
            char text[128];
            ZydisFormatterFormatInstruction(&att, &i.in, i.ops, i.in.operand_count_visible, text,
                                            sizeof text, a, nullptr);
            i.text = text;
            const auto m = i.in.mnemonic;
            if (m == ZYDIS_MNEMONIC_CALL) die("calls are not supported yet (%08x)", a);
            if (m == ZYDIS_MNEMONIC_JMP || is_jcc(m)) {
                if (i.ops[0].type != ZYDIS_OPERAND_TYPE_IMMEDIATE)
                    die("indirect jumps are not supported yet (%08x: %s)", a, text);
                ZyanU64 t;
                ZydisCalcAbsoluteAddress(&i.in, &i.ops[0], a, &t);
                i.target = (uint32_t)t;
                i.has_target = true;
                targets.insert(i.target);
                work.push_back(i.target);
                i.falls_through = m != ZYDIS_MNEMONIC_JMP;
            }
            if (m == ZYDIS_MNEMONIC_RET) i.falls_through = false;
            flag_effects(i);
            const bool ft = i.falls_through;
            const uint32_t next = a + i.in.length;
            insns[a] = i;
            if (!ft) break;
            a = next;
        }
    }
    // Reject overlapping instructions (a jump into the middle of another one).
    uint32_t prev_end = 0;
    for (auto& [a, i] : insns) {
        if (a < prev_end) die("overlapping instructions at %08x", a);
        prev_end = a + i.in.length;
    }

    // Backward flag liveness to a fixed point.
    for (bool changed = true; changed;) {
        changed = false;
        for (auto it = insns.rbegin(); it != insns.rend(); ++it) {
            Insn& i = it->second;
            uint8_t live = 0;
            auto live_in = [&](uint32_t s) {
                const Insn& n = insns.at(s);
                return (uint8_t)(n.use | (n.live_out & ~n.def));
            };
            if (i.falls_through) live |= live_in(i.addr + i.in.length);
            if (i.has_target) live |= live_in(i.target);
            if (live != i.live_out) {
                i.live_out = live;
                changed = true;
            }
        }
    }
    const Insn& entry = insns.at(base);
    const uint8_t live_at_entry = entry.use | (entry.live_out & ~entry.def);

    // Emit.
    std::string body;
    std::map<uint32_t, bool> labels_used;
    Emitter em(&body);
    int flag_defs = 0, flag_defs_emitted = 0;
    for (auto& [a, i] : insns) {
        if (targets.count(a)) body += fmt("L_%08x:\n", a);
        body += fmt("    // %08x: %s\n    {\n", a, i.text.c_str());
        em.insn(i, labels_used);
        body += "    }\n";
        for (uint8_t b = 1; b <= OF; b <<= 1) {
            if (i.def & b) flag_defs++;
            if (i.def & b & i.live_out) flag_defs_emitted++;
        }
    }

    std::string out;
    out += fmt("// Generated by scimitar-recomp from %s (%zu bytes at 0x%08x). Do not edit.\n",
               bin.c_str(), code.size(), base);
    out += "#include \"scimitar/guest_ops.h\"\n\nnamespace generated {\n\n";
    out += fmt("void %s(scimitar::Context& c) {\n", name.c_str());
    out += "    using namespace scimitar::ops;\n";
    out += "    uint8_t* const M = c.mem->base();\n";
    out += "    [[maybe_unused]] bool cf = false, pf = false, zf = false, sf = false, of = false;\n";
    if (live_at_entry) out += "    // NOTE: flags read before being set; they start as false.\n";
    out += body;
    out += "}\n\n}  // namespace generated\n";
    // Labels that are never jumped to (only the entry) would trigger warnings.
    if (!labels_used.count(base)) {
        const std::string l = fmt("L_%08x:\n", base);
        out.erase(out.find(l), l.size());
    }

    std::ofstream(out_path) << out;
    std::fprintf(stderr,
                 "%s: %zu instructions, %zu branch targets, flag writes %d of %d kept by "
                 "liveness\n",
                 name.c_str(), insns.size(), targets.size(), flag_defs_emitted, flag_defs);
    return 0;
}
