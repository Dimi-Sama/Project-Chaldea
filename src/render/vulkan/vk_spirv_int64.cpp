/* 64-bit integers without shaderInt64: see vk_spirv_int64.h. */
#include "vk_spirv_int64.h"

#include <cstdlib>
#include <cstring>
#include <functional>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace fgovk {
namespace {
enum : uint32_t {
    OpUndef = 1, OpName = 5, OpMemberName = 6, OpExtInstImport = 11, OpExtInst = 12, OpMemoryModel = 14, OpCapability = 17,
    OpTypeVoid = 19, OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeMatrix = 24, OpTypeImage = 25,
    OpTypeArray = 28, OpTypeRuntimeArray = 29, OpTypeStruct = 30, OpTypePointer = 32, OpTypeFunction = 33, OpTypeForwardPointer = 39,
    OpConstant = 43, OpConstantComposite = 44, OpConstantNull = 46, OpSpecConstantTrue = 48, OpSpecConstantFalse = 49,
    OpSpecConstant = 50, OpSpecConstantComposite = 51, OpSpecConstantOp = 52,
    OpFunction = 54, OpFunctionParameter = 55, OpFunctionEnd = 56, OpFunctionCall = 57, OpVariable = 59, OpLoad = 61, OpStore = 62,
    OpCopyMemory = 63, OpCopyMemorySized = 64, OpAccessChain = 65, OpInBoundsAccessChain = 66, OpPtrAccessChain = 67,
    OpInBoundsPtrAccessChain = 70, OpDecorate = 71, OpMemberDecorate = 72,
    OpCompositeConstruct = 80, OpCompositeExtract = 81, OpCompositeInsert = 82, OpCopyObject = 83,
    OpConvertFToU = 109, OpConvertFToS = 110, OpConvertSToF = 111, OpConvertUToF = 112, OpUConvert = 113, OpSConvert = 114,
    OpConvertPtrToU = 117, OpConvertUToPtr = 120, OpBitcast = 124,
    OpSNegate = 126, OpFNegate = 127, OpIAdd = 128, OpISub = 130, OpIMul = 132, OpUMulExtended = 151,
    OpLogicalOr = 166, OpLogicalAnd = 167, OpSelect = 169, OpIEqual = 170, OpINotEqual = 171, OpUGreaterThan = 172,
    OpSGreaterThan = 173, OpUGreaterThanEqual = 174, OpSGreaterThanEqual = 175, OpULessThan = 176, OpSLessThan = 177,
    OpULessThanEqual = 178, OpSLessThanEqual = 179,
    OpShiftRightLogical = 194, OpShiftRightArithmetic = 195, OpShiftLeftLogical = 196, OpBitwiseOr = 197, OpBitwiseXor = 198,
    OpBitwiseAnd = 199, OpNot = 200, OpPhi = 245, OpReturnValue = 254, OpCopyLogical = 400,
    CapInt64 = 11, CapInt64Atomics = 12, CapInt64ImageEXT = 5016,
    GlslLdexp = 53, GlslFindUMsb = 75,
};
struct Ins { uint32_t op; std::vector<uint32_t> a; };  /* a: the operands (everything after the opcode word) */
[[noreturn]] void refuse(const std::string &why) { throw std::runtime_error(why); }

/* instructions that have no result type (their first operand, if any, is not a type id) */
bool no_result_type(uint32_t op) {
    if (op >= OpTypeVoid && op <= OpTypeForwardPointer) return true; /* type declarations: a result id only */
    switch (op) {
    case 0: case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 10: case 11: case 14: case 15: case 16: case 17:
    case 56: case 62: case 63: case 64: case 71: case 72: case 73: case 74: case 75: case 99: case 218: case 219: case 220:
    case 221: case 224: case 225: case 228: case 246: case 247: case 248: case 249: case 250: case 251: case 252: case 253:
    case 254: case 255: case 256: case 257: case 317: case 330: case 331: case 332: case 4416: case 5364: case 5365:
    case 5380: case 5632: case 5633:
        return true;
    default: return false;
    }
}
void pack_string(const std::string &s, std::vector<uint32_t> &out) {
    const size_t words = s.size() / 4 + 1;
    const size_t at = out.size();
    out.resize(at + words, 0);
    std::memcpy(&out[at], s.data(), s.size());
}

/* Ids are given out in the order of the emit / c / fresh calls. Arguments of a function call have no fixed order in C++, so two
   such calls are never arguments of the same one: every compiler, and the Rust version, writes the same module. */
struct Lowering {
    std::vector<Ins> in, out;
    uint32_t bound = 0;
    std::unordered_map<uint32_t, bool> x64;               /* 64-bit integer type id -> signed */
    std::unordered_map<uint32_t, uint32_t> value_type;    /* value id -> its type id (as declared, before lowering) */
    std::unordered_map<uint32_t, uint32_t> type_ins;      /* type id -> index in `in` */
    uint32_t u32 = 0, uv2 = 0, boolean = 0, mulst = 0, glsl = 0;
    bool have_u32 = false, have_uv2 = false, have_bool = false, have_glsl = false;
    std::map<uint32_t, uint32_t> u32_constants;           /* value -> constant id (declared before the first function) */
    std::unordered_map<uint32_t, uint32_t> function_type_alias;
    uint32_t psb_u32_pointer = 0;                         /* PhysicalStorageBuffer pointer to u32 (split stores), declared with the constants */
    bool split_stores = false;
    unsigned lowered = 0;
    std::map<uint32_t, unsigned> opcode_counts;

