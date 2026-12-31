/*
libfive: a CAD kernel for modeling with implicit functions

An exact key of what a tree is; see content_key.hpp.

This Source Code Form is subject to the terms of the Mozilla Public
License, v. 2.0. If a copy of the MPL was not distributed with this file,
You can obtain one at http://mozilla.org/MPL/2.0/.
*/
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

#include "libfive/tree/content_key.hpp"
#include "libfive/tree/data.hpp"
#include "libfive/oracle/oracle_clause.hpp"

namespace libfive {

namespace {

// A 128-bit hash: two lanes of a 64-bit mixer with different constants
struct Hash
{
    uint64_t a = 0x243f6a8885a308d3ULL;
    uint64_t b = 0x13198a2e03707344ULL;
};

inline uint64_t finalize(uint64_t x)
{
    x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27; x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

inline void add(Hash& h, uint64_t v)
{
    h.a = finalize(h.a ^ (v + 0x9e3779b97f4a7c15ULL));
    h.b = finalize(h.b + (v ^ 0xd6e8feb86659fd93ULL)) + 0x632be59bd9b4e019ULL;
}

inline void add(Hash& h, const Hash& o)
{
    add(h, o.a);
    add(h, o.b);
}

inline void add(Hash& h, const std::string& s)
{
    add(h, uint64_t(s.size()));
    uint64_t word = 0;
    int n = 0;
    for (unsigned char c : s)
    {
        word = (word << 8) | c;
        if (++n == 8)
        {
            add(h, word);
            word = 0;
            n = 0;
        }
    }
    add(h, word);
}

// The nodes a node is built from, in order
int children(const TreeData* d, const TreeData* out[4])
{
    if (auto u = std::get_if<TreeUnaryOp>(d))
    {
        out[0] = u->lhs.get();
        return 1;
    }
    if (auto b = std::get_if<TreeBinaryOp>(d))
    {
        out[0] = b->lhs.get();
        out[1] = b->rhs.get();
        return 2;
    }
    if (auto r = std::get_if<TreeRemap>(d))
    {
        out[0] = r->x.get();
        out[1] = r->y.get();
        out[2] = r->z.get();
        out[3] = r->t.get();
        return 4;
    }
    if (auto a = std::get_if<TreeApply>(d))
    {
        out[0] = a->target.get();
        out[1] = a->value.get();
        out[2] = a->t.get();
        return 3;
    }
    if (auto c = std::get_if<TreeCall>(d))
    {
        out[0] = c->x.get();
        out[1] = c->y.get();
        out[2] = c->z.get();
        out[3] = c->f.get();
        return 4;
    }
    return 0;
}

// How a key is made: the usual way, or for keeping (treePersistentKey)
struct KeyMode
{
    const std::map<Tree::Id, float>* vars = nullptr;    // set: a key to keep
    bool ok = true;                                     // (a key to keep: false when the tree has none)
};

// A key to keep says what a node IS, not how it is written: a model made draggable is moved by 0, turned by 0 degrees and scaled by 1 with variables, and it is the same shape -- what was kept under
// the key it had before (its mesh) is what is read.  So a node is also known by the constant it is, or by the node it is a shift of
struct Form
{
    bool constant = false;
    float value = 0;            // (what a constant is)
    Hash base;                  // (what is moved by `offset`: a node whose own offset is 0)
    float offset = 0;
};

Hash constantHash(float value)
{
    Hash h;
    add(h, uint64_t(1));
    uint32_t bits;
    const float v = std::isnan(value) ? std::numeric_limits<float>::quiet_NaN() : value;
    std::memcpy(&bits, &v, sizeof(bits));
    add(h, uint64_t(bits));
    return h;
}

Form constantForm(float value)
{
    Form f;
    f.constant = true;
    f.value = value;
    f.base = constantHash(value);
    return f;
}

bool sameHash(const Hash& p, const Hash& q) { return p.a == q.a && p.b == q.b; }

// A remap that only shifts the axes: what it is asked of, and by how much
struct Shift
{
    Hash target;
    Form form;
    float by[3];
};

// `of`, moved by `by` (of + by): the hash of the result, and its form
Hash shifted(const Form& of, float by, Form& out)
{
    out = Form();
    out.base = of.base;
    out.offset = of.offset + by;
    if (out.offset == 0) return out.base;
    Hash h;
    add(h, uint64_t(12));
    add(h, out.base);
    uint32_t bits;
    std::memcpy(&bits, &out.offset, sizeof(bits));
    add(h, uint64_t(bits));
    return h;
}

// What a unary or binary operation on the nodes is when it can be said without it: true, with the hash and the form of the result
bool fold(Opcode::Opcode op, const Hash& a, const Form& A, const Hash* b, const Form* B, Hash& h, Form& out)
{
    auto constant = [&](float v) { out = constantForm(v); h = out.base; return true; };
    auto as = [&](const Hash& k, const Form& F) { h = k; out = F; return true; };
    if (!B)
    {
        if (!A.constant) return false;
        const float x = A.value;
        switch (op)
        {
            case Opcode::OP_NEG:    return constant(-x);
            case Opcode::OP_SIN:    return constant(std::sin(x));
            case Opcode::OP_COS:    return constant(std::cos(x));
            case Opcode::OP_SQUARE: return constant(x * x);
            case Opcode::OP_SQRT:   return constant(std::sqrt(x));
            case Opcode::OP_ABS:    return constant(std::fabs(x));
            default:                return false;
        }
    }
    if (A.constant && B->constant)
    {
        const float x = A.value, y = B->value;
        switch (op)
        {
            case Opcode::OP_ADD: return constant(x + y);
            case Opcode::OP_SUB: return constant(x - y);
            case Opcode::OP_MUL: return constant(x * y);
            case Opcode::OP_DIV: return constant(x / y);
            case Opcode::OP_MIN: return constant(std::fmin(x, y));
            case Opcode::OP_MAX: return constant(std::fmax(x, y));
            default:             return false;
        }
    }
    switch (op)
    {
        case Opcode::OP_ADD:
            if (A.constant) { h = shifted(*B, A.value, out); return true; }
            if (B->constant) { h = shifted(A, B->value, out); return true; }
            return false;
        case Opcode::OP_SUB:
            if (B->constant) { h = shifted(A, -B->value, out); return true; }
            return false;
        case Opcode::OP_MUL:
            if (A.constant && A.value == 1) return as(*b, *B);
            if (B->constant && B->value == 1) return as(a, A);
            if ((A.constant && A.value == 0) || (B->constant && B->value == 0)) return constant(0);
            return false;
        case Opcode::OP_DIV:
            if (B->constant && B->value == 1) return as(a, A);
            return false;
        default:
            return false;
    }
}

Hash keyOf(const Tree& root, KeyMode& mode)
{
    // (a heap-allocated walk: trees can be too deep to recurse on)
    std::unordered_map<const TreeData*, Hash> memo;
    std::unordered_map<const TreeData*, Form> forms;          // (of a key to keep only)
    std::map<std::pair<uint64_t, uint64_t>, Shift> shifts;     // (of a key to keep only: by the hash of each remap that only shifts)
    const bool keep = mode.vars != nullptr;
    Hash axis[3];                                              // (what X, Y and Z are known by: a remap that puts them back is no remap)
    for (int i = 0; i < 3; ++i)
    {
        add(axis[i], uint64_t(2));
        add(axis[i], uint64_t(i == 0 ? Opcode::VAR_X : i == 1 ? Opcode::VAR_Y : Opcode::VAR_Z));
    }
    std::vector<std::pair<const TreeData*, bool>> stack;
    stack.push_back({root.get(), false});
    while (!stack.empty())
    {
        const auto top = stack.back();
        stack.pop_back();
        const TreeData* d = top.first;
        if (memo.count(d)) continue;
        const TreeData* kid[4] = {nullptr, nullptr, nullptr, nullptr};
        const int n = children(d, kid);
        if (!top.second)
        {
            stack.push_back({d, true});
            for (int i = 0; i < n; ++i)
            {
                if (!memo.count(kid[i])) stack.push_back({kid[i], false});
            }
            continue;
        }

        Hash h;
        if (auto c = std::get_if<TreeConstant>(d))
        {
            add(h, uint64_t(1));
            uint32_t bits;
            const float v = std::isnan(c->value) ? std::numeric_limits<float>::quiet_NaN() : c->value;
            std::memcpy(&bits, &v, sizeof(bits));
            add(h, uint64_t(bits));
        }
        else if (auto o = std::get_if<TreeNonaryOp>(d))
        {
            add(h, uint64_t(2));
            add(h, uint64_t(o->op));
            // (a free variable is the variable itself: its value is not part of the tree)
            if (o->op == Opcode::VAR_FREE)
            {
                if (!mode.vars)
                {
                    add(h, uint64_t(reinterpret_cast<uintptr_t>(d)));
                }
                else
                {
                    // (to keep, its address means nothing: the number it stands for does)
                    const auto v = mode.vars->find(d);
                    if (v == mode.vars->end())
                    {
                        mode.ok = false;
                    }
                    else
                    {
                        uint32_t bits;
                        const float val = v->second;
                        std::memcpy(&bits, &val, sizeof(bits));
                        add(h, uint64_t(bits));
                    }
                }
            }
        }
        else if (auto u = std::get_if<TreeUnaryOp>(d))
        {
            add(h, uint64_t(3));
            add(h, uint64_t(u->op));
            add(h, memo.at(kid[0]));
        }
        else if (auto b = std::get_if<TreeBinaryOp>(d))
        {
            add(h, uint64_t(4));
            add(h, uint64_t(b->op));
            add(h, memo.at(kid[0]));
            add(h, memo.at(kid[1]));
        }
        else if (auto oc = std::get_if<TreeOracle>(d))
        {
            const OracleClause& clause = *oc->oracle;
            add(h, uint64_t(5));
            add(h, clause.name());
            const std::string content = mode.vars ? clause.persistentKey() : clause.contentKey();
            if (!content.empty())
            {
                add(h, uint64_t(6));
                add(h, content);
            }
            else if (mode.vars)
            {
                // (to keep, there is nothing to say what it is: no key)
                mode.ok = false;
            }
            else
            {
                // no content key: it is this very oracle
                add(h, uint64_t(7));
                add(h, uint64_t(reinterpret_cast<uintptr_t>(&clause)));
            }
            for (const Tree& dep : clause.dependencies())
            {
                add(h, dep.get() ? keyOf(dep, mode) : Hash());
            }
        }
        else if (std::get_if<TreeRemap>(d))
        {
            add(h, uint64_t(8));
            for (int i = 0; i < n; ++i) add(h, memo.at(kid[i]));
        }
        else if (std::get_if<TreeApply>(d))
        {
            add(h, uint64_t(9));
            for (int i = 0; i < n; ++i) add(h, memo.at(kid[i]));
        }
        else if (std::get_if<TreeCall>(d))
        {
            add(h, uint64_t(11));
            for (int i = 0; i < n; ++i) add(h, memo.at(kid[i]));
        }
        else
        {
            add(h, uint64_t(10));
        }
        if (keep)
        {
            Form form;
            form.base = h;
            if (auto c = std::get_if<TreeConstant>(d)) form = constantForm(c->value);
            else if (auto o = std::get_if<TreeNonaryOp>(d))
            {
                const auto v = o->op == Opcode::VAR_FREE ? mode.vars->find(d) : mode.vars->end();
                if (v != mode.vars->end()) { form = constantForm(v->second); h = form.base; }
            }
            else if (auto u = std::get_if<TreeUnaryOp>(d))
            {
                Hash folded;
                Form f;
                if (fold(u->op, memo.at(kid[0]), forms.at(kid[0]), nullptr, nullptr, folded, f)) { h = folded; form = f; }
            }
            else if (auto b = std::get_if<TreeBinaryOp>(d))
            {
                Hash folded;
                Form f;
                if (fold(b->op, memo.at(kid[0]), forms.at(kid[0]), &memo.at(kid[1]), &forms.at(kid[1]), folded, f)) { h = folded; form = f; }
            }
            else if (std::get_if<TreeRemap>(d))
            {
                Shift s{memo.at(kid[3]), forms.at(kid[3]), {0, 0, 0}};
                bool shift = true;
                for (int i = 0; i < 3; ++i)
                {
                    const Form& f = forms.at(kid[i]);
                    shift = shift && !f.constant && sameHash(f.base, axis[i]);
                    s.by[i] = f.offset;
                }
                if (shift)
                {
                    const auto inner = shifts.find(std::make_pair(s.target.a, s.target.b));
                    if (inner != shifts.end())
                    {
                        for (int i = 0; i < 3; ++i) s.by[i] += inner->second.by[i];
                        s.target = inner->second.target;
                        s.form = inner->second.form;
                    }
                    if (s.by[0] == 0 && s.by[1] == 0 && s.by[2] == 0)
                    {
                        h = s.target;
                        form = s.form;
                    }
                    else
                    {
                        h = Hash();
                        add(h, uint64_t(8));
                        for (int i = 0; i < 3; ++i)
                        {
                            Form of, moved;
                            of.base = axis[i];
                            add(h, shifted(of, s.by[i], moved));
                        }
                        add(h, s.target);
                        form = Form();
                        form.base = h;
                        shifts.emplace(std::make_pair(h.a, h.b), s);
                    }
                }
            }
            forms.emplace(d, form);
        }
        memo.emplace(d, h);
    }
    return memo.at(root.get());
}

}   // anonymous namespace

namespace {
std::string keyText(const Hash& h)
{
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%016llx%016llx",
                  static_cast<unsigned long long>(h.a), static_cast<unsigned long long>(h.b));
    return buf;
}
}   // anonymous namespace

std::string treeContentKey(const Tree& t)
{
    if (!t.get()) return std::string();
    KeyMode mode;
    return keyText(keyOf(t, mode));
}

std::string treePersistentKey(const Tree& t, const std::map<Tree::Id, float>& vars)
{
    if (!t.get()) return std::string();
    KeyMode mode;
    mode.vars = &vars;
    const Hash h = keyOf(t, mode);
    return mode.ok ? keyText(h) : std::string();
}

std::string meshContentKey(const std::vector<Eigen::Vector3d>& verts,
                           const std::vector<std::array<uint32_t, 3>>& tris)
{
    std::vector<std::array<double, 9>> rows;
    rows.reserve(tris.size());
    auto less = [&](uint32_t a, uint32_t b) {
        const auto& p = verts[a];
        const auto& q = verts[b];
        if (p[0] != q[0]) return p[0] < q[0];
        if (p[1] != q[1]) return p[1] < q[1];
        return p[2] < q[2];
    };
    for (const auto& t : tris)
    {
        // (the corner that comes first, then the others in the order of the triangle: its winding is kept)
        int first = 0;
        for (int k = 1; k < 3; ++k)
            if (less(t[size_t(k)], t[size_t(first)])) first = k;
        std::array<double, 9> r;
        for (int k = 0; k < 3; ++k)
        {
            const auto& p = verts[t[size_t((first + k) % 3)]];
            r[size_t(3 * k)] = p[0];
            r[size_t(3 * k + 1)] = p[1];
            r[size_t(3 * k + 2)] = p[2];
        }
        rows.push_back(r);
    }
    std::sort(rows.begin(), rows.end());
    Hash h;
    add(h, uint64_t(rows.size()));
    for (const auto& r : rows)
    {
        for (double d : r)
        {
            uint64_t bits;
            std::memcpy(&bits, &d, sizeof(bits));
            add(h, bits);
        }
    }
    return keyText(h);
}

uint64_t nextContentSerial()
{
    static std::atomic<uint64_t> next{0};
    return ++next;
}

uint64_t derivedContentSerial(uint64_t a, uint64_t b, uint64_t c)
{
    auto mix = [](uint64_t z) {
        z += 0x9E3779B97F4A7C15ull;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    };
    uint64_t h = mix(a ^ 0x5bd1e9955bd1e995ull);
    h = mix(h ^ b);
    h = mix(h ^ c);
    return h | (uint64_t(1) << 63);     // (the counter never reaches here)
}

}   // namespace libfive
