/* Vertex inputs fetched as integers: see vk_spirv_inputs.h. */
#include "vk_spirv_inputs.h"

#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace fgovk {
namespace {
enum : uint32_t {
    OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeArray = 28, OpTypePointer = 32, OpConstant = 43, OpFunction = 54,
    OpFunctionCall = 57, OpVariable = 59, OpLoad = 61, OpStore = 62, OpCopyMemory = 63, OpAccessChain = 65, OpInBoundsAccessChain = 66,
    OpDecorate = 71, OpCopyObject = 83, OpConvertSToF = 111, OpConvertUToF = 112, DecorationLocation = 30, StorageInput = 1,
};
struct Ins { uint32_t op; std::vector<uint32_t> a; };
[[noreturn]] void refuse(const std::string &why) { throw std::runtime_error(why); }
/* what an input pointer points to: the whole array, one element (a scalar or vector), or one component */
enum Level { WHOLE_ARRAY, ELEMENT, COMPONENT };
}

bool spirv_vertex_inputs_to_int(const std::vector<uint32_t> &w, uint32_t umask, uint32_t smask, std::vector<uint32_t> &out, std::string &log) {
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
        std::unordered_map<uint32_t, uint32_t> location, constant;
        std::unordered_map<uint32_t, size_t> type_at;
        for (size_t k = 0; k < in.size(); ++k) {
            const Ins &x = in[k];
            if (x.op == OpDecorate && x.a.size() >= 3 && x.a[1] == DecorationLocation) location[x.a[0]] = x.a[2];
            if (x.op >= 19 && x.op <= 38 && !x.a.empty()) type_at[x.a[0]] = k;
            if (x.op == OpConstant && x.a.size() >= 3) constant[x.a[1]] = x.a[2];
        }
        auto type = [&](uint32_t id) -> const Ins * { auto f = type_at.find(id); return f == type_at.end() ? nullptr : &in[f->second]; };
        auto float_components = [&](uint32_t t) -> uint32_t { /* 32-bit float scalar 1, vector n, else 0 */
            const Ins *d = type(t);
            if (d && d->op == OpTypeFloat && d->a[1] == 32) return 1;
            if (d && d->op == OpTypeVector) { const Ins *c = type(d->a[1]); if (c && c->op == OpTypeFloat && c->a[1] == 32) return d->a[2]; }
            return 0;
        };
        struct Target { bool is_signed; uint32_t n; uint32_t array_len_id; };   /* array_len_id 0: not an array */
        std::map<uint32_t, Target> targets;
        uint32_t found = 0;
        for (const Ins &x : in) {
            if (x.op != OpVariable || x.a.size() < 3 || x.a[2] != StorageInput) continue;
            auto l = location.find(x.a[1]);
            if (l == location.end() || l->second >= 32 || !(((umask | smask) >> l->second) & 1)) continue;
            const Ins *pt = type(x.a[0]);
            const uint32_t pointee = pt && pt->op == OpTypePointer ? pt->a[2] : 0;
            Target t{((smask >> l->second) & 1) != 0, float_components(pointee), 0};
            uint32_t span = 1;
            if (!t.n) { const Ins *arr = type(pointee);
                if (arr && arr->op == OpTypeArray && constant.count(arr->a[2])) { t.n = float_components(arr->a[1]); t.array_len_id = arr->a[2]; span = constant[arr->a[2]]; } }
            if (!t.n) refuse("input at location " + std::to_string(l->second) + " is not a 32-bit float scalar, vector or array of them");
            for (uint32_t k = 0; k < span; ++k) {
                const uint32_t loc = l->second + k;
                if (loc >= 32 || !(((t.is_signed ? smask : umask) >> loc) & 1)) refuse("input array at location " + std::to_string(l->second) + " is not fetched as integers of one signedness in every element");
                found |= 1u << loc;
            }
            targets[x.a[1]] = t;
        }
        if (found != (umask | smask)) refuse("not every requested location is a vertex input of this module");
        /* existing 32-bit integer scalar / vector types and their positions */
        std::map<std::pair<uint32_t, uint32_t>, std::pair<uint32_t, size_t>> ints;  /* (signed, n) -> (id, index); n = 1: scalar */
        for (size_t k = 0; k < in.size(); ++k) if (in[k].op == OpTypeInt && in[k].a[1] == 32) ints[{in[k].a[2], 1}] = {in[k].a[0], k};
        for (size_t k = 0; k < in.size(); ++k) {
            if (in[k].op != OpTypeVector) continue;
            for (uint32_t s = 0; s < 2; ++s) { auto f = ints.find({s, 1}); if (f != ints.end() && in[k].a[1] == f->second.first) ints[{s, in[k].a[2]}] = {in[k].a[0], k}; }
        }
        std::set<size_t> moved;
        std::set<uint32_t> declared;
        std::vector<Ins> o;
        /* the integer type (signed, n), declared before position `before` of the input: an existing one moved up if needed */
        auto int_type = [&](uint32_t s, uint32_t n, size_t before) -> uint32_t {
            auto f = ints.find({s, n});
            if (f != ints.end()) {
                if (declared.count(f->second.first) || f->second.second < before) return f->second.first;
                o.push_back(in[f->second.second]); moved.insert(f->second.second); declared.insert(f->second.first); return f->second.first;
            }
            const uint32_t id = bound++;
            if (n == 1) o.push_back({OpTypeInt, {id, 32, s}});
            else { const uint32_t scalar = ints.at({s, 1}).first; o.push_back({OpTypeVector, {id, scalar, n}}); }
            ints[{s, n}] = {id, (size_t)-1}; declared.insert(id);
            return id;
        };
        /* per converted variable: the pointer types of each level and the integer value type a load of that level gives */
        struct Pointers { uint32_t ptr[3] = {0, 0, 0}, value[3] = {0, 0, 0}; bool is_signed = false; bool array = false; };
        std::unordered_map<uint32_t, Pointers> var_pointers;
        std::unordered_map<uint32_t, std::pair<uint32_t, Level>> chains;   /* pointer id (variable or chain) -> (its variable, level) */
        bool in_functions = false;
        for (size_t k = 0; k < in.size(); ++k) {
            Ins x = in[k];
            if (moved.count(k)) continue;
            if (x.op == OpTypeInt || x.op == OpTypeVector) declared.insert(x.a[0]);
            if (x.op == OpFunction) in_functions = true;
            if (x.op == OpVariable) {
                auto t = targets.find(x.a[1]);
                if (t != targets.end()) {
                    const uint32_t s = t->second.is_signed ? 1 : 0;
                    const uint32_t scalar = int_type(s, 1, k), element = t->second.n > 1 ? int_type(s, t->second.n, k) : scalar;
                    Pointers p; p.is_signed = s != 0; p.array = t->second.array_len_id != 0;
                    p.value[COMPONENT] = scalar; p.value[ELEMENT] = element;
                    if (p.array) { p.value[WHOLE_ARRAY] = bound++; o.push_back({OpTypeArray, {p.value[WHOLE_ARRAY], element, t->second.array_len_id}}); }
                    for (int lv = 0; lv < 3; ++lv) if (p.value[lv]) { p.ptr[lv] = bound++; o.push_back({OpTypePointer, {p.ptr[lv], StorageInput, p.value[lv]}}); }
                    x.a[0] = p.ptr[p.array ? WHOLE_ARRAY : ELEMENT];
                    var_pointers[x.a[1]] = p;
                    chains[x.a[1]] = {x.a[1], p.array ? WHOLE_ARRAY : ELEMENT};
                }
                o.push_back(x); continue;
            }
            if (!in_functions) { o.push_back(x); continue; }
            if ((x.op == OpAccessChain || x.op == OpInBoundsAccessChain) && x.a.size() >= 3) {
                auto c = chains.find(x.a[2]);
                if (c != chains.end()) {
                    const Pointers &p = var_pointers[c->second.first];
                    /* each index goes one level down: array -> element -> component */
                    const int lv = c->second.second + (int)(x.a.size() - 3);
                    if (lv > COMPONENT) refuse("access chain deeper than a component of a converted input");
                    if (lv == COMPONENT && p.value[ELEMENT] == p.value[COMPONENT]) refuse("component access into a scalar converted input");
                    x.a[0] = p.ptr[lv];
                    chains[x.a[1]] = {c->second.first, (Level)lv};
                }
                o.push_back(x); continue;
            }
            if (x.op == OpLoad && x.a.size() >= 3) {
                auto c = chains.find(x.a[2]);
                if (c != chains.end()) {
                    const Pointers &p = var_pointers[c->second.first];
                    if (c->second.second == WHOLE_ARRAY) refuse("load of a whole converted input array");
                    const uint32_t tmp = bound++;
                    Ins load = x; load.a[0] = p.value[c->second.second]; load.a[1] = tmp;
                    o.push_back(load);
                    o.push_back({p.is_signed ? (uint32_t)OpConvertSToF : (uint32_t)OpConvertUToF, {x.a[0], x.a[1], tmp}});
                    continue;
                }
                o.push_back(x); continue;
            }
            if (x.op == OpStore || x.op == OpCopyMemory || x.op == OpFunctionCall || x.op == OpCopyObject)
                for (uint32_t id : x.a) if (chains.count(id)) refuse("a converted vertex input is used other than by loads");
            o.push_back(x);
        }
        out.assign(w.begin(), w.begin() + 5);
        for (auto &x : o) { out.push_back(((uint32_t)(x.a.size() + 1) << 16) | x.op); out.insert(out.end(), x.a.begin(), x.a.end()); }
        out[3] = bound;
        return true;
    } catch (const std::exception &e) {
        log += std::string("vertex input conversion: ") + e.what() + "\n";
        return false;
    }
}
} // namespace fgovk