    uint32_t fresh() { return bound++; }
    bool is64_type(uint32_t t) const { return x64.count(t) != 0; }
    bool is64(uint32_t value) const { auto f = value_type.find(value); return f != value_type.end() && is64_type(f->second); }
    uint32_t sub(uint32_t t) const { return is64_type(t) ? uv2 : t; }
    const Ins *type_of_id(uint32_t t) const { auto f = type_ins.find(t); return f == type_ins.end() ? nullptr : &in[f->second]; }
    uint32_t width_of(uint32_t t) const { const Ins *d = type_of_id(t); return d && (d->op == OpTypeInt || d->op == OpTypeFloat) ? d->a[1] : 0; }
    bool is_u32(uint32_t t) const { const Ins *d = type_of_id(t); return d && d->op == OpTypeInt && d->a[1] == 32 && d->a[2] == 0; }
    bool is_int32(uint32_t t) const { const Ins *d = type_of_id(t); return d && d->op == OpTypeInt && d->a[1] == 32; }
    uint32_t c(uint32_t v) { auto f = u32_constants.find(v); if (f != u32_constants.end()) return f->second; return u32_constants[v] = fresh(); }

    /* ---- emission inside a function body */
    uint32_t emit(uint32_t op, uint32_t type, std::initializer_list<uint32_t> args, uint32_t result = 0) {
        if (!result) result = fresh();
        Ins i{op, {type, result}};
        i.a.insert(i.a.end(), args.begin(), args.end());
        out.push_back(std::move(i));
        return result;
    }
    uint32_t lo(uint32_t v) { return emit(OpCompositeExtract, u32, {v, 0}); }
    uint32_t hi(uint32_t v) { return emit(OpCompositeExtract, u32, {v, 1}); }
    uint32_t pair(uint32_t l, uint32_t h, uint32_t result = 0) { return emit(OpCompositeConstruct, uv2, {l, h}, result); }
    uint32_t sel(uint32_t cond, uint32_t a, uint32_t b, uint32_t type = 0) { return emit(OpSelect, type ? type : u32, {cond, a, b}); }
    uint32_t as_u32(uint32_t v) { const uint32_t t = value_type.count(v) ? value_type[v] : u32; return is_u32(t) ? v : emit(OpBitcast, u32, {v}); }
    /* 64-bit pieces as (low, high) word ids */
    void add64(uint32_t al, uint32_t ah, uint32_t bl, uint32_t bh, uint32_t &l, uint32_t &h) {
        l = emit(OpIAdd, u32, {al, bl});
        const uint32_t over = emit(OpULessThan, boolean, {l, al}), one = c(1), zero = c(0), carry = sel(over, one, zero);
        h = emit(OpIAdd, u32, {emit(OpIAdd, u32, {ah, bh}), carry});
    }
    void sub64(uint32_t al, uint32_t ah, uint32_t bl, uint32_t bh, uint32_t &l, uint32_t &h) {
        l = emit(OpISub, u32, {al, bl});
        const uint32_t under = emit(OpULessThan, boolean, {al, bl}), one = c(1), zero = c(0), borrow = sel(under, one, zero);
        h = emit(OpISub, u32, {emit(OpISub, u32, {ah, bh}), borrow});
    }
    /* unsigned 64-bit (l, h) to a 32-bit float, correctly rounded (round to nearest even, as the conversion of a 64-bit
       integer is): above 2^32 the value is shifted right until it fits 32 bits, with a sticky bit for every 1 shifted out
       (so the 32 -> 24 bit rounding of the conversion sees them), then scaled back exactly. */
    uint32_t u64_to_f32(uint32_t l, uint32_t h, uint32_t ftype) {
        const uint32_t small = emit(OpConvertUToF, ftype, {l});
        const uint32_t msb = emit(OpExtInst, u32, {glsl, GlslFindUMsb, h});
        const uint32_t n = emit(OpIAdd, u32, {msb, c(1)});                         /* 1..32 when h != 0 */
        const uint32_t n32 = emit(OpIEqual, boolean, {n, c(32)});
        const uint32_t hpart = emit(OpShiftLeftLogical, u32, {h, emit(OpISub, u32, {c(32), n})});
        const uint32_t zero = c(0), lpart = sel(n32, zero, emit(OpShiftRightLogical, u32, {l, n}));
        const uint32_t all = c(0xffffffffu), mask = sel(n32, all, emit(OpISub, u32, {emit(OpShiftLeftLogical, u32, {c(1), n}), c(1)}));
        const uint32_t lost = emit(OpINotEqual, boolean, {emit(OpBitwiseAnd, u32, {l, mask}), c(0)}), one = c(1), sticky = sel(lost, one, zero);
        const uint32_t kept = emit(OpBitwiseOr, u32, {emit(OpBitwiseOr, u32, {hpart, lpart}), sticky});
        const uint32_t big = emit(OpExtInst, ftype, {glsl, GlslLdexp, emit(OpConvertUToF, ftype, {kept}), n});
        return sel(emit(OpIEqual, boolean, {h, c(0)}), small, big, ftype);
    }

