#include "emit.h"

#include <cxxabi.h>

#include <cctype>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>

#include "macho.h"

namespace recomp {

namespace {

// Flag bits tracked for liveness. AF is not modelled.
enum : uint8_t { CF = 1, PF = 2, ZF = 4, SF = 8, OF = 16, ALL = 31 };

[[noreturn]] void die(const char* f, ...) {
    va_list ap;
    va_start(ap, f);
    std::fputs("scimitar-recomp: ", stderr);
    std::vfprintf(stderr, f, ap);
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

// `as_width` sizes immediates by the instruction's operand width: an encoded
// imm8 is sign-extended (Zydis already did so in value.u) and must not be cut
// back to 8 bits.
std::string read(const ZydisDecodedOperand& op, unsigned as_width = 0) {
    const unsigned w =
        op.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && as_width ? as_width : op.size;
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
            return fmt("%s = (%s & ~0xff00u) | ((uint32_t)(uint8_t)(%s) << 8);", r, r,
                       v.c_str());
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

// ---- flag effects ----

void flag_effects(Insn& i) {
    const auto m = i.in.mnemonic;
    Cond c;
    if (condition(m, &c)) {
        i.use = c.use;
        return;
    }
    switch (i.xfer) {
    case Xfer::Call:
    case Xfer::CallImport:
    case Xfer::CallIndirect:
        // Flags are not preserved across calls; nothing may read them after.
        i.def = ALL;
        return;
    default:
        break;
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
        // count kills earlier flag values; a register count only may write them.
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

// ---- one instruction ----

class Emitter {
public:
    Emitter(std::string* out, const Image* image, EmitResult* res)
        : out_(out), image_(image), res_(res) {}

    void line(const std::string& s) { *out_ += "        " + s + "\n"; }

    void szp(unsigned w, uint8_t want, const char* indent = "") {
        if (want & ZF) line(fmt("%szf = r == 0;", indent));
        if (want & SF) line(fmt("%ssf = (r >> %u) & 1;", indent, w - 1));
        if (want & PF) line(fmt("%spf = parity(r);", indent));
    }

    void push_return(const Insn& i) {
        line("c.esp -= 4;");
        line(fmt("wr32(M, c.esp, 0x%08xu);", i.addr + i.in.length));
    }

    // C++ call expression for a direct call/jump target (function or stub).
    std::string callee(uint32_t target, bool via_stub) {
        if (via_stub) {
            if (!image_) die("import call without an image");
            const Import& imp = image_->stubs().at(target);
            if (!imp.internal) {
                res_->imports.insert(imp.name);
                return import_symbol(imp.name) + "(c);";
            }
            target = imp.internal;
        }
        res_->callees.insert(target);
        return func_symbol(target) + "(c);";
    }

    void insn(const Insn& i) {
        const auto m = i.in.mnemonic;
        const auto* o = i.ops;
        const unsigned n = i.in.operand_count_visible;
        const uint8_t want = (i.def | i.may_def) & i.live_out;
        const unsigned w = n ? o[0].size : 32;
        const char* T = n && o[0].size ? ctype(o[0].size) : "uint32_t";
        Cond cond;

        switch (i.xfer) {
        case Xfer::CallNext:
            push_return(i);
            return;
        case Xfer::Call:
        case Xfer::CallImport:
            push_return(i);
            line(callee(i.target, i.xfer == Xfer::CallImport));
            return;
        case Xfer::CallIndirect:
            line(fmt("uint32_t t = %s;", read(o[0], 32).c_str()));
            push_return(i);
            line("call_indirect(c, t);");
            return;
        case Xfer::TailCall:
        case Xfer::TailImport:
            line(callee(i.target, i.xfer == Xfer::TailImport));
            line("return;");
            return;
        case Xfer::JumpIndirect:
            die("indirect jumps are not supported yet (%08x: %s)", i.addr, i.text.c_str());
        default:
            break;
        }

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
            line(fmt("%s r = (%s)(%s %c %s);", T, T, read(o[0]).c_str(), op,
                     read(o[1], w).c_str()));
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
                if (want & (CF | OF))
                    line(fmt("    cf = n <= %u ? ((uint32_t)a >> (%u - n)) & 1 : 0;", w, w));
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
            szp(w, want, "    ");
            line("}");
            return;
        }
        default:
            break;
        }
        if (condition(m, &cond)) {
            if (is_jcc(m)) {
                const std::string e = cond.expr[0] == '(' ? cond.expr : fmt("(%s)", cond.expr);
                line(fmt("if %s goto L_%08x;", e.c_str(), i.target));
            } else {
                line(write(o[0], fmt("%s ? 1 : 0", cond.expr)));
            }
            return;
        }
        die("unsupported instruction at %08x: %s", i.addr, i.text.c_str());
    }

private:
    std::string* out_;
    const Image* image_;
    EmitResult* res_;
};

bool is_call(Xfer x) {
    return x == Xfer::Call || x == Xfer::CallImport || x == Xfer::CallIndirect;
}

}  // namespace

std::string func_symbol(uint32_t addr) { return fmt("f_%08x", addr); }

std::string import_symbol(const std::string& dyld_name) {
    std::string s = "imp_";
    bool last_us = true;  // collapse runs of non-identifier characters to one '_'
    for (char ch : dyld_name) {
        const bool ok = std::isalnum(static_cast<unsigned char>(ch));
        if (ok) s += ch;
        else if (!last_us) s += '_';
        last_us = !ok;
    }
    if (s.back() == '_') s.pop_back();
    return s;
}

std::string demangle(const std::string& name) {
    const char* n = name.c_str();
    if (n[0] == '_') n++;  // Mach-O adds a leading underscore
    int status = 0;
    char* d = abi::__cxa_demangle(n, nullptr, nullptr, &status);
    std::string out = status == 0 && d ? d : n;
    std::free(d);
    return out;
}

EmitResult emit_function(DecodedFunction& fn, const std::string& cname, const Image* image,
                         const std::string& comment) {
    if (!fn.errors.empty()) die("%s: %s", cname.c_str(), fn.errors.front().c_str());
    for (auto& [a, i] : fn.insns) flag_effects(i);

    // Backward flag liveness to a fixed point. Flags are dead after ret, tail
    // calls, and calls (callers never read flags a callee left behind).
    auto live_in = [&](uint32_t s) -> uint8_t {
        auto it = fn.insns.find(s);
        if (it == fn.insns.end()) return 0;
        return it->second.use | (it->second.live_out & ~it->second.def);
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (auto it = fn.insns.rbegin(); it != fn.insns.rend(); ++it) {
            Insn& i = it->second;
            uint8_t live = 0;
            if (i.falls_through) live |= live_in(i.addr + i.in.length);
            if (i.xfer == Xfer::Jump || i.xfer == Xfer::CondJump) live |= live_in(i.target);
            if (live != i.live_out) {
                i.live_out = live;
                changed = true;
            }
        }
    }
    const Insn& entry = fn.insns.at(fn.start);
    const uint8_t live_at_entry = entry.use | (entry.live_out & ~entry.def);

    EmitResult res;
    std::string body;
    Emitter em(&body, image, &res);
    std::set<uint32_t> jumped_to;
    for (auto& [a, i] : fn.insns)
        if (i.xfer == Xfer::Jump || i.xfer == Xfer::CondJump) jumped_to.insert(i.target);
    for (auto& [a, i] : fn.insns) {
        if (jumped_to.count(a)) body += fmt("L_%08x:\n", a);
        body += fmt("    // %08x: %s\n    {\n", a, i.text.c_str());
        em.insn(i);
        if (is_call(i.xfer) && i.falls_through && !fn.insns.count(a + i.in.length))
            em.line(fmt("fatal(\"returned from a noreturn call at %08x\");", a));
        body += "    }\n";
        for (uint8_t b = 1; b <= OF; b <<= 1) {
            if (i.def & b && !is_call(i.xfer)) res.flag_writes++;
            if (i.def & b & i.live_out && !is_call(i.xfer)) res.flag_writes_kept++;
        }
    }

    std::string& out = res.code;
    if (!comment.empty()) out += "// " + comment + "\n";
    out += fmt("void %s(scimitar::Context& c) {\n", cname.c_str());
    out += "    using namespace scimitar;\n    using namespace scimitar::ops;\n";
    out += "    uint8_t* const M = c.mem->base();\n";
    out += "    [[maybe_unused]] bool cf = false, pf = false, zf = false, sf = false, of = false;\n";
    if (live_at_entry) out += "    // NOTE: flags read before being set; they start as false.\n";
    out += body;
    out += "}\n";
    return res;
}

}  // namespace recomp