    void run(std::vector<uint32_t> &w, Int64Lowering &info) {
        if (w.size() < 5 || w[0] != 0x07230203u) refuse("not a SPIR-V module");
        bound = w[3];
        for (size_t i = 5; i < w.size();) {
            const uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu;
            if (!wc || i + wc > w.size()) refuse("malformed SPIR-V instruction");
            in.push_back({op, std::vector<uint32_t>(w.begin() + (long)i + 1, w.begin() + (long)(i + wc))});
            i += wc;
        }
        bool cap64 = false;
        for (size_t k = 0; k < in.size(); ++k) {
            const Ins &x = in[k];
            if (x.op == OpCapability && x.a[0] == CapInt64) cap64 = true;
            if (x.op == OpCapability && (x.a[0] == CapInt64Atomics || x.a[0] == CapInt64ImageEXT)) refuse("64-bit integer atomics / images cannot be lowered");
            if (x.op >= OpTypeVoid && x.op <= OpTypeForwardPointer && x.op != OpTypeForwardPointer) type_ins[x.a[0]] = (uint32_t)k;
            if (x.op == OpTypeInt && x.a[1] == 64) x64[x.a[0]] = x.a[2] != 0;
            if (x.op == OpTypeInt && x.a[1] == 32 && x.a[2] == 0) { u32 = x.a[0]; have_u32 = true; }
            if (x.op == OpTypeBool) { boolean = x.a[0]; have_bool = true; }
            if (x.op == OpExtInstImport) {
                std::string name(reinterpret_cast<const char *>(&x.a[1]), strnlen(reinterpret_cast<const char *>(&x.a[1]), (x.a.size() - 1) * 4));
                if (name == "GLSL.std.450") { glsl = x.a[0]; have_glsl = true; }
            }
            if (!no_result_type(x.op) && x.a.size() >= 2) value_type[x.a[1]] = x.a[0];
        }
        if (x64.empty()) {
            if (!cap64) return;
            /* the capability without a type: just drop it */
            std::vector<uint32_t> o(w.begin(), w.begin() + 5);
            for (auto &x : in) { if (x.op == OpCapability && x.a[0] == CapInt64) continue; o.push_back(((uint32_t)(x.a.size() + 1) << 16) | x.op); o.insert(o.end(), x.a.begin(), x.a.end()); }
            w.swap(o); info.changed = true; return;
        }
        info.changed = true;
        for (auto &x : in) if (x.op == OpTypeVector && x.a[2] == 2 && have_u32 && x.a[1] == u32) { uv2 = x.a[0]; have_uv2 = true; }
        /* what a 64-bit integer may be part of */
        std::unordered_map<uint32_t, bool> arrays64;
        for (auto &x : in) {
            if (x.op == OpTypeVector && is64_type(x.a[1])) refuse("vector of 64-bit integers");
            if (x.op == OpTypeMatrix && is64_type(x.a[1])) refuse("matrix of 64-bit integers");
            if (x.op == OpTypeImage && is64_type(x.a[1])) refuse("image of 64-bit integers");
            if ((x.op == OpTypeArray || x.op == OpTypeRuntimeArray) && (is64_type(x.a[1]) || arrays64.count(x.a[1])))
                arrays64[x.a[0]] = is64_type(x.a[1]) ? x64[x.a[1]] : arrays64[x.a[1]];
            if (x.op == OpTypeArray && is64(x.a[2])) refuse("array length given by a 64-bit integer constant");
            if (x.op == OpTypeStruct)
                for (uint32_t k = 1; k < x.a.size(); ++k) {
                    const uint32_t m = x.a[k];
                    if (is64_type(m)) info.int64_members[{x.a[0], k - 1}] = x64[m];
                    else if (arrays64.count(m)) info.int64_members[{x.a[0], k - 1}] = arrays64[m];
                }
            if ((x.op == OpSpecConstant || x.op == OpSpecConstantComposite || x.op == OpSpecConstantOp) && is64_type(x.a[0]))
                refuse("64-bit integer specialisation constant");
            if (x.op == OpSpecConstantOp) for (size_t k = 3; k < x.a.size(); ++k) if (is64(x.a[k])) refuse("specialisation constant operation on a 64-bit integer");
        }
        if (!have_u32) u32 = fresh();
        if (!have_uv2) uv2 = fresh();
        if (!have_bool) boolean = fresh();
        mulst = fresh();
        if (!have_glsl) glsl = fresh();
        value_type[0] = 0;

        /* ---- assemble: preamble, the canonical declarations first in the type section, then everything rewritten */
        size_t k = 0;
        for (; k < in.size(); ++k) {
            const Ins &x = in[k];
            const bool type_section = (x.op >= OpTypeVoid && x.op <= OpTypeForwardPointer) || (x.op >= 41 && x.op <= 52) || x.op == OpVariable || x.op == OpUndef;
            if (type_section) break;
            if (x.op == OpCapability && x.a[0] == CapInt64) continue;
            if (x.op == OpMemoryModel && !have_glsl) { Ins imp{OpExtInstImport, {glsl}}; pack_string("GLSL.std.450", imp.a); out.push_back(imp); }
            if ((x.op == OpName || x.op == OpDecorate) && is64_type(x.a[0])) continue;
            if (x.op == OpMemberName || x.op == OpMemberDecorate) { out.push_back(x); continue; }
            out.push_back(x);
        }
        out.push_back({OpTypeInt, {u32, 32, 0}});
        out.push_back({OpTypeVector, {uv2, u32, 2}});
        out.push_back({OpTypeBool, {boolean}});
        out.push_back({OpTypeStruct, {mulst, u32, u32}});
        std::map<std::vector<uint32_t>, uint32_t> function_types;
        bool constants_out = false;
        for (; k < in.size(); ++k) {
            Ins x = in[k];
            if (x.op == OpTypeInt && (x.a[0] == u32 || is64_type(x.a[0]))) continue;
            if (x.op == OpTypeVector && x.a[0] == uv2) continue;
            if (x.op == OpTypeBool) continue;
            switch (x.op) { /* type ids inside type declarations */
            case OpTypeVector: case OpTypeMatrix: case OpTypeArray: case OpTypeRuntimeArray: x.a[1] = sub(x.a[1]); break;
            case OpTypeStruct: for (size_t j = 1; j < x.a.size(); ++j) x.a[j] = sub(x.a[j]); break;
            case OpTypePointer: x.a[2] = sub(x.a[2]); break;
            case OpTypeFunction: {
                for (size_t j = 1; j < x.a.size(); ++j) x.a[j] = sub(x.a[j]);
                std::vector<uint32_t> sig(x.a.begin() + 1, x.a.end());
                auto f = function_types.find(sig);
                if (f != function_types.end()) { function_type_alias[x.a[0]] = f->second; continue; } /* now a duplicate */
                function_types[sig] = x.a[0];
                break; }
            default: break;
            }
            if (x.op == OpFunction && !constants_out) {
                constants_out = true;
                /* every 32-bit constant the function bodies will ask for (ids are reserved as they are asked for; the set is
                   complete only after the bodies, so they are written in a second step below at this position) */
                out.push_back({0xffffffffu, {}});
            }
            if (x.op == OpConstant && is64_type(x.a[0])) {
                const uint32_t l = fresh(), h = fresh();
                out.push_back({OpConstant, {u32, l, x.a[2]}});
                out.push_back({OpConstant, {u32, h, x.a.size() > 3 ? x.a[3] : 0}});
                out.push_back({OpConstantComposite, {uv2, x.a[1], l, h}});
                ++lowered; continue;
            }
            if (x.op == OpFunction) { x.a[0] = sub(x.a[0]); auto f = function_type_alias.find(x.a[3]); if (f != function_type_alias.end()) x.a[3] = f->second; out.push_back(x); continue; }
            if (no_result_type(x.op)) { body_no_result(x); continue; }
            body_value(x);
        }
        if (!constants_out) out.push_back({0xffffffffu, {}});
        /* write the words; the placeholder becomes the constants */
        std::vector<uint32_t> o(w.begin(), w.begin() + 5);
        for (auto &x : out) {
            if (x.op == 0xffffffffu) {
                for (auto &cst : u32_constants) { o.push_back((4u << 16) | OpConstant); o.push_back(u32); o.push_back(cst.second); o.push_back(cst.first); }
                if (psb_u32_pointer) { o.push_back((4u << 16) | OpTypePointer); o.push_back(psb_u32_pointer); o.push_back(5349); o.push_back(u32); }
                continue;
            }
            o.push_back(((uint32_t)(x.a.size() + 1) << 16) | x.op);
            o.insert(o.end(), x.a.begin(), x.a.end());
        }
        o[3] = bound;
        w.swap(o);
        info.lowered = lowered; info.opcodes = opcode_counts;
    }

    /* an instruction without a result type: stores, branches, returns ... only data movement may touch a 64-bit value */
    void body_no_result(const Ins &x) {
        switch (x.op) {
        case OpStore:
            /* a 64-bit integer stored through a buffer device address as two 32-bit stores (low word at the address, high word
               4 bytes above; the same bytes): the Adreno 740 driver 0676.76 refuses a pipeline whose shader stores a uvec2 there.
               Plain stores only (no memory operands but Aligned), like the original's non-atomic 8-byte store. */
            if (split_stores && x.a.size() >= 2 && is64(x.a[1])) {
                const Ins *pt = type_of_id(value_type.count(x.a[0]) ? value_type[x.a[0]] : 0);
                const bool plain = x.a.size() == 2 || (x.a.size() == 4 && x.a[2] == 2);
                if (pt && pt->op == OpTypePointer && pt->a[1] == 5349 && plain) {
                    if (!psb_u32_pointer) psb_u32_pointer = fresh();
                    const uint32_t c0 = c(0), c1 = c(1);
                    const uint32_t p0 = emit(OpAccessChain, psb_u32_pointer, {x.a[0], c0}), p1 = emit(OpAccessChain, psb_u32_pointer, {x.a[0], c1});
                    const uint32_t l = lo(x.a[1]), h = hi(x.a[1]);
                    out.push_back({OpStore, {p0, l, 2, 4}});
                    out.push_back({OpStore, {p1, h, 2, 4}});
                    ++lowered; ++opcode_counts[OpStore];
                    return;
                }
            }
            out.push_back(x); return;
        case OpCopyMemory: case OpCopyMemorySized: case OpReturnValue: out.push_back(x); return;
        case OpName: case OpDecorate: if (is64_type(x.a[0])) return; out.push_back(x); return;
        case 251: if (is64(x.a[0])) refuse("switch on a 64-bit integer"); break;           /* OpSwitch: selector */
        case 228: if (is64(x.a[3])) refuse("64-bit integer atomic store"); break;          /* OpAtomicStore: value */
        default: break;                         /* types, debug, decorations, branches: no 64-bit value operands */
        }
        out.push_back(x);
    }
    /* whether an instruction with a result that is not a 64-bit integer reads one (only the operand positions that hold
       value ids are looked at: literal operands such as constant values or instruction numbers are not ids) */
    bool reads64(const Ins &x) const {
        auto any = [&](size_t from, size_t to) { for (size_t j = from; j < x.a.size() && j < to; ++j) if (is64(x.a[j])) return true; return false; };
        switch (x.op) {
        case OpIEqual: case OpINotEqual: case OpUGreaterThan: case OpSGreaterThan: case OpUGreaterThanEqual: case OpSGreaterThanEqual:
        case OpULessThan: case OpSLessThan: case OpULessThanEqual: case OpSLessThanEqual: return any(2, 4);
        case OpUConvert: case OpSConvert: case OpConvertUToF: case OpConvertSToF: case OpBitcast: case OpConvertUToPtr: return any(2, 3);
        case OpAccessChain: case OpInBoundsAccessChain: case OpPtrAccessChain: case OpInBoundsPtrAccessChain: return any(3, ~(size_t)0);
        case OpExtInst: return any(4, ~(size_t)0);
        default: break;
        }
        if ((x.op >= 227 && x.op <= 242) || (x.op >= 333 && x.op <= 366)) return any(2, ~(size_t)0); /* atomics, subgroup operations */
        return false;
    }
    /* an instruction with a result type */
    void body_value(Ins x) {
        const uint32_t rtype = x.a[0], result = x.a[1];
        const bool r64 = is64_type(rtype);
        auto operand64 = [&](size_t from) { for (size_t j = from; j < x.a.size(); ++j) if (is64(x.a[j])) return true; return false; };
        if (!r64 && !reads64(x)) { x.a[0] = sub(rtype); out.push_back(x); return; }
        x.a[0] = sub(rtype);
        const uint32_t op = x.op;
        switch (op) {
        /* data movement and component-wise bit operations: the uvec2 form is the same operation */
        case OpUndef: case OpLoad: case OpCopyObject: case OpCompositeConstruct: case OpCompositeExtract: case OpCompositeInsert:
        case OpSelect: case OpPhi: case OpFunctionCall: case OpFunctionParameter: case OpVariable: case OpConstantNull:
        case OpConstantComposite: case OpBitwiseAnd: case OpBitwiseOr: case OpBitwiseXor: case OpNot: case OpCopyLogical:
            out.push_back(x); return;
        case OpAccessChain: case OpInBoundsAccessChain: case OpPtrAccessChain: case OpInBoundsPtrAccessChain:
            if (operand64(3)) refuse("64-bit integer used as an access chain index");
            out.push_back(x); return;
        default: break;
        }
        ++lowered; ++opcode_counts[op];
        auto A = [&](size_t j) { return x.a[j]; };
        switch (op) {
        case OpIAdd: case OpISub: {
            const uint32_t al = lo(A(2)), ah = hi(A(2)), bl = lo(A(3)), bh = hi(A(3));
            uint32_t l, h;
            if (op == OpIAdd) add64(al, ah, bl, bh, l, h); else sub64(al, ah, bl, bh, l, h);
            pair(l, h, result); return; }
        case OpSNegate: {
            const uint32_t zero = c(0), vl = lo(A(2)), vh = hi(A(2)); uint32_t l, h; sub64(zero, zero, vl, vh, l, h); pair(l, h, result); return; }
        case OpIMul: {
            const uint32_t al = lo(A(2)), ah = hi(A(2)), bl = lo(A(3)), bh = hi(A(3));
            const uint32_t m = emit(OpUMulExtended, mulst, {al, bl});
            const uint32_t ml = emit(OpCompositeExtract, u32, {m, 0}), mh = emit(OpCompositeExtract, u32, {m, 1});
            const uint32_t cross = emit(OpIAdd, u32, {emit(OpIMul, u32, {al, bh}), emit(OpIMul, u32, {ah, bl})});
            pair(ml, emit(OpIAdd, u32, {mh, cross}), result); return; }
        case OpShiftLeftLogical: case OpShiftRightLogical: case OpShiftRightArithmetic: {
            if (!is64(A(2))) refuse("shift of a 32-bit value by a 64-bit count");
            uint32_t count = A(3);
            if (is64(count)) count = lo(count);
            else if (!is_int32(value_type[count])) refuse("shift count of a width other than 32 or 64 bits");
            else count = as_u32(count);
            const uint32_t l = lo(A(2)), h = hi(A(2));
            const uint32_t n = emit(OpBitwiseAnd, u32, {count, c(63)});
            const uint32_t big = emit(OpUGreaterThanEqual, boolean, {n, c(32)});
            const uint32_t m = emit(OpBitwiseAnd, u32, {n, c(31)});
            const uint32_t zero = emit(OpIEqual, boolean, {m, c(0)});
            const uint32_t inv = emit(OpISub, u32, {c(32), m});
            if (op == OpShiftLeftLogical) {
                const uint32_t ls = emit(OpShiftLeftLogical, u32, {l, m});
                const uint32_t none = c(0), carry = sel(zero, none, emit(OpShiftRightLogical, u32, {l, inv}));
                const uint32_t hs = emit(OpBitwiseOr, u32, {emit(OpShiftLeftLogical, u32, {h, m}), carry});
                const uint32_t rl = sel(big, none, ls), rh = sel(big, ls, hs); pair(rl, rh, result);
            } else {
                const uint32_t shift_op = op == OpShiftRightArithmetic ? (uint32_t)OpShiftRightArithmetic : (uint32_t)OpShiftRightLogical;
                const uint32_t hs = emit(shift_op, u32, {h, m});
                const uint32_t none = c(0), carry = sel(zero, none, emit(OpShiftLeftLogical, u32, {h, inv}));
                const uint32_t ls = emit(OpBitwiseOr, u32, {emit(OpShiftRightLogical, u32, {l, m}), carry});
                const uint32_t fill = op == OpShiftRightArithmetic ? emit(OpShiftRightArithmetic, u32, {h, c(31)}) : c(0);
                const uint32_t rl = sel(big, hs, ls), rh = sel(big, fill, hs); pair(rl, rh, result);
            }
            return; }
        case OpIEqual: case OpINotEqual: {
            const uint32_t al = lo(A(2)), ah = hi(A(2)), bl = lo(A(3)), bh = hi(A(3));
            if (op == OpIEqual) emit(OpLogicalAnd, rtype, {emit(OpIEqual, boolean, {al, bl}), emit(OpIEqual, boolean, {ah, bh})}, result);
            else emit(OpLogicalOr, rtype, {emit(OpINotEqual, boolean, {al, bl}), emit(OpINotEqual, boolean, {ah, bh})}, result);
            return; }
        case OpULessThan: case OpULessThanEqual: case OpUGreaterThan: case OpUGreaterThanEqual:
        case OpSLessThan: case OpSLessThanEqual: case OpSGreaterThan: case OpSGreaterThanEqual: {
            const uint32_t al = lo(A(2)), ah = hi(A(2)), bl = lo(A(3)), bh = hi(A(3));
            /* high words strictly ordered (signed or unsigned as the operation), or equal and the low words (unsigned, with
               the operation's strictness) */
            uint32_t strict_hi = 0, low_op = 0;
            switch (op) {
            case OpULessThan: strict_hi = OpULessThan; low_op = OpULessThan; break;
            case OpULessThanEqual: strict_hi = OpULessThan; low_op = OpULessThanEqual; break;
            case OpUGreaterThan: strict_hi = OpUGreaterThan; low_op = OpUGreaterThan; break;
            case OpUGreaterThanEqual: strict_hi = OpUGreaterThan; low_op = OpUGreaterThanEqual; break;
            case OpSLessThan: strict_hi = OpSLessThan; low_op = OpULessThan; break;
            case OpSLessThanEqual: strict_hi = OpSLessThan; low_op = OpULessThanEqual; break;
            case OpSGreaterThan: strict_hi = OpSGreaterThan; low_op = OpUGreaterThan; break;
            default: strict_hi = OpSGreaterThan; low_op = OpUGreaterThanEqual; break;
            }
            const uint32_t hs = emit(strict_hi, boolean, {ah, bh});
            const uint32_t tie = emit(OpLogicalAnd, boolean, {emit(OpIEqual, boolean, {ah, bh}), emit(low_op, boolean, {al, bl})});
            emit(OpLogicalOr, rtype, {hs, tie}, result);
            return; }
        case OpUConvert: case OpSConvert: {
            const uint32_t v = A(2);
            if (r64 && is64(v)) { emit(OpCopyObject, uv2, {v}, result); return; }
            if (r64) { /* 32 -> 64 */
                if (!is_int32(value_type[v])) refuse("conversion to a 64-bit integer from a width other than 32 bits");
                const uint32_t l = as_u32(v);
                pair(l, op == OpSConvert ? emit(OpShiftRightArithmetic, u32, {l, c(31)}) : c(0), result);
                return;
            }
            /* 64 -> 32: the low word, as the truncation is */
            if (!is_int32(rtype)) refuse("conversion from a 64-bit integer to a width other than 32 bits");
            if (is_u32(rtype)) emit(OpCompositeExtract, rtype, {v, 0}, result);
            else emit(OpBitcast, rtype, {lo(v)}, result);
            return; }
        case OpBitcast: {
            /* 64-bit integer <-> 64-bit integer, uvec2 / ivec2 / vec2, pointer, double: the same 64 bits; now uvec2 on the
               integer side, so a cast between equal types is a copy and every other is a valid 2 x 32-bit bitcast */
            const uint32_t v = A(2), from = sub(value_type[v]);
            if (from == x.a[0]) emit(OpCopyObject, x.a[0], {v}, result); else out.push_back(x);
            return; }
        case OpConvertUToPtr: emit(OpBitcast, x.a[0], {A(2)}, result); return;
        case OpConvertPtrToU: emit(OpBitcast, uv2, {A(2)}, result); return;
        case OpConvertUToF: case OpConvertSToF: {
            if (width_of(rtype) != 32) refuse("conversion of a 64-bit integer to a float other than 32 bits");
            const uint32_t v = A(2), l = lo(v), h = hi(v);
            if (op == OpConvertUToF) { const uint32_t f = u64_to_f32(l, h, rtype); out.back().a[1] = result; (void)f; return; }
            const uint32_t neg = emit(OpSLessThan, boolean, {h, c(0)});
            uint32_t nl, nh; sub64(c(0), c(0), l, h, nl, nh);
            const uint32_t ml = sel(neg, nl, l), mh = sel(neg, nh, h);
            const uint32_t f = u64_to_f32(ml, mh, rtype);
            sel(neg, emit(OpFNegate, rtype, {f}), f, rtype);
            out.back().a[1] = result;
            return; }
        default:
            refuse("instruction " + std::to_string(op) + (op == OpExtInst && x.a.size() > 3 ? " (extended instruction " + std::to_string(x.a[3]) + ")" : std::string()) +
                   " on a 64-bit integer has no exact 32-bit form here");
        }
    }
};
} // namespace

bool spirv_lower_int64(std::vector<uint32_t> &spirv, Int64Lowering &info, std::string &log) {
    try {
        Lowering l;
        { const char *s = std::getenv("FGO_GLSL_SPLIT_INT64_STORES"); l.split_stores = s && *s == '1'; }
        l.run(spirv, info);
        return true;
    } catch (const std::exception &e) {
        log += std::string("64-bit integer lowering: ") + e.what() + "\n";
        return false;
    }
}

/* ---- composite stores through buffer device addresses, member by member (see vk_spirv_int64.h) */
bool spirv_split_buffer_composite_stores(std::vector<uint32_t> &w, unsigned &split, std::string &log) {
    split = 0;
    try {
        if (w.size() < 5 || w[0] != 0x07230203u) refuse("not a SPIR-V module");
        std::vector<Ins> in;
        for (size_t i = 5; i < w.size();) {
            const uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu;
            if (!wc || i + wc > w.size()) refuse("malformed SPIR-V instruction");
            in.push_back({op, std::vector<uint32_t>(w.begin() + (long)i + 1, w.begin() + (long)(i + wc))});
            i += wc;
        }
        uint32_t bound = w[3];
        std::unordered_map<uint32_t, const Ins *> types;
        std::unordered_map<uint32_t, uint32_t> constant, value_type, array_stride;
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> member_offset;
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> psb_pointer;   /* (pointee) -> pointer type; key second unused */
        uint32_t u32 = 0, s32 = 0;
        std::unordered_map<uint32_t, std::vector<uint32_t>> chain;     /* access chain id -> base, indices... */
        std::unordered_map<uint32_t, unsigned> uses;
        for (const Ins &x : in) {
            if (x.op >= OpTypeVoid && x.op < OpTypeForwardPointer && !x.a.empty()) types[x.a[0]] = &x;
            if (x.op == OpTypeInt && x.a[1] == 32 && x.a[2] == 0) u32 = x.a[0];
            if (x.op == OpTypeInt && x.a[1] == 32 && x.a[2] == 1) s32 = x.a[0];
            if ((x.op == OpAccessChain || x.op == OpInBoundsAccessChain) && x.a.size() >= 3) chain[x.a[1]] = std::vector<uint32_t>(x.a.begin() + 2, x.a.end());
            if (!(x.op >= OpTypeVoid && x.op <= OpTypeForwardPointer) && x.op != OpName && x.op != OpDecorate && x.op != OpMemberDecorate)
                for (size_t k = (no_result_type(x.op) ? 0 : 2); k < x.a.size(); ++k) ++uses[x.a[k]];
            if (x.op == OpConstant && x.a.size() >= 3) constant[x.a[1]] = x.a[2];
            if (x.op == OpDecorate && x.a.size() >= 3 && x.a[1] == 6) array_stride[x.a[0]] = x.a[2];
            if (x.op == OpMemberDecorate && x.a.size() >= 4 && x.a[2] == 35) member_offset[{x.a[0], x.a[1]}] = x.a[3];
            if (x.op == OpTypePointer && x.a[1] == 5349) psb_pointer[{x.a[2], 0}] = x.a[0];
            if (!no_result_type(x.op) && x.a.size() >= 2) value_type[x.a[1]] = x.a[0];
        }
        std::vector<Ins> head_extra;                                   /* types and constants for the split stores */
        const uint32_t index_type = s32 ? s32 : u32 ? u32 : bound++;
        if (!s32 && !u32) head_extra.push_back({OpTypeInt, {index_type, 32, 0}});
        std::map<uint32_t, uint32_t> index_constant;
        auto index = [&](uint32_t v) { auto f = index_constant.find(v); if (f != index_constant.end()) return f->second;
            const uint32_t id = bound++; head_extra.push_back({OpConstant, {index_type, id, v}}); return index_constant[v] = id; };
        auto pointer_to = [&](uint32_t pointee) { auto f = psb_pointer.find({pointee, 0}); if (f != psb_pointer.end()) return f->second;
            const uint32_t id = bound++; head_extra.push_back({OpTypePointer, {id, 5349, pointee}}); return psb_pointer[{pointee, 0}] = id; };
        auto composite = [&](uint32_t t) { auto f = types.find(t); return f != types.end() && (f->second->op == OpTypeStruct || f->second->op == OpTypeArray); };
        std::vector<Ins> body;
        /* ptr is given as a root pointer plus indices (empty: the root itself) */
        std::function<void(uint32_t, std::vector<uint32_t>, uint32_t, uint32_t, uint32_t)> store = [&](uint32_t root, std::vector<uint32_t> path, uint32_t type, uint32_t value, uint32_t align) {
            const Ins *t = types.count(type) ? types[type] : nullptr;
            if (!t || !composite(type)) {
                uint32_t ptr = root;
                if (!path.empty()) { ptr = bound++; Ins ac{OpAccessChain, {pointer_to(type), ptr, root}}; ac.a.insert(ac.a.end(), path.begin(), path.end()); body.push_back(ac); }
                body.push_back({OpStore, {ptr, value, 2, align ? align : 4}}); return; }
            const bool is_struct = t->op == OpTypeStruct;
            const uint32_t count = is_struct ? (uint32_t)t->a.size() - 1 : (constant.count(t->a[2]) ? constant[t->a[2]] : 0);
            if (!count || count > 256) refuse("composite store with an unknown or very large array length");
            for (uint32_t k = 0; k < count; ++k) {
                const uint32_t member = is_struct ? t->a[1 + k] : t->a[1];
                const uint32_t offset = is_struct ? (member_offset.count({type, k}) ? member_offset[{type, k}] : 0) : k * (array_stride.count(type) ? array_stride[type] : 0);
                if (is_struct && !member_offset.count({type, k})) refuse("struct member without an Offset in a buffer store");
                if (!is_struct && !array_stride.count(type)) refuse("array without an ArrayStride in a buffer store");
                uint32_t a = align ? align : 16;                  /* the largest power of two dividing both the alignment and the offset */
                while (a > 1 && (offset % a)) a >>= 1;
                const uint32_t v = bound++;
                body.push_back({OpCompositeExtract, {member, v, value, k}});
                std::vector<uint32_t> sub = path; sub.push_back(index(k));
                store(root, sub, member, v, a < 4 ? 4 : a);
            }
        };
        bool functions = false;
        std::vector<Ins> out;
        std::set<uint32_t> folded;                                       /* access chains that only fed a split store */
        for (const Ins &x : in) {
            if (x.op == OpFunction && !functions) { functions = true; out.push_back({0xffffffffu, {}}); }
            if (functions && x.op == OpStore && x.a.size() >= 2) {
                const auto pt = value_type.find(x.a[0]);
                const Ins *p = pt != value_type.end() && types.count(pt->second) ? types[pt->second] : nullptr;
                const bool plain = x.a.size() == 2 || (x.a.size() == 4 && x.a[2] == 2);
                if (p && p->op == OpTypePointer && p->a[1] == 5349 && composite(p->a[2]) && plain) {
                    body.clear();
                    uint32_t root = x.a[0]; std::vector<uint32_t> path;
                    auto c = chain.find(x.a[0]);
                    if (c != chain.end() && uses[x.a[0]] == 1) { root = c->second[0]; path.assign(c->second.begin() + 1, c->second.end()); folded.insert(x.a[0]); }
                    store(root, path, p->a[2], x.a[1], x.a.size() == 4 ? x.a[3] : 0);
                    out.insert(out.end(), body.begin(), body.end());
                    ++split; continue;
                }
            }
            out.push_back(x);
        }
        if (!split) return true;
        std::vector<uint32_t> o(w.begin(), w.begin() + 5);
        for (auto &x : out) {
            if ((x.op == OpAccessChain || x.op == OpInBoundsAccessChain) && x.a.size() >= 2 && folded.count(x.a[1])) continue;
            if (x.op == 0xffffffffu) { for (auto &e : head_extra) { o.push_back(((uint32_t)(e.a.size() + 1) << 16) | e.op); o.insert(o.end(), e.a.begin(), e.a.end()); } continue; }
            o.push_back(((uint32_t)(x.a.size() + 1) << 16) | x.op); o.insert(o.end(), x.a.begin(), x.a.end());
        }
        o[3] = bound;
        w.swap(o);
        return true;
    } catch (const std::exception &e) {
        log += std::string("composite store split: ") + e.what() + "\n";
        return false;
    }
}

/* ---- OpCopyLogical as member extracts and a composite construct (see vk_spirv_int64.h) */
bool spirv_expand_copy_logical(std::vector<uint32_t> &w, unsigned &expanded, std::string &log) {
    expanded = 0;
    try {
        if (w.size() < 5 || w[0] != 0x07230203u) refuse("not a SPIR-V module");
        std::vector<Ins> in;
        for (size_t i = 5; i < w.size();) {
            const uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu;
            if (!wc || i + wc > w.size()) refuse("malformed SPIR-V instruction");
            in.push_back({op, std::vector<uint32_t>(w.begin() + (long)i + 1, w.begin() + (long)(i + wc))});
            i += wc;
        }
        uint32_t bound = w[3];
        std::unordered_map<uint32_t, const Ins *> types;
        std::unordered_map<uint32_t, uint32_t> constant;
        for (const Ins &x : in) {
            if (x.op >= OpTypeVoid && x.op < OpTypeForwardPointer && !x.a.empty()) types[x.a[0]] = &x;
            if (x.op == OpConstant && x.a.size() >= 3) constant[x.a[1]] = x.a[2];
        }
        std::vector<Ins> out;
        /* value v of type from, rebuilt as type to (logically matching: same shape, other decorations) */
        std::function<uint32_t(uint32_t, uint32_t, uint32_t, uint32_t)> rebuild = [&](uint32_t to, uint32_t from, uint32_t v, uint32_t result) -> uint32_t {
            if (to == from) { if (!result) return v; out.push_back({OpCopyObject, {to, result, v}}); return result; }
            const Ins *t = types.count(to) ? types[to] : nullptr, *f = types.count(from) ? types[from] : nullptr;
            if (!t || !f || t->op != f->op || (t->op != OpTypeStruct && t->op != OpTypeArray)) refuse("logical copy between types of different shapes");
            std::vector<uint32_t> parts;
            if (t->op == OpTypeStruct) {
                if (t->a.size() != f->a.size()) refuse("logical copy between structs of different member counts");
                for (size_t k = 1; k < t->a.size(); ++k) {
                    const uint32_t e = bound++;
                    out.push_back({OpCompositeExtract, {f->a[k], e, v, (uint32_t)(k - 1)}});
                    parts.push_back(rebuild(t->a[k], f->a[k], e, 0));
                }
            } else {
                const uint32_t n = constant.count(t->a[2]) ? constant[t->a[2]] : 0;
                if (!n || n > 4096 || !constant.count(f->a[2]) || constant[f->a[2]] != n) refuse("logical copy of an array of unknown or different length");
                for (uint32_t k = 0; k < n; ++k) {
                    const uint32_t e = bound++;
                    out.push_back({OpCompositeExtract, {f->a[1], e, v, k}});
                    parts.push_back(rebuild(t->a[1], f->a[1], e, 0));
                }
            }
            const uint32_t id = result ? result : bound++;
            Ins c{OpCompositeConstruct, {to, id}}; c.a.insert(c.a.end(), parts.begin(), parts.end());
            out.push_back(c);
            return id;
        };
        std::unordered_map<uint32_t, uint32_t> value_type;
        for (const Ins &x : in) if (!no_result_type(x.op) && x.a.size() >= 2) value_type[x.a[1]] = x.a[0];
        for (const Ins &x : in) {
            if (x.op == OpCopyLogical && x.a.size() == 3 && value_type.count(x.a[2])) {
                rebuild(x.a[0], value_type[x.a[2]], x.a[2], x.a[1]);
                ++expanded; continue;
            }
            out.push_back(x);
        }
        if (!expanded) return true;
        std::vector<uint32_t> o(w.begin(), w.begin() + 5);
        for (auto &x : out) { o.push_back(((uint32_t)(x.a.size() + 1) << 16) | x.op); o.insert(o.end(), x.a.begin(), x.a.end()); }
        o[3] = bound;
        w.swap(o);
        return true;
    } catch (const std::exception &e) {
        log += std::string("logical copy expansion: ") + e.what() + "\n";
        return false;
    }
}

bool spirv_free_of_int64(const std::vector<uint32_t> &w) {
    if (w.size() < 5) return false;
    for (size_t i = 5; i < w.size();) {
        const uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu;
        if (!wc || i + wc > w.size()) return false;
        if (op == OpCapability && wc >= 2 && (w[i + 1] == CapInt64 || w[i + 1] == CapInt64Atomics)) return false;
        if (op == OpTypeInt && wc >= 4 && w[i + 2] == 64) return false;
        i += wc;
    }
    return true;
}
} // namespace fgovk
