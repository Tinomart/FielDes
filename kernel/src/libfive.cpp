/*
libfive: a CAD kernel for modeling with implicit functions
Copyright (C) 2017  Matt Keeter

This Source Code Form is subject to the terms of the Mozilla Public
License, v. 2.0. If a copy of the MPL was not distributed with this file,
You can obtain one at http://mozilla.org/MPL/2.0/.
*/
#include <cstring>
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <map>
#include <cmath>
#include <queue>
#include <limits>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include <unordered_map>
#include <iostream>
#include <fstream>
#include <sstream>

#include "libfive.h"

#include "libfive/tree/opcode.hpp"
#include "libfive/tree/tree.hpp"
#include "libfive/tree/data.hpp"
#include "libfive/tree/content_key.hpp"
#include "libfive/tree/archive.hpp"
#include "libfive/tree/derivative.hpp"
#include "libfive/tree/expose.hpp"
#include "libfive/eval/default_vars.hpp"
#include "libfive/oracle/oracle_clause.hpp"
#include "libfive/fields/point_shapes.hpp"

#include "libfive/eval/eval_deriv_array.hpp"
#include "libfive/eval/eval_interval.hpp"

#include "libfive/render/brep/region.hpp"
#include "libfive/render/brep/contours.hpp"
#include "libfive/render/brep/mesh.hpp"
#include "libfive/render/brep/settings.hpp"

#include "libfive/render/discrete/voxels.hpp"
#include "libfive/render/discrete/heightmap.hpp"

#include "libfive/step/step_parts.hpp"
#include "libfive/step/step_exact.hpp"
#include "libfive/step/step_tessellate.hpp"
#include "libfive/mesh_import/mesh_import.hpp"
#include "libfive/step/step_bspline.hpp"
#include "libfive/fea/fea.hpp"
#include "libfive/fea/tetmesh.hpp"
#include "libfive/fea/tetmender.hpp"
#include "libfive/fea/tetfea.hpp"
#include "libfive/fea/tetthermal.hpp"
#include "libfive/fea/tetflow.hpp"
#include "libfive/fea/result_io.hpp"
#include "libfive/step/step_reconstruct.hpp"
#include "libfive/run_progress.hpp"
#include "libfive/fea/thermal.hpp"
#include "libfive/lattice/lattice_graph.hpp"
#include "libfive/lattice/surface_cells.hpp"
#include "libfive/fields/field_oracles.hpp"

using namespace libfive;

void libfive_contours_delete(libfive_contours* cs)
{
    for (unsigned i=0; i < cs->count; ++i)
    {
        delete [] cs->cs[i].pts;
    }
    delete [] cs->cs;
    delete cs;
}

void libfive_contours3_delete(libfive_contours3* cs)
{
    for (unsigned i=0; i < cs->count; ++i)
    {
        delete [] cs->cs[i].pts;
    }
    delete [] cs->cs;
    delete cs;
}

void libfive_mesh_delete(libfive_mesh* m)
{
    delete [] m->verts;
    delete [] m->tris;
    delete m;
}

void libfive_mesh_coords_delete(libfive_mesh_coords* m)
{
    delete [] m->verts;
    delete [] m->coord_indices;
    delete m;
}

void libfive_pixels_delete(libfive_pixels* m)
{
    delete [] m->pixels;
    delete m;
}

void libfive_vars_delete(libfive_vars* vs)
{
    delete [] vs->vars;
    delete [] vs->values;
    delete vs;
}

int libfive_opcode_enum(const char* op)
{
    auto o = Opcode::fromScmString(op);
    return (o == Opcode::INVALID || o == Opcode::LAST_OP) ? -1 : o;
}

int libfive_opcode_args(int op)
{
    return (op >= 0 && op < Opcode::LAST_OP)
        ? Opcode::args(Opcode::Opcode(op))
        : -1;
}

////////////////////////////////////////////////////////////////////////////////

libfive_tree libfive_tree_x() { return Tree::X().release(); }
libfive_tree libfive_tree_y() { return Tree::Y().release(); }
libfive_tree libfive_tree_z() { return Tree::Z().release(); }

libfive_tree libfive_tree_const(float f) { return Tree(f).release(); }
libfive_tree libfive_tree_var() { return Tree::var().release(); }

bool libfive_tree_is_var(libfive_tree t)
{
    return t->op() == Opcode::VAR_FREE;
}

void libfive_tree_set_var_value(libfive_tree t, float value)
{
    if (t && t->op() == Opcode::VAR_FREE) DefaultVars::set(t, value);
}

float libfive_tree_get_const(libfive_tree t, bool* success)
{
    if (t->op() == Opcode::CONSTANT)
    {
        if (success) { *success = true; }
        return t->value();
    }
    if (success) { *success = false; }
    return 0;
}

static bool opcode_is_valid(int op, size_t expected_args)
{
    return op >= 0 &&
           op < Opcode::LAST_OP &&
           Opcode::args(Opcode::Opcode(op)) == expected_args;
}

libfive_tree libfive_tree_nullary(int op)
{
    return opcode_is_valid(op, 0)
        ? Tree::nullary(Opcode::Opcode(op)).release()
        : nullptr;
}

libfive_tree libfive_tree_unary(int op, libfive_tree a)
{
    return (opcode_is_valid(op, 1) && a != nullptr)
        ? Tree::unary(Opcode::Opcode(op), Tree(a)).release()
        : nullptr;
}

libfive_tree libfive_tree_binary(int op, libfive_tree a, libfive_tree b)
{
    return (opcode_is_valid(op, 2) && a != nullptr && b != nullptr)
        ? Tree::binary(Opcode::Opcode(op), Tree(a), Tree(b)).release()
        : nullptr;
}

const void* libfive_tree_id(libfive_tree t)
{
    return static_cast<const void*>(t);
}

void libfive_tree_delete(libfive_tree ptr)
{
    // Reclaim the ptr (without incrementing the refcount), which
    // then decrements the refcount when the Tree destructor is run.
    Tree::reclaim(ptr);
}

namespace {
bool canKeep(const Tree& t)
{
    const Tree flat = t.flatten(true, Tree::Calls::Keep);      // (kept: walk() of a tree with remaps points into a flattened copy)
    for (auto& n : flat.walk_deep())        // (and the fields that calls call)
    {
        if (n->op() != Opcode::ORACLE) continue;
        if (!OracleClause::canSerialize(n->oracle_clause().name())) return false;
        for (const auto& d : n->oracle_clause().dependencies())
            if (!canKeep(d)) return false;
    }
    return true;
}
}

bool libfive_tree_can_save(libfive_tree ptr)
{
    return canKeep(Tree(ptr));
}

int libfive_tree_axes(libfive_tree ptr)
{
    int mask = 0;
    // (a call depends on the coordinates through its arguments only: the field that it calls has coordinates of its own, which are not walked)
    const Tree flat = Tree(ptr).flatten(true, Tree::Calls::Keep);      // (kept: walk() of a tree with remaps points into a flattened copy)
    for (auto& n : flat.walk())
    {
        switch (n->op())
        {
            case Opcode::VAR_X: mask |= 1; break;
            case Opcode::VAR_Y: mask |= 2; break;
            case Opcode::VAR_Z: mask |= 4; break;
            case Opcode::ORACLE: mask |= 7; break;      // (a mesh, a data field: at any point of space)
            default: break;
        }
    }
    return mask;
}
bool libfive_tree_save(libfive_tree ptr, const char* filename)
{
    if (!canKeep(Tree(ptr)))
    {
        std::cerr << "libfive_tree_save: the tree holds an oracle that cannot be saved" << std::endl;
        return false;
    }
    std::ofstream out;
    out.open(filename, std::ios::out|std::ios::binary);
    if (out.is_open())
    {
        Tree(ptr).serialize(out);
        return true;
    }
    else
    {
        std::cerr << "libfive_tree_save: could not open file" << std::endl;
        return false;
    }
}

bool libfive_trees_save(const libfive_tree* trees, int count, const char* filename)
{
    if (count < 1 || !trees) return false;
    for (int i = 0; i < count; ++i)
    {
        if (!canKeep(Tree(trees[i])))
        {
            std::cerr << "libfive_trees_save: a tree holds an oracle that cannot be saved" << std::endl;
            return false;
        }
    }
    std::ofstream out;
    out.open(filename, std::ios::out|std::ios::binary);
    if (!out.is_open())
    {
        std::cerr << "libfive_trees_save: could not open file" << std::endl;
        return false;
    }
    Archive a;
    for (int i = 0; i < count; ++i) a.addShape(Tree(trees[i]));
    a.serialize(out);
    out.flush();
    return bool(out);
}

bool libfive_trees_save_bound(const libfive_tree* trees, int count, const libfive_tree* vars, const float* values, int nvars, const char* filename)
{
    if (count < 1 || !trees || nvars < 0 || (nvars > 0 && (!vars || !values))) return false;
    for (int i = 0; i < count; ++i)
    {
        if (!canKeep(Tree(trees[i])))
        {
            std::cerr << "libfive_trees_save_bound: a tree holds an oracle that cannot be saved" << std::endl;
            return false;
        }
    }
    std::map<Tree::Id, float> constants;
    for (int i = 0; i < nvars; ++i) constants[static_cast<const void*>(vars[i])] = values[i];
    std::ofstream out;
    out.open(filename, std::ios::out|std::ios::binary);
    if (!out.is_open())
    {
        std::cerr << "libfive_trees_save_bound: could not open file" << std::endl;
        return false;
    }
    Archive a;
    for (int i = 0; i < count; ++i) a.addShape(Tree(trees[i]));
    const bool bound = a.serialize(out, constants);
    out.flush();
    if (!bound)
    {
        std::cerr << "libfive_trees_save_bound: a free variable has no number" << std::endl;
        return false;
    }
    return bool(out);
}

int libfive_trees_load(const char* filename, libfive_tree* out, int capacity)
{
    if (!out || capacity < 1) return 0;
    std::ifstream in(filename, std::ios::in|std::ios::binary);
    if (!in.is_open()) return 0;
    try
    {
        auto shapes = Archive::deserialize(in).shapes;
        if (shapes.empty() || int(shapes.size()) > capacity) return 0;
        for (const auto& s : shapes)
            if (!s.tree.id() || !s.tree.is_valid()) return 0;
        int n = 0;
        for (const auto& s : shapes)
        {
            Tree t(s.tree);
            out[n++] = t.release();
        }
        return n;
    }
    catch (...)
    {
        std::cerr << "libfive_trees_load: the file cannot be read" << std::endl;
        return 0;
    }
}

libfive_tree libfive_tree_load(const char* filename)
{
    auto t = Tree::load(filename);
    if (t.id() && t.is_valid())
    {
        return t.release();
    }
    else
    {
        std::cerr <<  "libfive_tree_load: could not open file" << std::endl;
        return nullptr;
    }
}

namespace {
    // Valid until the next STEP import, same convention
    // as e.g. libfive_tree_print's returned buffer.
    thread_local std::string g_step_last_message;
}

const char* libfive_import_step_last_message(void)
{
    return g_step_last_message.c_str();
}

namespace {
    thread_local std::string g_mesh_last_message;
}

static libfive_tree finishMeshImport(Tree t, bool ok, const std::string& error,
                                     const mesh::MeshImportInfo& mi,
                                     libfive_mesh_import_info* info);

libfive_tree libfive_import_mesh(const char* filename, float scale,
                                 libfive_mesh_import_info* info)
{
    bool ok = false;
    std::string error;
    mesh::MeshImportInfo mi;
    Tree t = mesh::importMeshTree(filename, scale, mi, ok, error);
    return finishMeshImport(std::move(t), ok, error, mi, info);
}

namespace {
struct KeptMeshField
{
    std::vector<float> xyz;
    std::vector<uint32_t> tri;
    float scale;
    Tree tree;
    mesh::MeshImportInfo mi;
};
std::mutex g_keptMeshLock;
// (never destroyed: the trees in it let go of the cache of trees when they are, and at the end of the program that cache may be gone before a list of this file is)
std::list<KeptMeshField>& keptMesh()
{
    static std::list<KeptMeshField>* list = new std::list<KeptMeshField>();      // (the one used last first)
    return *list;
}
const size_t kKeptMeshMost = 6;
}

libfive_tree libfive_mesh_from_arrays(const float* xyz, uint32_t vertex_count,
                                      const uint32_t* tri, uint32_t tri_count,
                                      float scale, libfive_mesh_import_info* info)
{
    {
        std::lock_guard<std::mutex> lock(g_keptMeshLock);
        auto& list = keptMesh();
        for (auto it = list.begin(); it != list.end(); ++it)
        {
            if (it->scale == scale
                && it->xyz.size() == size_t(vertex_count) * 3
                && it->tri.size() == size_t(tri_count) * 3
                && std::memcmp(it->xyz.data(), xyz, it->xyz.size() * sizeof(float)) == 0
                && std::memcmp(it->tri.data(), tri, it->tri.size() * sizeof(uint32_t)) == 0)
            {
                list.splice(list.begin(), list, it);
                const KeptMeshField& kept = list.front();
                return finishMeshImport(Tree(kept.tree), true, std::string(), kept.mi, info);
            }
        }
    }
    bool ok = false;
    std::string error;
    mesh::MeshImportInfo mi;
    const auto started = std::chrono::steady_clock::now();
    Tree t = mesh::meshTreeFromArrays(xyz, vertex_count, tri, tri_count, scale, mi, ok, error);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    if (ok && ms >= 20.0)
    {
        std::lock_guard<std::mutex> lock(g_keptMeshLock);
        auto& list = keptMesh();
        list.push_front(KeptMeshField{std::vector<float>(xyz, xyz + size_t(vertex_count) * 3),
                                      std::vector<uint32_t>(tri, tri + size_t(tri_count) * 3),
                                      scale, t, mi});
        while (list.size() > kKeptMeshMost)
        {
            list.pop_back();
        }
    }
    return finishMeshImport(std::move(t), ok, error, mi, info);
}

libfive_tree libfive_mesh_from_arrays_later(const float* xyz, uint32_t vertex_count,
                                            const uint32_t* tri, uint32_t tri_count)
{
    std::string error;
    Tree t = mesh::meshTreeFromArraysLater(xyz, vertex_count, tri, tri_count, error);
    libfive_mesh_import_info info;
    return finishMeshImport(std::move(t), error.empty(), error, mesh::MeshImportInfo(), &info);
}

void libfive_forget_kept_meshes()
{
    std::lock_guard<std::mutex> lock(g_keptMeshLock);
    keptMesh().clear();
}

extern "C" int libfive_mesh_smooth(float* xyz, uint32_t vertex_count, const uint32_t* tri, uint32_t tri_count, int32_t pairs, float lambda, float mu)
{
    if (!xyz || !tri || vertex_count < 4 || tri_count < 4 || pairs < 1) return 0;
    const size_t n = vertex_count;
    std::vector<std::pair<uint32_t, uint32_t> > edges;
    edges.reserve(size_t(tri_count) * 3);
    for (size_t t = 0; t < size_t(tri_count); ++t)
    {
        const uint32_t a = tri[3 * t], b = tri[3 * t + 1], c = tri[3 * t + 2];
        if (a >= n || b >= n || c >= n) return 0;
        edges.push_back(std::make_pair(std::min(a, b), std::max(a, b)));
        edges.push_back(std::make_pair(std::min(b, c), std::max(b, c)));
        edges.push_back(std::make_pair(std::min(c, a), std::max(c, a)));
    }
    std::sort(edges.begin(), edges.end());
    std::vector<uint8_t> held(n, 0);
    std::vector<std::pair<uint32_t, uint32_t> > unique;
    unique.reserve(edges.size() / 2 + 1);
    for (size_t i = 0; i < edges.size();)
    {
        size_t j = i;
        while (j < edges.size() && edges[j] == edges[i]) ++j;
        if (edges[i].first != edges[i].second)
        {
            unique.push_back(edges[i]);
            if (j - i != 2) held[edges[i].first] = held[edges[i].second] = 1;
        }
        i = j;
    }
    std::vector<uint32_t> start(n + 1, 0);
    for (const auto& e : unique)
    {
        ++start[e.first + 1];
        ++start[e.second + 1];
    }
    for (size_t v = 0; v < n; ++v) start[v + 1] += start[v];
    std::vector<uint32_t> neighbour(start[n]), fill(start.begin(), start.end() - 1);
    for (const auto& e : unique)
    {
        neighbour[fill[e.first]++] = e.second;
        neighbour[fill[e.second]++] = e.first;
    }
    std::vector<float> next(3 * n);
    auto step = [&](float weight) {
        for (size_t v = 0; v < n; ++v)
        {
            const uint32_t from = start[v], to = start[v + 1];
            if (held[v] || to == from)
            {
                next[3 * v] = xyz[3 * v];
                next[3 * v + 1] = xyz[3 * v + 1];
                next[3 * v + 2] = xyz[3 * v + 2];
                continue;
            }
            double sx = 0, sy = 0, sz = 0;
            for (uint32_t k = from; k < to; ++k)
            {
                const size_t u = neighbour[k];
                sx += xyz[3 * u];
                sy += xyz[3 * u + 1];
                sz += xyz[3 * u + 2];
            }
            const double inv = 1.0 / double(to - from);
            next[3 * v] = float(xyz[3 * v] + weight * (sx * inv - xyz[3 * v]));
            next[3 * v + 1] = float(xyz[3 * v + 1] + weight * (sy * inv - xyz[3 * v + 1]));
            next[3 * v + 2] = float(xyz[3 * v + 2] + weight * (sz * inv - xyz[3 * v + 2]));
        }
        std::copy(next.begin(), next.end(), xyz);
    };
    for (int p = 0; p < pairs; ++p)
    {
        step(lambda);
        step(mu);
    }
    return 1;
}

namespace {

// Runs fn(first, last) over [0, n) in parallel chunks
template <typename F>
void parallelChunks(size_t n, size_t minChunk, F fn)
{
    const size_t hw = std::max(1u, std::thread::hardware_concurrency());
    const size_t threads = std::min(hw, std::max<size_t>(1, n / minChunk));
    if (threads <= 1)
    {
        fn(size_t(0), n);
        return;
    }
    std::vector<std::thread> pool;
    const size_t per = (n + threads - 1) / threads;
    for (size_t t = 0; t < threads; ++t)
    {
        const size_t a = t * per, b = std::min(n, a + per);
        if (a >= b) break;
        pool.emplace_back([&fn, a, b]() { fn(a, b); });
    }
    for (auto& th : pool) th.join();
}

typedef std::vector<std::pair<int32_t, double> > CcRow;

class CcSum
{
public:
    explicit CcSum(size_t n) : value(n, 0.0), seen(n, 0) {}
    size_t size() const { return value.size(); }        // (the number of points the weights are over: what another thread's sum is made with)
    void add(const CcRow& row, double c)
    {
        for (const auto& kv : row)
        {
            const size_t k = static_cast<size_t>(kv.first);
            if (!seen[k])
            {
                seen[k] = 1;
                touched.push_back(kv.first);
            }
            value[k] += c * kv.second;
        }
    }
    CcRow take()
    {
        CcRow out;
        out.reserve(touched.size());
        for (int32_t k : touched)
        {
            out.emplace_back(k, value[static_cast<size_t>(k)]);
            value[static_cast<size_t>(k)] = 0.0;
            seen[static_cast<size_t>(k)] = 0;
        }
        touched.clear();
        return out;
    }
private:
    std::vector<double> value;
    std::vector<char> seen;
    std::vector<int32_t> touched;
};

struct CcMesh
{
    std::vector<CcRow> verts;
    std::vector<std::array<int32_t, 4> > faces;
    std::vector<int32_t> kind;
    std::vector<std::pair<int32_t, int32_t> > creases;          // (a < b)
    std::vector<int32_t> quad;                                   // the quadrilateral of the first mesh each face is part of
    std::vector<std::array<double, 8> > corner;                  // (s, t) of its four corners in that quadrilateral
};

uint64_t ccEdgeKey(int32_t a, int32_t b)
{
    const uint32_t lo = static_cast<uint32_t>(a < b ? a : b), hi = static_cast<uint32_t>(a < b ? b : a);
    return (static_cast<uint64_t>(lo) << 32) | hi;
}

// the neighbours along crease edges of every vertex
std::vector<std::vector<int32_t> > ccCreaseNeighbours(size_t nv, const std::vector<std::pair<int32_t, int32_t> >& creases)
{
    std::vector<std::vector<int32_t> > out(nv);
    for (const auto& c : creases)
    {
        out[static_cast<size_t>(c.first)].push_back(c.second);
        out[static_cast<size_t>(c.second)].push_back(c.first);
    }
    return out;
}

struct CcEdgeTable
{
    std::vector<uint64_t> keys;
    std::vector<int32_t> ids;
    size_t mask;
    explicit CcEdgeTable(size_t most)          // (`most`: no more edges than this are put in)
    {
        size_t cap = 64;
        while (cap < most * 2) cap <<= 1;
        keys.assign(cap, ~uint64_t(0));
        ids.assign(cap, -1);
        mask = cap - 1;
    }
    size_t slot(uint64_t key) const
    {
        size_t i = static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> 32) & mask;
        while (keys[i] != ~uint64_t(0) && keys[i] != key) i = (i + 1) & mask;
        return i;
    }
    int32_t at(uint64_t key) const { return ids[slot(key)]; }
};

struct CcLists
{
    struct Range
    {
        const int32_t* a;
        const int32_t* b;
        const int32_t* begin() const { return a; }
        const int32_t* end() const { return b; }
        size_t size() const { return static_cast<size_t>(b - a); }
    };
    std::vector<int32_t> start, item;
    Range operator[](size_t v) const { return Range{item.data() + start[v], item.data() + start[v + 1]}; }
};

// `each(add)` calls add(vertex, value) for every entry; it is run once to count and once to place, so the values of a vertex keep the order they are given in
template <typename F>
CcLists ccLists(size_t nv, F each)
{
    CcLists out;
    out.start.assign(nv + 1, 0);
    each([&](int32_t v, int32_t) { ++out.start[static_cast<size_t>(v) + 1]; });
    for (size_t v = 0; v < nv; ++v) out.start[v + 1] += out.start[v];
    out.item.resize(static_cast<size_t>(out.start[nv]));
    std::vector<int32_t> place(out.start.begin(), out.start.end() - 1);
    each([&](int32_t v, int32_t value) { out.item[static_cast<size_t>(place[static_cast<size_t>(v)]++)] = value; });
    return out;
}

// One step of Catmull-Clark with creases on a mesh of quadrilaterals, the rule of morph.py's _cc_step; false where the mesh is not closed
bool ccStep(const CcMesh& in, CcMesh& out, CcSum& sum)
{
    const size_t nv = in.verts.size();
    const size_t nf = in.faces.size();
    // the edges in the order they are first met, and the two faces of each
    CcEdgeTable edgeId(nf * 4);
    std::vector<std::pair<int32_t, int32_t> > edgeEnds;
    std::vector<std::array<int32_t, 3> > edgeFaces;                  // (face, face, how many)
    edgeEnds.reserve(nf * 2);
    edgeFaces.reserve(nf * 2);
    for (size_t fi = 0; fi < nf; ++fi)
    {
        const auto& f = in.faces[fi];
        for (int k = 0; k < 4; ++k)
        {
            const int32_t a = f[k], b = f[(k + 1) % 4];
            const uint64_t key = ccEdgeKey(a, b);
            const size_t at = edgeId.slot(key);
            if (edgeId.keys[at] != key)
            {
                edgeId.keys[at] = key;
                edgeId.ids[at] = static_cast<int32_t>(edgeEnds.size());
                edgeEnds.emplace_back(a < b ? a : b, a < b ? b : a);
                edgeFaces.push_back({-1, -1, 0});
            }
            auto& ef = edgeFaces[static_cast<size_t>(edgeId.ids[at])];
            if (ef[2] >= 2) return false;
            ef[static_cast<size_t>(ef[2])] = static_cast<int32_t>(fi);
            ef[2] += 1;
        }
    }
    for (const auto& ef : edgeFaces)
    {
        if (ef[2] != 2) return false;
    }
    const size_t ne = edgeEnds.size();
    std::vector<uint64_t> creaseSet;
    creaseSet.reserve(in.creases.size());
    for (const auto& c : in.creases) creaseSet.push_back(ccEdgeKey(c.first, c.second));
    std::sort(creaseSet.begin(), creaseSet.end());
    auto isCrease = [&](int32_t a, int32_t b) { return std::binary_search(creaseSet.begin(), creaseSet.end(), ccEdgeKey(a, b)); };

    constexpr size_t kChunk = 1500;
    std::vector<CcRow> fpts(nf), ev(ne);
    parallelChunks(nf, kChunk, [&](size_t first, size_t last) {
        CcSum local(sum.size());
        for (size_t fi = first; fi < last; ++fi)
        {
            for (int k = 0; k < 4; ++k) local.add(in.verts[static_cast<size_t>(in.faces[fi][k])], 1.0 / 4.0);
            fpts[fi] = local.take();
        }
    });
    parallelChunks(ne, kChunk, [&](size_t first, size_t last) {
        CcSum local(sum.size());
        for (size_t e = first; e < last; ++e)
        {
            const int32_t a = edgeEnds[e].first, b = edgeEnds[e].second;
            if (isCrease(a, b))
            {
                local.add(in.verts[static_cast<size_t>(a)], 0.5);
                local.add(in.verts[static_cast<size_t>(b)], 0.5);
            }
            else
            {
                local.add(in.verts[static_cast<size_t>(a)], 0.25);
                local.add(in.verts[static_cast<size_t>(b)], 0.25);
                local.add(fpts[static_cast<size_t>(edgeFaces[e][0])], 0.25);
                local.add(fpts[static_cast<size_t>(edgeFaces[e][1])], 0.25);
            }
            ev[e] = local.take();
        }
    });
    const CcLists vfaces = ccLists(nv, [&](auto add) {
        for (size_t fi = 0; fi < nf; ++fi)
            for (int k = 0; k < 4; ++k) add(in.faces[fi][k], static_cast<int32_t>(fi));
    });
    const CcLists vedges = ccLists(nv, [&](auto add) {
        for (size_t e = 0; e < ne; ++e)
        {
            add(edgeEnds[e].first, edgeEnds[e].second);
            add(edgeEnds[e].second, edgeEnds[e].first);
        }
    });
    const auto cnb = ccCreaseNeighbours(nv, in.creases);
    for (size_t v = 0; v < nv; ++v)
    {
        const size_t n = vedges[v].size();
        if (n < 2 || vfaces[v].size() != n) return false;
    }
    out.verts.clear();
    out.verts.resize(nv + ne + nf);
    parallelChunks(nv, kChunk, [&](size_t first, size_t last) {
        CcSum local(sum.size());
        for (size_t v = first; v < last; ++v)
        {
            const size_t n = vedges[v].size();
            if (in.kind[v] == 1 || (in.kind[v] == 0 && cnb[v].size() >= 3))
            {
                out.verts[v] = in.verts[v];
                continue;
            }
            if (in.kind[v] == 0 && cnb[v].size() == 2)
            {
                local.add(in.verts[v], 0.75);
                local.add(in.verts[static_cast<size_t>(cnb[v][0])], 0.125);
                local.add(in.verts[static_cast<size_t>(cnb[v][1])], 0.125);
                out.verts[v] = local.take();
                continue;
            }
            const double nn = static_cast<double>(n);
            const double n2 = 1.0 / (nn * nn);
            local.add(in.verts[v], (nn - 2.0) / nn);
            for (int32_t w : vedges[v]) local.add(in.verts[static_cast<size_t>(w)], n2);
            for (int32_t fi : vfaces[v]) local.add(fpts[static_cast<size_t>(fi)], n2);
            out.verts[v] = local.take();
        }
    });
    for (size_t e = 0; e < ne; ++e) out.verts[nv + e] = std::move(ev[e]);
    for (size_t fi = 0; fi < nf; ++fi) out.verts[nv + ne + fi] = std::move(fpts[fi]);
    const int32_t fbase = static_cast<int32_t>(nv + ne);
    out.faces.clear();
    out.faces.reserve(nf * 4);
    out.quad.clear();
    out.quad.reserve(nf * 4);
    out.corner.clear();
    out.corner.reserve(nf * 4);
    for (size_t fi = 0; fi < nf; ++fi)
    {
        const auto& f = in.faces[fi];
        const auto& pts = in.corner[fi];
        const double midS = (pts[0] + pts[2] + pts[4] + pts[6]) / 4.0;
        const double midT = (pts[1] + pts[3] + pts[5] + pts[7]) / 4.0;
        for (int k = 0; k < 4; ++k)
        {
            const int32_t eNext = static_cast<int32_t>(nv) + edgeId.at(ccEdgeKey(f[k], f[(k + 1) % 4]));
            const int32_t ePrev = static_cast<int32_t>(nv) + edgeId.at(ccEdgeKey(f[(k + 3) % 4], f[k]));
            out.faces.push_back({f[k], eNext, fbase + static_cast<int32_t>(fi), ePrev});
            out.quad.push_back(in.quad[fi]);
            const int kn = (k + 1) % 4, kp = (k + 3) % 4;
            out.corner.push_back({pts[2 * k], pts[2 * k + 1],
                                  (pts[2 * k] + pts[2 * kn]) / 2.0, (pts[2 * k + 1] + pts[2 * kn + 1]) / 2.0,
                                  midS, midT,
                                  (pts[2 * k] + pts[2 * kp]) / 2.0, (pts[2 * k + 1] + pts[2 * kp + 1]) / 2.0});
        }
    }
    out.creases.clear();
    out.creases.reserve(in.creases.size() * 2);
    for (const auto& c : in.creases)
    {
        const int32_t e = static_cast<int32_t>(nv) + edgeId.at(ccEdgeKey(c.first, c.second));
        out.creases.emplace_back(c.first < e ? c.first : e, c.first < e ? e : c.first);
        out.creases.emplace_back(c.second < e ? c.second : e, c.second < e ? e : c.second);
    }
    out.kind = in.kind;
    out.kind.resize(nv + ne + nf, 0);
    return true;
}

// The limit position of every vertex of a mesh of quadrilaterals as the weights of its points: (n^2 v + 4 sum of its edge neighbours + sum of its diagonal neighbours) / (n (n + 5)), a corner itself, a point with two crease edges (e1 + 4 v + e2) / 6
std::vector<CcRow> ccLimit(const CcMesh& m, CcSum& sum)
{
    const size_t nv = m.verts.size();
    const CcLists ens = ccLists(nv, [&](auto add) {
        for (const auto& q : m.faces)
            for (int k = 0; k < 4; ++k)
            {
                add(q[k], q[(k + 1) % 4]);
                add(q[k], q[(k + 3) % 4]);
            }
    });
    const CcLists dns = ccLists(nv, [&](auto add) {
        for (const auto& q : m.faces)
            for (int k = 0; k < 4; ++k) add(q[k], q[(k + 2) % 4]);
    });
    auto unique = [](std::vector<int32_t>& list) {
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    };
    const auto cnb = ccCreaseNeighbours(nv, m.creases);
    std::vector<CcRow> out(nv);
    parallelChunks(nv, 1500, [&](size_t first, size_t last) {
        CcSum local(sum.size());
        std::vector<int32_t> en, dn;
        for (size_t v = first; v < last; ++v)
        {
            if (m.kind[v] == 1 || (m.kind[v] == 0 && cnb[v].size() >= 3))
            {
                out[v] = m.verts[v];
                continue;
            }
            if (m.kind[v] == 0 && cnb[v].size() == 2)
            {
                local.add(m.verts[v], 4.0 / 6.0);
                local.add(m.verts[static_cast<size_t>(cnb[v][0])], 1.0 / 6.0);
                local.add(m.verts[static_cast<size_t>(cnb[v][1])], 1.0 / 6.0);
                out[v] = local.take();
                continue;
            }
            en.assign(ens[v].begin(), ens[v].end());
            dn.assign(dns[v].begin(), dns[v].end());
            unique(en);
            unique(dn);
            const double n = static_cast<double>(en.size());
            const double denom = n * (n + 5.0);
            local.add(m.verts[v], n * n / denom);
            for (int32_t e : en) local.add(m.verts[static_cast<size_t>(e)], 4.0 / denom);
            for (int32_t d : dn) local.add(m.verts[static_cast<size_t>(d)], 1.0 / denom);
            out[v] = local.take();
        }
    });
    return out;
}

}   // anonymous namespace

struct libfive_cc_levels_s
{
    std::vector<int32_t> rowStart, column, quads, parent;
    std::vector<double> weight, corner;
};

namespace {

// `level` - 1 steps of the rule from the first mesh, then the limit position of every vertex of the last mesh (`a`).  False where a number is out of range or the mesh is not closed
bool ccRun(int32_t vertex_count, int32_t quad_count, const int32_t* quads, const int32_t* kind, int32_t crease_count, const int32_t* creases, int32_t level,
           CcMesh& a, std::vector<CcRow>& limit)
{
    a.verts.resize(static_cast<size_t>(vertex_count));
    for (int32_t i = 0; i < vertex_count; ++i) a.verts[static_cast<size_t>(i)].emplace_back(i, 1.0);
    a.faces.resize(static_cast<size_t>(quad_count));
    a.quad.resize(static_cast<size_t>(quad_count));
    a.corner.resize(static_cast<size_t>(quad_count));
    for (int32_t i = 0; i < quad_count; ++i)
    {
        for (int k = 0; k < 4; ++k)
        {
            const int32_t v = quads[4 * i + k];
            if (v < 0 || v >= vertex_count) return false;
            a.faces[static_cast<size_t>(i)][static_cast<size_t>(k)] = v;
        }
        a.quad[static_cast<size_t>(i)] = i;
        a.corner[static_cast<size_t>(i)] = {0.0, 0.0, 1.0, 0.0, 1.0, 1.0, 0.0, 1.0};
    }
    a.kind.assign(kind, kind + vertex_count);
    for (int32_t i = 0; i < crease_count; ++i)
    {
        const int32_t x = creases[2 * i], y = creases[2 * i + 1];
        if (x < 0 || y < 0 || x >= vertex_count || y >= vertex_count) return false;
        a.creases.emplace_back(x < y ? x : y, x < y ? y : x);
    }
    CcSum sum(static_cast<size_t>(vertex_count));         // (the points the weights are over are those of the first mesh)
    CcMesh b;
    for (int32_t step = 1; step < level; ++step)
    {
        if (!ccStep(a, b, sum)) return false;
        std::swap(a, b);
    }
    limit = ccLimit(a, sum);
    return true;
}

libfive_cc_levels_t* ccPack(const CcMesh& a, const std::vector<CcRow>& limit)
{
    auto* out = new libfive_cc_levels_s();
    out->rowStart.reserve(limit.size() + 1);
    out->rowStart.push_back(0);
    for (const auto& row : limit)
    {
        for (const auto& kv : row)
        {
            if (std::fabs(kv.second) > 1e-9)
            {
                out->column.push_back(kv.first);
                out->weight.push_back(kv.second);
            }
        }
        out->rowStart.push_back(static_cast<int32_t>(out->column.size()));
    }
    out->quads.reserve(a.faces.size() * 4);
    for (const auto& f : a.faces) out->quads.insert(out->quads.end(), f.begin(), f.end());
    out->parent = a.quad;
    out->corner.reserve(a.corner.size() * 8);
    for (const auto& c : a.corner) out->corner.insert(out->corner.end(), c.begin(), c.end());
    return out;
}

}   // anonymous namespace

libfive_cc_levels_t* libfive_cc_levels(int32_t vertex_count, int32_t quad_count, const int32_t* quads, const int32_t* kind,
                                       int32_t crease_count, const int32_t* creases, int32_t level)
{
    if (vertex_count < 1 || quad_count < 1 || level < 1 || !quads || !kind) return nullptr;
    try
    {
        CcMesh a;
        std::vector<CcRow> limit;
        if (!ccRun(vertex_count, quad_count, quads, kind, crease_count, creases, level, a, limit)) return nullptr;
        return ccPack(a, limit);
    }
    catch (const std::exception&)
    {
        return nullptr;                 // (a crease that is no edge, no memory: the caller says the mesh is no closed surface)
    }
}

// AN EDGE FROM A CORNER TO A SMOOTH POINT ROUNDS OUT (morph.py _subdiv_topology): the surface with such edges sharp all along (`creases`) is blended into the one with them smooth (`plain`: the creases without them), vertex for vertex -- the same steps give the
// same vertices -- by how much of a corner there is: `share`, one number for each point of the first mesh (1 at a corner of the cage, 0 at the other points of the cage, their means on the points of the edges and faces), smoothed over the mesh with the points
// of the cage (the first `held`) held.  Where it is kFadeTo or more (round the corners) the surface is the sharp one, where it is kFadeFrom or less (round the smooth points, which stay exactly the points) the smooth one.  A crease that stopped half way along
// the edge left a ragged spot at its end, with bends inward
libfive_cc_levels_t* libfive_cc_levels_faded(int32_t vertex_count, int32_t quad_count, const int32_t* quads, const int32_t* kind, int32_t crease_count, const int32_t* creases,
                                             int32_t plain_count, const int32_t* plain, int32_t held, const double* share, int32_t level)
{
    constexpr double kFadeFrom = 0.3, kFadeTo = 0.9;
    if (vertex_count < 1 || quad_count < 1 || level < 1 || !quads || !kind || !share || held < 0 || held > vertex_count) return nullptr;
    try
    {
        CcMesh a, b, c;
        std::vector<CcRow> sharp, smooth, spread;
        std::vector<int32_t> hold(static_cast<size_t>(vertex_count), 0);
        std::fill(hold.begin(), hold.begin() + held, 1);
        bool okSharp = false, okSmooth = false, okSpread = false;
        std::thread second([&]() {
            try { okSmooth = ccRun(vertex_count, quad_count, quads, kind, plain_count, plain, level, b, smooth); }
            catch (const std::exception&) { okSmooth = false; }
        });
        std::thread third([&]() {
            try { okSpread = ccRun(vertex_count, quad_count, quads, hold.data(), 0, nullptr, level, c, spread); }
            catch (const std::exception&) { okSpread = false; }
        });
        try { okSharp = ccRun(vertex_count, quad_count, quads, kind, crease_count, creases, level, a, sharp); }
        catch (const std::exception&) { okSharp = false; }
        second.join();
        third.join();
        if (!okSharp || !okSmooth || !okSpread) return nullptr;
        if (sharp.size() != smooth.size() || sharp.size() != spread.size()) return nullptr;
        CcSum sum(static_cast<size_t>(vertex_count));
        for (size_t v = 0; v < sharp.size(); ++v)
        {
            double s = 0.0;
            for (const auto& kv : spread[v]) s += kv.second * share[kv.first];
            const double u = std::min(1.0, std::max(0.0, (s - kFadeFrom) / (kFadeTo - kFadeFrom)));
            const double w = u * u * (3.0 - 2.0 * u);
            if (w <= 0.0) sharp[v] = std::move(smooth[v]);
            else if (w < 1.0)
            {
                sum.add(sharp[v], w);
                sum.add(smooth[v], 1.0 - w);
                sharp[v] = sum.take();
            }
        }
        return ccPack(a, sharp);
    }
    catch (const std::exception&)
    {
        return nullptr;
    }
}

void libfive_cc_sizes(const libfive_cc_levels_t* r, int32_t* vertex_count, int32_t* weight_count, int32_t* quad_count)
{
    *vertex_count = static_cast<int32_t>(r->rowStart.size()) - 1;
    *weight_count = static_cast<int32_t>(r->column.size());
    *quad_count = static_cast<int32_t>(r->parent.size());
}

void libfive_cc_copy(const libfive_cc_levels_t* r, int32_t* row_start, int32_t* column, double* weight, int32_t* quads,
                     int32_t* parent, double* corner)
{
    std::copy(r->rowStart.begin(), r->rowStart.end(), row_start);
    std::copy(r->column.begin(), r->column.end(), column);
    std::copy(r->weight.begin(), r->weight.end(), weight);
    std::copy(r->quads.begin(), r->quads.end(), quads);
    std::copy(r->parent.begin(), r->parent.end(), parent);
    std::copy(r->corner.begin(), r->corner.end(), corner);
}

void libfive_cc_free(libfive_cc_levels_t* r)
{
    delete r;
}

bool libfive_weighted_points(const double* controls, int32_t control_count, int32_t point_count, const int32_t* start,
                             const int32_t* column, const double* weight, float* out)
{
    if (!controls || !start || !column || !weight || !out || control_count < 0 || point_count < 0) return false;
    for (int32_t i = 0; i < point_count; ++i)
    {
        double p[3] = {0, 0, 0};
        for (int32_t k = start[i]; k < start[i + 1]; ++k)
        {
            const int32_t c = column[k];
            if (c < 0 || c >= control_count) return false;
            for (int a = 0; a < 3; ++a) p[a] += weight[k] * controls[3 * c + a];
        }
        for (int a = 0; a < 3; ++a) out[3 * i + a] = static_cast<float>(p[a]);
    }
    return true;
}

// THE CONTROL POINTS OF A BODY OF POINTS (morph.py _subdiv_topology).  The control point at point i is  C_i = sum_j B_ij P_j  where the row B_i is the solution y of  G y = L e_i,  G = L L^T + mu I
// (L the limit weights: row k says what the limit position of point k is made of), kept for the points within `reach` edges of i and made to add up to 1 -- the minimal solution of "the limit of the
// control points is the points" over the points near i.  Solving it for every point at once is a dense matrix of the size of the body (cubic in the number of points: 240 points were seconds of Python
// and the limit of the body); the solution of a row dies out quickly with the distance from i (3e-7 at two edges more than the reach), so it is found on a PATCH: a cluster of `cluster` points is
// taken together with every point within `reach + halo` edges of it, G and the right hand sides are cut to those points and solved once (Cholesky) for all the points of the cluster.  A body
// of at most kWholeBody points is ONE patch -- the dense solution, exactly -- so the bodies made until now are as they were; a larger one is made of patches, in time proportional to its size.
libfive_cc_levels_t* libfive_cc_controls(int32_t vertex_count, const int32_t* l_start, const int32_t* l_column, const double* l_weight,
                                         const int32_t* near_start, const int32_t* near_column, const int32_t* sharp,
                                         int32_t reach, int32_t halo, int32_t cluster)
{
    if (vertex_count < 1 || !l_start || !l_column || !l_weight || !near_start || !near_column || !sharp || reach < 0 || halo < 0 || cluster < 1) return nullptr;
    try
    {
        constexpr int32_t kWholeBody = 400;
        constexpr double kRegularisation = 1e-7;
        const size_t N = static_cast<size_t>(vertex_count);
        if (vertex_count <= kWholeBody)
        {
            halo = vertex_count;                  // (every point is in every patch: one solution, the dense one)
            cluster = vertex_count;
        }
        std::vector<std::vector<int32_t>> near(N);
        for (size_t v = 0; v < N; ++v)
        {
            near[v].assign(near_column + near_start[v], near_column + near_start[v + 1]);
            std::sort(near[v].begin(), near[v].end());
            near[v].erase(std::unique(near[v].begin(), near[v].end()), near[v].end());
            for (int32_t w : near[v])
                if (w < 0 || w >= vertex_count) return nullptr;
        }
        for (size_t k = 0; k < static_cast<size_t>(l_start[N]); ++k)
            if (l_column[k] < 0 || l_column[k] >= vertex_count) return nullptr;
        std::vector<int32_t> mark(N, -1);
        // (every point within `depth` edges of the points `start`: the points, then the next ring, and so on)
        const auto ball = [&](const std::vector<int32_t>& start, int32_t depth) {
            std::vector<int32_t> seen(start);
            for (int32_t s : start) mark[static_cast<size_t>(s)] = 0;
            size_t from = 0;
            for (int32_t d = 1; d <= depth; ++d)
            {
                const size_t to = seen.size();
                if (from == to) break;
                for (size_t k = from; k < to; ++k)
                    for (int32_t w : near[static_cast<size_t>(seen[k])])
                        if (mark[static_cast<size_t>(w)] < 0)
                        {
                            mark[static_cast<size_t>(w)] = d;
                            seen.push_back(w);
                        }
                from = to;
            }
            for (int32_t v : seen) mark[static_cast<size_t>(v)] = -1;
            return seen;
        };
        std::vector<std::vector<std::pair<int32_t, double>>> rows(N);
        std::vector<char> left(N, 0);
        for (size_t v = 0; v < N; ++v)
        {
            if (sharp[v]) rows[v].emplace_back(static_cast<int32_t>(v), 1.0);        // (a corner is its own control point, exactly)
            else left[v] = 1;
        }
        std::vector<double> scatter(N, 0.0);
        std::vector<int32_t> pos(N, -1), member(N, -1);
        for (size_t seed = 0; seed < N; ++seed)
        {
            if (!left[seed]) continue;
            // (a cluster: the seed and the points next to it, ring by ring, that no cluster has)
            std::vector<int32_t> group{static_cast<int32_t>(seed)};
            left[seed] = 0;
            std::vector<int32_t> frontier = group;
            while (!frontier.empty() && group.size() < static_cast<size_t>(cluster))
            {
                std::vector<int32_t> next;
                for (int32_t u : frontier)
                    for (int32_t w : near[static_cast<size_t>(u)])
                        if (left[static_cast<size_t>(w)] && group.size() < static_cast<size_t>(cluster))
                        {
                            left[static_cast<size_t>(w)] = 0;
                            group.push_back(w);
                            next.push_back(w);
                        }
                frontier.swap(next);
            }
            std::vector<int32_t> patch = ball(group, reach + halo);
            std::sort(patch.begin(), patch.end());
            const size_t p = patch.size();
            for (size_t a = 0; a < p; ++a) pos[static_cast<size_t>(patch[a])] = static_cast<int32_t>(a);
            for (size_t m = 0; m < group.size(); ++m) member[static_cast<size_t>(group[m])] = static_cast<int32_t>(m);
            // (G = L L^T + mu I on the patch: the dot products of the rows of L of its points)
            std::vector<double> G(p * p, 0.0);
            for (size_t a = 0; a < p; ++a)
            {
                const size_t va = static_cast<size_t>(patch[a]);
                for (int32_t k = l_start[va]; k < l_start[va + 1]; ++k) scatter[static_cast<size_t>(l_column[k])] += l_weight[k];
                for (size_t b = a; b < p; ++b)
                {
                    const size_t vb = static_cast<size_t>(patch[b]);
                    double s = 0.0;
                    for (int32_t k = l_start[vb]; k < l_start[vb + 1]; ++k) s += scatter[static_cast<size_t>(l_column[k])] * l_weight[k];
                    G[a * p + b] = G[b * p + a] = s;
                }
                G[a * p + a] += kRegularisation;
                for (int32_t k = l_start[va]; k < l_start[va + 1]; ++k) scatter[static_cast<size_t>(l_column[k])] = 0.0;
            }
            // (the right hand sides: the column of L at each point of the cluster, cut to the patch)
            std::vector<double> rhs(group.size() * p, 0.0);
            for (size_t a = 0; a < p; ++a)
            {
                const size_t va = static_cast<size_t>(patch[a]);
                for (int32_t k = l_start[va]; k < l_start[va + 1]; ++k)
                {
                    const int32_t m = member[static_cast<size_t>(l_column[k])];
                    if (m >= 0) rhs[static_cast<size_t>(m) * p + a] += l_weight[k];
                }
            }
            // (Cholesky, in place in the lower triangle of G)
            for (size_t i = 0; i < p; ++i)
                for (size_t j = 0; j <= i; ++j)
                {
                    double s = G[i * p + j];
                    for (size_t k = 0; k < j; ++k) s -= G[i * p + k] * G[j * p + k];
                    if (i == j)
                    {
                        if (!(s > 0.0)) return nullptr;
                        G[i * p + i] = std::sqrt(s);
                    }
                    else G[i * p + j] = s / G[j * p + j];
                }
            std::vector<double> y(p);
            for (size_t m = 0; m < group.size(); ++m)
            {
                double* r = &rhs[m * p];
                for (size_t i = 0; i < p; ++i)
                {
                    double s = r[i];
                    for (size_t k = 0; k < i; ++k) s -= G[i * p + k] * y[k];
                    y[i] = s / G[i * p + i];
                }
                for (size_t i = p; i-- > 0;)
                {
                    double s = y[i];
                    for (size_t k = i + 1; k < p; ++k) s -= G[k * p + i] * r[k];
                    r[i] = s / G[i * p + i];
                }
                // (the row of the control point: the points within the reach, adding up to 1)
                const int32_t i0 = group[m];
                std::vector<int32_t> within = ball(std::vector<int32_t>{i0}, reach);
                std::sort(within.begin(), within.end());
                double total = 0.0;
                for (int32_t j : within) total += r[static_cast<size_t>(pos[static_cast<size_t>(j)])];
                if (!(std::fabs(total) > 1e-12)) return nullptr;
                for (int32_t j : within)
                {
                    const double w = r[static_cast<size_t>(pos[static_cast<size_t>(j)])];
                    if (std::fabs(w) > 1e-9) rows[static_cast<size_t>(i0)].emplace_back(j, w / total);
                }
            }
            for (int32_t v : patch) pos[static_cast<size_t>(v)] = -1;
            for (int32_t v : group) member[static_cast<size_t>(v)] = -1;
        }
        auto* out = new libfive_cc_levels_s();
        out->rowStart.reserve(N + 1);
        out->rowStart.push_back(0);
        for (const auto& row : rows)
        {
            for (const auto& kv : row)
            {
                out->column.push_back(kv.first);
                out->weight.push_back(kv.second);
            }
            out->rowStart.push_back(static_cast<int32_t>(out->column.size()));
        }
        return out;
    }
    catch (const std::exception&)
    {
        return nullptr;
    }
}

libfive_tree libfive_mesh_patch(const float* xyz, uint32_t vertex_count, const uint32_t* tri,
                                uint32_t tri_count, const uint8_t* selected, libfive_mesh_import_info* info)
{
    bool ok = false;
    std::string error;
    mesh::MeshImportInfo mi;
    Tree t = mesh::patchTreeFromArrays(xyz, vertex_count, tri, tri_count, selected, mi, ok, error);
    return finishMeshImport(std::move(t), ok, error, mi, info);
}

static libfive_tree finishMeshImport(Tree t, bool ok, const std::string& error,
                                     const mesh::MeshImportInfo& mi,
                                     libfive_mesh_import_info* info)
{
    if (!ok)
    {
        g_mesh_last_message = error;
        return nullptr;
    }

    std::ostringstream msg;
    msg << mi.triangles << " triangles, " << mi.components << " shell"
        << (mi.components == 1 ? "" : "s");
    if (mi.watertight)
    {
        msg << ", watertight";
    }
    else
    {
        msg << "; NOT watertight (" << mi.boundaryEdges << " open edge"
            << (mi.boundaryEdges == 1 ? "" : "s") << ", " << mi.nonManifoldEdges
            << " non-manifold): inside/outside is estimated";
    }
    if (mi.reoriented)
    {
        msg << "; " << mi.reoriented << " triangle" << (mi.reoriented == 1 ? "" : "s")
            << " re-oriented";
    }
    if (mi.dropped)
    {
        msg << "; " << mi.dropped << " degenerate/duplicate triangle"
            << (mi.dropped == 1 ? "" : "s") << " dropped";
    }
    g_mesh_last_message = msg.str();

    if (info)
    {
        info->triangles = static_cast<uint32_t>(mi.triangles);
        info->vertices = static_cast<uint32_t>(mi.vertices);
        info->components = static_cast<uint32_t>(mi.components);
        info->boundary_edges = static_cast<uint32_t>(mi.boundaryEdges);
        info->nonmanifold_edges = static_cast<uint32_t>(mi.nonManifoldEdges);
        info->reoriented = static_cast<uint32_t>(mi.reoriented);
        info->dropped = static_cast<uint32_t>(mi.dropped);
        info->watertight = mi.watertight;
        info->winding_sign = mi.windingSign;
        info->bounds.X = {static_cast<float>(mi.lower[0]), static_cast<float>(mi.upper[0])};
        info->bounds.Y = {static_cast<float>(mi.lower[1]), static_cast<float>(mi.upper[1])};
        info->bounds.Z = {static_cast<float>(mi.lower[2]), static_cast<float>(mi.upper[2])};
    }
    return t.release();
}

const char* libfive_import_mesh_last_message(void)
{
    return g_mesh_last_message.c_str();
}

// A new[]-allocated copy (NULL for an empty string), for the part structs
static char* copyString(const std::string& s)
{
    if (s.empty()) return nullptr;
    char* out = new char[s.size() + 1];
    std::memcpy(out, s.c_str(), s.size() + 1);
    return out;
}

int libfive_step_import_version(void)
{
    return libfive::step::kImportVersion;
}

void libfive_step_parts_delete(libfive_step_parts* parts)
{
    if (parts) {
        for (uint32_t i = 0; i < parts->count; i++) {
            delete[] parts->parts[i].error;
            delete[] parts->parts[i].name;
        }
        delete[] parts->parts;
        delete parts;
    }
}

libfive_step_parts* libfive_import_step_parts_reconstructed(const char* filename)
{
    return libfive_import_step_parts_reconstructed_only(filename, nullptr, 0);
}

libfive_step_parts* libfive_import_step_parts_reconstructed_only(const char* filename, const int32_t* solids,
                                                                 uint32_t count)
{
    bool ok = false;
    std::string error;
    int numSolids = 0, numFacesResolved = 0, numFacesSkipped = 0;
    int numReconstructed = 0, numOracleFallback = 0;
    std::vector<int> only;
    if (solids) only.assign(solids, solids + count);
    std::vector<step::StepPart> parts = step::importStepTreePartsReconstructed(
        filename, ok, error, &numSolids, &numFacesResolved, &numFacesSkipped,
        &numReconstructed, &numOracleFallback, solids ? &only : nullptr);

    std::ostringstream msg;
    if (ok) {
        msg << "Imported " << numSolids << " solid(s), " << numFacesResolved
            << " face(s) as " << parts.size() << " separate part(s) ("
            << numReconstructed << " reconstructed as native CSG";
        if (numOracleFallback > 0) {
            msg << ", " << numOracleFallback << " FAILED (no B-spline/Oracle fallback -- "
                   "see each part's own error)";
        }
        msg << ")";
        if (numFacesSkipped > 0) {
            msg << " (" << numFacesSkipped << " face(s) skipped: unsupported surface type)";
        }
    } else {
        msg << error;
    }
    g_step_last_message = msg.str();

    if (!ok) {
        return nullptr;
    }

    auto* out = new libfive_step_parts;
    out->count = static_cast<uint32_t>(parts.size());
    out->parts = out->count ? new libfive_step_part[out->count] : nullptr;
    for (size_t i = 0; i < parts.size(); i++) {
        out->parts[i].tree = parts[i].tree.release();
        out->parts[i].bounds.X = {static_cast<float>(parts[i].boundMin.x()),
                                   static_cast<float>(parts[i].boundMax.x())};
        out->parts[i].bounds.Y = {static_cast<float>(parts[i].boundMin.y()),
                                   static_cast<float>(parts[i].boundMax.y())};
        out->parts[i].bounds.Z = {static_cast<float>(parts[i].boundMin.z()),
                                   static_cast<float>(parts[i].boundMax.z())};
        out->parts[i].error = copyString(parts[i].error);
        out->parts[i].name = copyString(parts[i].name);
        out->parts[i].marker = parts[i].marker.is_valid() ? parts[i].marker.release() : nullptr;
        out->parts[i].solid = parts[i].solid;
        out->parts[i].instance = parts[i].instance;
        out->parts[i].detail = parts[i].detail;
        out->parts[i].area_flat = parts[i].areaFlat;
        out->parts[i].area_curved = parts[i].areaCurved;
    }
    return out;
}

libfive_mesh* libfive_step_exact_surface(const char* filename, int solid, int instance,
                                         const double* m, int turn_samples)
{
    step::ExactSpec spec;
    spec.path = filename;
    spec.solid = solid;
    spec.instance = instance;
    if (m) {
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++) spec.transform(r, c) = m[r * 4 + c];
    }
    spec.turnSamples = turn_samples > 0 ? turn_samples : 64;
    const step::ExactPiece piece = step::exactSurface(spec);
    if (!piece.error.empty()) {
        g_step_last_message = piece.error;
        return nullptr;
    }
    g_step_last_message = "exact surface: " + std::to_string(piece.tris.size()) + " triangles";
    auto out = new libfive_mesh;
    out->vert_count = uint32_t(piece.verts.size());
    out->tri_count = uint32_t(piece.tris.size());
    out->verts = new libfive_vec3[piece.verts.size()];
    out->tris = new libfive_tri[piece.tris.size()];
    for (size_t i = 0; i < piece.verts.size(); i++) {
        out->verts[i] = {piece.verts[i].x(), piece.verts[i].y(), piece.verts[i].z()};
    }
    for (size_t i = 0; i < piece.tris.size(); i++) {
        out->tris[i] = {uint32_t(piece.tris[i].x()), uint32_t(piece.tris[i].y()), uint32_t(piece.tris[i].z())};
    }
    return out;
}

int libfive_step_tessellation_version(void)
{
    return libfive::step::kTessellationVersion;
}

void libfive_step_brep_delete(libfive_step_brep* b)
{
    if (!b) return;
    for (uint32_t i = 0; i < b->solid_count; i++) {
        if (b->solids[i].mesh) libfive_mesh_delete(b->solids[i].mesh);
        delete[] b->solids[i].error;
    }
    for (uint32_t i = 0; i < b->instance_count; i++) delete[] b->instances[i].name;
    delete[] b->solids;
    delete[] b->instances;
    delete b;
}

libfive_step_brep* libfive_step_brep_read(const char* filename, int turn_samples)
{
    return libfive_step_brep_read_only(filename, turn_samples, nullptr, 0);
}

libfive_step_brep* libfive_step_brep_read_only(const char* filename, int turn_samples, const int32_t* solids,
                                               uint32_t count)
{
    std::vector<int> only;
    if (solids) only.assign(solids, solids + count);
    const step::BrepParts parts = step::brepParts(filename, turn_samples > 0 ? turn_samples : 64,
                                                  solids ? &only : nullptr);
    if (!parts.error.empty()) {
        g_step_last_message = parts.error;
        return nullptr;
    }
    auto* out = new libfive_step_brep;
    out->solid_count = uint32_t(parts.solids.size());
    out->solids = out->solid_count ? new libfive_step_brep_solid[out->solid_count] : nullptr;
    size_t triangles = 0, failed = 0;
    for (size_t i = 0; i < parts.solids.size(); i++) {
        const step::BrepSolid& s = parts.solids[i];
        libfive_step_brep_solid& o = out->solids[i];
        o.faces = s.faces;
        o.bspline_faces = s.bsplineFaces;
        o.surface = s.surface ? 1 : 0;
        o.error = copyString(s.mesh.error);
        o.mesh = nullptr;
        if (!s.mesh.error.empty()) {
            failed++;
            continue;
        }
        o.mesh = new libfive_mesh;
        o.mesh->vert_count = uint32_t(s.mesh.verts.size());
        o.mesh->tri_count = uint32_t(s.mesh.tris.size());
        o.mesh->verts = new libfive_vec3[s.mesh.verts.size()];
        o.mesh->tris = new libfive_tri[s.mesh.tris.size()];
        for (size_t k = 0; k < s.mesh.verts.size(); k++) {
            o.mesh->verts[k] = {s.mesh.verts[k].x(), s.mesh.verts[k].y(), s.mesh.verts[k].z()};
        }
        for (size_t k = 0; k < s.mesh.tris.size(); k++) {
            o.mesh->tris[k] = {uint32_t(s.mesh.tris[k].x()), uint32_t(s.mesh.tris[k].y()),
                               uint32_t(s.mesh.tris[k].z())};
        }
        triangles += s.mesh.tris.size();
    }
    out->instance_count = uint32_t(parts.instances.size());
    out->instances = out->instance_count ? new libfive_step_brep_instance[out->instance_count] : nullptr;
    for (size_t i = 0; i < parts.instances.size(); i++) {
        const step::BrepInstance& p = parts.instances[i];
        libfive_step_brep_instance& o = out->instances[i];
        o.solid = p.solid;
        o.instance = p.instance;
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) o.linear[r * 3 + c] = p.linear(r, c);
            o.offset[r] = p.offset[r];
        }
        o.name = copyString(p.name);
        o.bounds.X = {static_cast<float>(p.boundMin.x()), static_cast<float>(p.boundMax.x())};
        o.bounds.Y = {static_cast<float>(p.boundMin.y()), static_cast<float>(p.boundMax.y())};
        o.bounds.Z = {static_cast<float>(p.boundMin.z()), static_cast<float>(p.boundMax.z())};
        o.detail = p.detail;
        o.area_flat = p.areaFlat;
        o.area_curved = p.areaCurved;
        o.area_bspline = p.areaBSpline;
    }
    std::ostringstream msg;
    msg << "Tessellated " << parts.solids.size() << " solid(s), " << triangles << " triangle(s), as "
        << parts.instances.size() << " part(s)";
    if (failed) msg << " (" << failed << " could not be tessellated)";
    g_step_last_message = msg.str();
    return out;
}

libfive_tree libfive_tree_remap(libfive_tree p, libfive_tree x, libfive_tree y, libfive_tree z)
{
    return Tree(p).remap(Tree(x), Tree(y), Tree(z)).release();
}

libfive_tree libfive_tree_call(libfive_tree p, libfive_tree x, libfive_tree y, libfive_tree z)
{
    return Tree(p).call(Tree(x), Tree(y), Tree(z)).release();
}

libfive_tree libfive_tree_partial(libfive_tree t, int axis, float oracle_step, int max_call_depth)
{
    const Tree out = libfive::partial_derivative(Tree(t), axis, oracle_step, max_call_depth);
    if (!out.is_valid())
    {
        return nullptr;
    }
    return Tree(out).release();
}

libfive_tree libfive_tree_optimized(libfive_tree t) {
    return Tree(t).optimized().release();
}

float libfive_tree_eval_f(libfive_tree t, libfive_vec3 p)
{
    ArrayEvaluator e((Tree(t)));
    return e.value({p.x, p.y, p.z});
}

void libfive_tree_eval_many(const libfive_tree* trees, int n, float* out)
{
    namespace Op = libfive::Opcode;
    struct Node { int op; int a; int b; };
    std::vector<Node> nodes;
    std::vector<double> value;
    std::unordered_map<const void*, int> slot;
    std::vector<int> result(n > 0 ? size_t(n) : size_t(0), -1);
    std::vector<const Tree::Data*> stack;
    bool direct = true;
    for (int i = 0; i < n && direct; ++i)
    {
        const Tree root(trees[i]);
        const Tree::Data* top = root.get();
        if (!top) { direct = false; break; }
        stack.clear();
        stack.push_back(top);
        while (!stack.empty() && direct)
        {
            const Tree::Data* d = stack.back();
            if (slot.count(d)) { stack.pop_back(); continue; }
            const int op = int(d->op());
            int arity = 0;
            switch (op)
            {
                case Op::CONSTANT: case Op::VAR_FREE: break;
                case Op::CONST_VAR: case Op::OP_SQUARE: case Op::OP_SQRT: case Op::OP_NEG: case Op::OP_SIN: case Op::OP_COS: case Op::OP_ABS: case Op::OP_RECIP:
                    arity = 1;
                    break;
                case Op::OP_ADD: case Op::OP_SUB: case Op::OP_MUL: case Op::OP_DIV: case Op::OP_MIN: case Op::OP_MAX:
                    arity = 2;
                    break;
                default:                                          // (an operation that is not read here: every tree is read by libfive_tree_eval_f)
                    direct = false;
                    continue;
            }
            const Tree::Data* kid[2] = {nullptr, nullptr};
            if (arity > 0) kid[0] = d->lhs().get();
            if (arity > 1) kid[1] = d->rhs().get();
            bool waiting = false;
            for (int k = 0; k < arity; ++k)
            {
                if (!slot.count(kid[k])) { stack.push_back(kid[k]); waiting = true; }
            }
            if (waiting) continue;
            double v = 0.0;
            if (op == Op::CONSTANT) v = double(d->value());
            else if (op == Op::VAR_FREE)
            {
                float known = 0.0f;
                if (!DefaultVars::find(d, known)) { direct = false; continue; }          // (a variable that has no number: libfive_tree_eval_f says so)
                v = double(known);
            }
            Node made;
            made.op = op;
            made.a = arity > 0 ? slot.at(kid[0]) : -1;
            made.b = arity > 1 ? slot.at(kid[1]) : -1;
            slot[d] = int(nodes.size());
            nodes.push_back(made);
            value.push_back(v);
            stack.pop_back();
        }
        if (direct) result[size_t(i)] = slot.at(top);
    }
    if (direct)
    {
        double* val = value.data();
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            const Node& nd = nodes[i];
            switch (nd.op)
            {
                case Op::CONST_VAR: val[i] = val[nd.a]; break;
                case Op::OP_SQUARE: val[i] = val[nd.a] * val[nd.a]; break;
                case Op::OP_SQRT: val[i] = std::sqrt(val[nd.a]); break;
                case Op::OP_NEG: val[i] = -val[nd.a]; break;
                case Op::OP_SIN: val[i] = std::sin(val[nd.a]); break;
                case Op::OP_COS: val[i] = std::cos(val[nd.a]); break;
                case Op::OP_ABS: val[i] = std::fabs(val[nd.a]); break;
                case Op::OP_RECIP: val[i] = 1.0 / val[nd.a]; break;
                case Op::OP_ADD: val[i] = val[nd.a] + val[nd.b]; break;
                case Op::OP_SUB: val[i] = val[nd.a] - val[nd.b]; break;
                case Op::OP_MUL: val[i] = val[nd.a] * val[nd.b]; break;
                case Op::OP_DIV: val[i] = val[nd.a] / val[nd.b]; break;
                case Op::OP_MIN: val[i] = val[nd.a] < val[nd.b] ? val[nd.a] : val[nd.b]; break;
                case Op::OP_MAX: val[i] = val[nd.a] > val[nd.b] ? val[nd.a] : val[nd.b]; break;
                default: break;                                   // (a constant or a variable: its number is in place)
            }
        }
        for (int i = 0; i < n; ++i) out[i] = float(val[result[size_t(i)]]);
        return;
    }
    libfive_vec3 zero;
    zero.x = zero.y = zero.z = 0.0f;
    for (int i = 0; i < n; ++i) out[i] = libfive_tree_eval_f(trees[i], zero);
}

bool libfive_tree_grid_stats(libfive_tree t, const float* lower3, const float* upper3,
                             int nx, int ny, int nz, double* out9)
{
    if (!t || !lower3 || !upper3 || !out9 || nx < 1 || ny < 1 || nz < 1) return false;
    const Tree tree(t);
    const size_t total = size_t(nx) * ny * nz;
    const float h[3] = {(upper3[0] - lower3[0]) / nx, (upper3[1] - lower3[1]) / ny,
                        (upper3[2] - lower3[2]) / nz};
    std::mutex lock;
    double acc[9] = {0, 0, 0, 0, std::numeric_limits<double>::infinity(),
                     -std::numeric_limits<double>::infinity(), 0, 0, 0};
    parallelChunks(total, 1 << 16, [&](size_t first, size_t last) {
        ArrayEvaluator e(tree);
        const size_t N = ArrayEvaluator::N;
        double a[9] = {0, 0, 0, 0, std::numeric_limits<double>::infinity(),
                       -std::numeric_limits<double>::infinity(), 0, 0, 0};
        Eigen::Vector3f pts[LIBFIVE_EVAL_ARRAY_SIZE];
        for (size_t start = first; start < last; start += N)
        {
            const size_t count = std::min(N, last - start);
            for (size_t k = 0; k < count; ++k)
            {
                const size_t idx = start + k;
                const size_t i = idx % nx, j = (idx / nx) % ny, kk = idx / (size_t(nx) * ny);
                pts[k] = Eigen::Vector3f(lower3[0] + (i + 0.5f) * h[0], lower3[1] + (j + 0.5f) * h[1],
                                         lower3[2] + (kk + 0.5f) * h[2]);
                e.set(pts[k], k);
            }
            const auto vs = e.values(count);
            for (size_t k = 0; k < count; ++k)
            {
                const float v = vs(k);
                if (v < a[4]) a[4] = v;
                if (v > a[5]) a[5] = v;
                if (v < 0)
                {
                    a[0] += 1;
                    for (int c = 0; c < 3; ++c)
                    {
                        a[1 + c] += pts[k][c];
                        a[6 + c] += double(pts[k][c]) * pts[k][c];
                    }
                }
            }
        }
        std::lock_guard<std::mutex> g(lock);
        for (int c = 0; c < 4; ++c) acc[c] += a[c];
        for (int c = 6; c < 9; ++c) acc[c] += a[c];
        acc[4] = std::min(acc[4], a[4]);
        acc[5] = std::max(acc[5], a[5]);
    });
    for (int c = 0; c < 9; ++c) out9[c] = acc[c];
    return true;
}

libfive_interval libfive_tree_eval_r(libfive_tree t, libfive_region3 r)
{
    IntervalEvaluator e((Tree(t)));
    auto i = e.eval({r.X.lower, r.Y.lower, r.Z.lower},
                    {r.X.upper, r.Y.upper, r.Z.upper});
    return {i.lower(), i.upper()};
}

// (`vars`: the values of the tree's variables -- a shape made with var()s is not where its numbers are 0)
static bool bounds_impl(const Tree& root, const std::map<Tree::Id, float>& vars, libfive_region3 search,
                        int max_evals, float max_seconds, libfive_region3* out, int* open, float rel_tol = 1e-3f, bool refine = true)
{
    using V = Eigen::Vector3f;
    IntervalEvaluator e(root, vars);
    int evals = 0;
    const auto start = std::chrono::steady_clock::now();
    auto outOfBudget = [&]() {
        if (evals > max_evals) return true;
        // (the clock is read at every evaluation: one evaluation of the field of a sweep takes tens of milliseconds, and the 256 that went by between two readings were
        // seconds past a budget of a few milliseconds -- in the GUI's thread)
        if (max_seconds > 0)
        {
            const std::chrono::duration<float> dt = std::chrono::steady_clock::now() - start;
            if (dt.count() > max_seconds) return true;
        }
        return false;
    };

    struct Box { V lo, hi; };
    const V lo0(search.X.lower, search.Y.lower, search.Z.lower);
    const V hi0(search.X.upper, search.Y.upper, search.Z.upper);

    // Points certainly inside the shape ("witnesses"), per side the most
    // extreme one found so far
    float witness[6];
    bool have_witness = false;
    auto sample = [&](const V& p) {
        ++evals;
        if (!(e.eval(p, p).upper() <= 0)) return;
        if (!have_witness)
        {
            for (int s=0; s < 6; ++s) witness[s] = p[s / 2];
            have_witness = true;
        }
        for (int a=0; a < 3; ++a)
        {
            witness[2 * a] = std::min(witness[2 * a], p[a]);
            witness[2 * a + 1] = std::max(witness[2 * a + 1], p[a]);
        }
    };

    // For one side: best-first search over boxes that may contain interior,
    // most extreme first.  Done when the most extreme remaining box can't
    // beat the best witness by more than `tol` (or, without witnesses, when
    // that box is smaller than `tol`).  The answer is conservative.
    auto side = [&](const V& lo, const V& hi, int s, float tol, float& result) {
        const int a = s / 2;
        const bool upper = s % 2;
        auto key = [&](const Box& b) { return upper ? -b.hi[a] : b.lo[a]; };
        auto later = [&](const Box& x, const Box& y) { return key(x) > key(y); };
        std::priority_queue<Box, std::vector<Box>, decltype(later)> q(later);
        q.push({lo, hi});
        while (!q.empty())
        {
            if (outOfBudget()) return false;
            const Box b = q.top();
            q.pop();
            const float k = key(b);
            if (have_witness)
            {
                const float w = upper ? -witness[s] : witness[s];
                if (k >= w - tol)
                {
                    result = upper ? -k : k;
                    return true;
                }
            }
            ++evals;
            if (e.eval(b.lo, b.hi).lower() > 0) continue;
            const V size = b.hi - b.lo;
            int d;
            if (size.maxCoeff(&d) <= tol)
            {
                result = upper ? b.hi[a] : b.lo[a];
                return true;
            }
            sample((b.lo + b.hi) / 2);
            // Also try the middle of the box's extreme face, which moves
            // the witness towards the side being searched
            V f = (b.lo + b.hi) / 2;
            f[a] = upper ? b.hi[a] - 0.25f * size[a] : b.lo[a] + 0.25f * size[a];
            sample(f);
            // Halve along the searched axis while that keeps the box from
            // becoming a thin slab (whose intervals would be loose), else
            // along its longest side
            if (size[a] >= 0.125f * size[d]) d = a;
            const float mid = 0.5f * (b.lo[d] + b.hi[d]);
            Box c1 = b, c2 = b;
            c1.hi[d] = mid;
            c2.lo[d] = mid;
            q.push(c1);
            q.push(c2);
        }
        return false;
    };

    auto pass = [&](const V& lo, const V& hi, float tol, float result[6]) {
        ++evals;
        if (e.eval(lo, hi).lower() > 0) return false;
        for (int s=0; s < 6; ++s)
        {
            if (!side(lo, hi, s, tol, result[s])) return false;
        }
        return true;
    };

    float fine[6];
    const float tol0 = rel_tol * (hi0 - lo0).maxCoeff();
    if (!pass(lo0, hi0, tol0, fine)) return false;

    // Refine inside the box found so far, relative to the shape's own size,
    // until that stops tightening it
    float tol = tol0;
    for (int i=0; refine && i < 8; ++i)
    {
        V lo1(fine[0], fine[2], fine[4]), hi1(fine[1], fine[3], fine[5]);
        lo1 = (lo1.array() - tol).matrix().cwiseMax(lo0);
        hi1 = (hi1.array() + tol).matrix().cwiseMin(hi0);
        // (floored by float precision at the shape's coordinates)
        const float mag = std::max({1.0f, lo1.cwiseAbs().maxCoeff(), hi1.cwiseAbs().maxCoeff()});
        const float next = std::max(1e-3f * (hi1 - lo1).maxCoeff(), 1e-6f * mag);
        if (next > 0.5f * tol) break;
        float refined[6];
        if (!pass(lo1, hi1, next, refined)) break;      // keep the coarser box
        std::copy(refined, refined + 6, fine);
        tol = next;
    }

    if (out)
    {
        out->X = {fine[0], fine[1]};
        out->Y = {fine[2], fine[3]};
        out->Z = {fine[4], fine[5]};
    }
    if (open)
    {
        *open = 0;
        for (int s=0; s < 6; ++s)
        {
            const int a = s / 2;
            const float edge = (s % 2) ? hi0[a] : lo0[a];
            if (std::abs(fine[s] - edge) <= tol0)
            {
                *open |= 1 << s;
            }
        }
    }
    return true;
}

bool libfive_tree_bounds(libfive_tree t, libfive_region3 search, int max_evals,
                         float max_seconds, libfive_region3* out, int* open)
{
    return bounds_impl(Tree(t), {}, search, max_evals, max_seconds, out, open);
}

bool libfive_tree_bounds_vars(libfive_tree t, libfive_region3 search, int max_evals, float max_seconds,
                              libfive_region3* out, int* open,
                              const libfive_tree* vars, const float* values, int count)
{
    std::map<Tree::Id, float> m;
    for (int i = 0; i < count; ++i) m[static_cast<Tree::Id>(vars[i])] = values[i];
    return bounds_impl(Tree(t), m, search, max_evals, max_seconds, out, open);
}

bool libfive_tree_bounds_vars_coarse(libfive_tree t, libfive_region3 search, int max_evals, float max_seconds, float rel_tol,
                                     libfive_region3* out, int* open,
                                     const libfive_tree* vars, const float* values, int count)
{
    std::map<Tree::Id, float> m;
    for (int i = 0; i < count; ++i) m[static_cast<Tree::Id>(vars[i])] = values[i];
    return bounds_impl(Tree(t), m, search, max_evals, max_seconds, out, open, rel_tol, false);
}

float libfive_tree_interval_lower(libfive_tree t, libfive_region3 box,
                                  const libfive_tree* vars, const float* values, int count)
{
    std::map<Tree::Id, float> m;
    for (int i = 0; i < count; ++i) m[static_cast<Tree::Id>(vars[i])] = values[i];
    IntervalEvaluator e(Tree(t), m);
    return e.eval({box.X.lower, box.Y.lower, box.Z.lower},
                  {box.X.upper, box.Y.upper, box.Z.upper}).lower();
}

libfive_tree libfive_tree_copy(libfive_tree t)
{
    return Tree(t).release();
}

struct libfive_fea_
{
    std::unique_ptr<fea::StaticProblem> problem;
    std::string message;
    bool prepared = false, solved = false;    uint64_t salt = 0;                  // the serials of the results, from the whole problem (0: counted)
};

libfive_fea* libfive_fea_new(libfive_tree shape, libfive_region3 r,
                             float element_size, float E, float nu)
{
    auto f = new libfive_fea_;
    f->problem.reset(new fea::StaticProblem(
        Tree(shape), Eigen::Vector3d(r.X.lower, r.Y.lower, r.Z.lower),
        Eigen::Vector3d(r.X.upper, r.Y.upper, r.Z.upper), element_size, E, nu));
    return f;
}

void libfive_fea_set_element(libfive_fea* f, int element)
{
    f->problem->setElement(element == 1 ? fea::Element::Hex
                           : element == 2 ? fea::Element::HexBasic : fea::Element::Tet);
    f->prepared = false;
}

void libfive_fea_add_support(libfive_fea* f, libfive_tree region, int x, int y, int z)
{
    f->problem->addSupport(Tree(region), x != 0, y != 0, z != 0);
}

void libfive_fea_add_force_case(libfive_fea* f, libfive_tree region, float fx, float fy, float fz,
                                int load_case)
{
    f->problem->addForce(Tree(region), Eigen::Vector3d(fx, fy, fz), load_case);
}

void libfive_fea_add_force(libfive_fea* f, libfive_tree region, float fx, float fy, float fz)
{
    f->problem->addForce(Tree(region), Eigen::Vector3d(fx, fy, fz));
}

void libfive_fea_set_gravity(libfive_fea* f, float gx, float gy, float gz, float density)
{
    f->problem->setGravity(Eigen::Vector3d(gx, gy, gz), density);
}

void libfive_fea_set_thermal(libfive_fea* f, libfive_tree temperature, float alpha, float reference)
{
    f->problem->setThermal(Tree(temperature), alpha, reference);
}

int libfive_fea_modal(libfive_fea* f, int count, float density, int max_iterations, float tolerance)
{
    f->message.clear();
    const bool ok = f->problem->modal(count, density, max_iterations, tolerance, f->message);
    if (ok) fea::ResultIO::assignSerials(*f->problem, f->salt);
    return ok ? 1 : 0;
}

int libfive_fea_mode_count(libfive_fea* f)
{
    return int(f->problem->frequencies().size());
}

double libfive_fea_mode_frequency(libfive_fea* f, int i)
{
    const auto& fr = f->problem->frequencies();
    return (i >= 0 && size_t(i) < fr.size()) ? fr[size_t(i)] : 0.0;
}

libfive_tree libfive_fea_mode_field(libfive_fea* f, int i, int field)
{
    auto r = f->problem->mode(i);
    if (!r || field < 1 || field > 4) return nullptr;
    return fea::fieldTree(r, field).release();
}

float libfive_fea_mode_field_min(libfive_fea* f, int i, int field)
{
    auto r = f->problem->mode(i);
    return (r && field >= 0 && field < fea::Result::FIELD_COUNT) ? r->minValue[field] : 0.0f;
}

float libfive_fea_mode_field_max(libfive_fea* f, int i, int field)
{
    auto r = f->problem->mode(i);
    return (r && field >= 0 && field < fea::Result::FIELD_COUNT) ? r->maxValue[field] : 0.0f;
}

void libfive_run_begin(int steps)
{
    libfive::run_progress::beginScript(steps);
}

void libfive_run_step(int index, const char* label)
{
    libfive::run_progress::setStep(index, label ? label : "");
}

void libfive_run_step_line(int line)
{
    libfive::run_progress::setStepLine(line);
}

void libfive_run_end(void)
{
    libfive::run_progress::endScript();
}

void libfive_run_task_begin(const char* name)
{
    libfive::run_progress::pushTask(name ? name : "");
}

void libfive_run_task_set(double fraction, const char* detail)
{
    libfive::run_progress::setTask(fraction, detail ? detail : "");
}

void libfive_run_task_span(double a, double b)
{
    libfive::run_progress::spanTask(a, b);
}

void libfive_run_task_end(void)
{
    libfive::run_progress::popTask();
}

int libfive_fea_prepare(libfive_fea* f)
{
    f->message.clear();
    f->prepared = f->problem->prepare(f->message);
    return f->prepared ? 1 : 0;
}

uint64_t libfive_fea_hash(libfive_fea* f)
{
    return f->prepared ? f->problem->hash() : 0;
}

int libfive_fea_save(libfive_fea* f, const char* path)
{
    if (!f || !path || !f->problem) return 0;
    return fea::ResultIO::save(*f->problem, path) ? 1 : 0;
}

libfive_fea* libfive_fea_load(const char* path)
{
    if (!path) return nullptr;
    auto p = fea::ResultIO::loadStatic(path);
    if (!p) return nullptr;
    auto f = new libfive_fea_;
    f->problem = std::move(p);
    f->prepared = f->solved = true;
    return f;
}

void libfive_fea_set_salt(libfive_fea* f, uint64_t salt)
{
    if (f) f->salt = salt;
}

int libfive_fea_solve(libfive_fea* f, int max_iterations, float tolerance)
{
    f->message.clear();
    f->solved = f->problem->solve(max_iterations, tolerance, f->message, &libfive::run_progress::cancelFlag());
    if (f->solved) fea::ResultIO::assignSerials(*f->problem, f->salt);
    if (f->solved)
    {
        const auto r = f->problem->result();
        std::ostringstream msg;
        msg << r->elements << " elements, " << r->dofs << " unknowns, " << r->iterations
            << " iterations, " << r->seconds << " s";
        f->message = msg.str();
    }
    return f->solved ? 1 : 0;
}

const char* libfive_fea_message(libfive_fea* f)
{
    return f->message.c_str();
}

libfive_tree libfive_fea_field(libfive_fea* f, int field)
{
    if (!f->solved) return nullptr;
    Tree t = fea::fieldTree(f->problem->result(), field);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

float libfive_fea_field_min(libfive_fea* f, int field)
{
    if (!f->solved || field < 0 || field >= fea::Result::FIELD_COUNT) return 0;
    return f->problem->result()->minValue[field];
}

float libfive_fea_field_max(libfive_fea* f, int field)
{
    if (!f->solved || field < 0 || field >= fea::Result::FIELD_COUNT) return 0;
    return f->problem->result()->maxValue[field];
}

int libfive_fea_grid(libfive_fea* f, double* lower3, double* h, int* dims3)
{
    if (!f->prepared) return 0;
    const auto& lo = f->problem->gridLower();
    for (int i = 0; i < 3; i++) lower3[i] = lo[i];
    *h = f->problem->elementSize();
    dims3[0] = f->problem->ex();
    dims3[1] = f->problem->ey();
    dims3[2] = f->problem->ez();
    return 1;
}

int libfive_fea_element(libfive_fea* f)
{
    switch (f->problem->element())
    {
        case fea::Element::Hex: return 1;
        case fea::Element::HexBasic: return 2;
        default: return 0;
    }
}

int libfive_fea_elements_per_cell(libfive_fea* f)
{
    return f->problem->elementsPerCell();
}

int64_t libfive_fea_element_values(libfive_fea* f, int field, float* out, int64_t capacity)
{
    if (!f->solved) return 0;
    std::vector<float> v;
    if (!f->problem->elementValues(field, v)) return 0;
    if (out)
    {
        const size_t n = std::min(v.size(), size_t(std::max<int64_t>(0, capacity)));
        std::copy(v.begin(), v.begin() + n, out);
    }
    return int64_t(v.size());
}

int libfive_fea_element_range(libfive_fea* f, int field, float* lo, float* hi)
{
    if (!f->solved) return 0;
    std::vector<float> v;
    if (!f->problem->elementValues(field, v) || v.empty()) return 0;
    const auto mm = std::minmax_element(v.begin(), v.end());
    *lo = *mm.first;
    *hi = *mm.second;
    return 1;
}

void libfive_fea_elements(libfive_fea* f, float* out)
{
    if (!f->prepared) return;
    const auto& fr = f->problem->elementFractions();
    std::copy(fr.begin(), fr.end(), out);
}

// The residual of a solve after every iteration, as at most 400 numbers for the convergence curve of the result card: stat 20 is how many, stat 100 + k is the k-th (evenly spread over the iterations,
// the first and the last among them)
static double residualSample(const std::vector<float>& h, int which)
{
    const size_t n = h.size(), m = std::min<size_t>(n, 400);
    if (which == 20) return double(m);
    const size_t k = size_t(which - 100);
    if (m == 0 || k >= m) return 0;
    return double(h[m == 1 ? 0 : size_t(std::llround(double(k) * double(n - 1) / double(m - 1)))]);
}

double libfive_fea_stat(libfive_fea* f, int which)
{
    if (which >= 16 && which <= 18)
    {
        const int n[3] = {f->problem->ex(), f->problem->ey(), f->problem->ez()};
        return which <= 18 ? n[which - 16] : 0;
    }
    auto r = f->problem->result();
    if (!r) return 0;
    if (which == 20 || which >= 100) return residualSample(r->residualHistory, which);
    switch (which)
    {
        case 0: return r->elements;
        case 1: return r->nodes;
        case 2: return r->dofs;
        case 3: return r->iterations;
        case 4: return r->residual;
        case 5: return r->seconds;
        case 6: return r->volume;
        case 7: return r->compliance;
        case 8: case 9: case 10: return r->reaction[which - 8];
        case 11: case 12: case 13: return r->totalLoad[which - 11];
        case 14: return r->fixedNodes;
        case 15: return r->loadedNodes;
        case 19: return r->looseElements;
        default: return 0;
    }
}

struct libfive_tetmesh_
{
    fea::TetMesh mesh;
};

static std::string g_tetmesh_message;

void libfive_tetmesh_set_limits(double floor_ratio, double sliver_angle, double surface_tolerance, double mender_poor)
{
    fea::MeshLimits& limits = fea::meshLimits();
    limits.floorRatio = floor_ratio;
    limits.sliverAngle = sliver_angle;
    limits.surfaceTolerance = surface_tolerance;
    limits.menderPoor = mender_poor;
}

void libfive_tetmesh_set_symmetry(int axes)
{
    fea::meshLimits().mirrorAxes = axes & 7;
}

libfive_tetmesh* libfive_tetmesh_mend(libfive_tree shape, int64_t node_count, const double* positions, int64_t tet_count, const int32_t* tets,
                                      int rounds, int sweeps, double split_badness, int surface, int64_t* stats4)
{
    auto m = new libfive_tetmesh_;
    std::string error;
    if (node_count <= 0 || tet_count <= 0 ||
        !fea::meshFromArrays(size_t(node_count), positions, size_t(tet_count), tets, m->mesh, error))
    {
        g_tetmesh_message = error.empty() ? "the mesh has no tetrahedra" : error;
        delete m;
        return nullptr;
    }
    fea::MendOptions options;
    options.rounds = rounds;
    options.smoothSweeps = sweeps;
    options.splitBadness = split_badness;
    options.surface = surface != 0;
    options.surfaceTolerance = fea::meshLimits().surfaceTolerance;
    options.poor = fea::meshLimits().menderPoor;
    fea::MendStats stats;
    std::unique_ptr<Tree> tree;
    if (shape) tree.reset(new Tree(shape));
    if (!fea::mendTets(m->mesh, tree.get(), options, &stats))
    {
        g_tetmesh_message = "the mesh could not be mended (cancelled, or too large)";
        delete m;
        return nullptr;
    }
    if (stats4)
    {
        stats4[0] = int64_t(stats.swaps);
        stats4[1] = int64_t(stats.flips);
        stats4[2] = int64_t(stats.splits);
        stats4[3] = int64_t(stats.moved);
    }
    g_tetmesh_message.clear();
    return m;
}

libfive_tetmesh* libfive_tetmesh_snap(libfive_tree shape, int64_t node_count, const double* positions, int64_t tet_count, const int32_t* tets,
                                      double rim_floor, int64_t* stats2)
{
    auto m = new libfive_tetmesh_;
    std::string error;
    if (!shape || node_count <= 0 || tet_count <= 0 ||
        !fea::meshFromArrays(size_t(node_count), positions, size_t(tet_count), tets, m->mesh, error))
    {
        g_tetmesh_message = error.empty() ? "the mesh has no tetrahedra" : error;
        delete m;
        return nullptr;
    }
    fea::MeshOptions options;
    options.rimFloor = rim_floor;
    options.smooth = false;            // (a graded mesh: its triangles differ in size on purpose, the skin is not made regular)
    fea::snapSurface(m->mesh, Tree(shape), options);
    if (stats2)
    {
        stats2[0] = int64_t(m->mesh.edgesSnapped);
        stats2[1] = int64_t(m->mesh.rimsSnapped);
    }
    g_tetmesh_message.clear();
    return m;
}

static libfive_tetmesh* tetmeshNew(libfive_tree shape, libfive_region3 r, float h, bool snap)
{
    auto m = new libfive_tetmesh_;
    std::string error;
    fea::MeshOptions plain;
    plain.mend = false;
    plain.rims = snap;
    plain.edges = snap;
    plain.smooth = snap;
    plain.mirrorAxes = 0;
    if (!fea::meshShape(Tree(shape), Eigen::Vector3d(r.X.lower, r.Y.lower, r.Z.lower),
                        Eigen::Vector3d(r.X.upper, r.Y.upper, r.Z.upper), h, m->mesh, error, plain))
    {
        g_tetmesh_message = error;
        delete m;
        return nullptr;
    }
    g_tetmesh_message.clear();
    return m;
}

libfive_tetmesh* libfive_tetmesh_new(libfive_tree shape, libfive_region3 r, float h)
{
    return tetmeshNew(shape, r, h, true);
}

libfive_tetmesh* libfive_tetmesh_new_plain(libfive_tree shape, libfive_region3 r, float h)
{
    return tetmeshNew(shape, r, h, false);
}

libfive_tetmesh* libfive_tetmesh_new_symmetric(libfive_tree shape, libfive_region3 r, float h, int mend)
{
    const Eigen::Vector3d lo(r.X.lower, r.Y.lower, r.Z.lower), hi(r.X.upper, r.Y.upper, r.Z.upper);
    const Tree tree(shape);
    const auto planes = fea::findMeshMirrors(tree, lo, hi, h, fea::meshLimits().mirrorAxes);
    if (planes.empty()) return tetmeshNew(shape, r, h, true);
    auto m = new libfive_tetmesh_;
    std::string error;
    fea::MeshOptions options;
    options.mend = mend != 0;
    if (!fea::meshShapeMirrored(tree, lo, hi, h, planes, m->mesh, error, options))
    {
        g_tetmesh_message = error;
        delete m;
        return nullptr;
    }
    g_tetmesh_message.clear();
    return m;
}

int libfive_tetmesh_mirrored(libfive_tetmesh* m)
{
    return int(m->mesh.mirrored);
}

int libfive_tetmesh_find_mirrors(libfive_tree shape, libfive_region3 r, float h, int axes, int* out_axis, double* out_at)
{
    const Eigen::Vector3d lo(r.X.lower, r.Y.lower, r.Z.lower), hi(r.X.upper, r.Y.upper, r.Z.upper);
    const auto planes = fea::findMeshMirrors(Tree(shape), lo, hi, h, axes);
    int n = 0;
    for (const auto& p : planes)
    {
        if (n >= 3) break;
        out_axis[n] = p.axis;
        out_at[n] = p.at;
        ++n;
    }
    return n;
}

struct libfive_probe_
{
    fea::SurfaceProbe info;
};

libfive_probe* libfive_tetmesh_probe(libfive_tree shape, libfive_region3 r, float h, double reach, int64_t max_return)
{
    auto m = new libfive_probe_;
    std::string error;
    if (!fea::probeSurface(Tree(shape), Eigen::Vector3d(r.X.lower, r.Y.lower, r.Z.lower), Eigen::Vector3d(r.X.upper, r.Y.upper, r.Z.upper),
                          h, reach, size_t(max_return > 0 ? max_return : 0), true, m->info, error))
    {
        g_tetmesh_message = error;
        delete m;
        return nullptr;
    }
    g_tetmesh_message.clear();
    return m;
}

void libfive_probe_counts(libfive_probe* m, int64_t* out)
{
    out[0] = int64_t(m->info.vertices);
    out[1] = int64_t(m->info.inside);
    out[2] = int64_t(m->info.nearby);
    out[3] = int64_t(m->info.pos.size());
    out[4] = int64_t(m->info.stride);
}

double libfive_probe_spacing(libfive_probe* m)
{
    return m->info.h;
}

void libfive_probe_samples(libfive_probe* m, double* out)
{
    for (size_t i = 0; i < m->info.pos.size(); ++i)
    {
        for (int a = 0; a < 3; ++a) out[4 * i + size_t(a)] = m->info.pos[i][a];
        out[4 * i + 3] = m->info.value[i];
    }
}

void libfive_probe_delete(libfive_probe* m)
{
    delete m;
}

const char* libfive_tetmesh_last_message(void)
{
    return g_tetmesh_message.c_str();
}

void libfive_tetmesh_counts(libfive_tetmesh* m, int64_t* out)
{
    out[0] = int64_t(m->mesh.pos.size());
    out[1] = int64_t(m->mesh.tets.size());
    out[2] = int64_t(m->mesh.faces.size());
}

void libfive_tetmesh_vertices(libfive_tetmesh* m, double* out)
{
    for (size_t i = 0; i < m->mesh.pos.size(); ++i)
        for (int a = 0; a < 3; ++a) out[3 * i + size_t(a)] = m->mesh.pos[i][a];
}

void libfive_tetmesh_tets(libfive_tetmesh* m, int32_t* out)
{
    for (size_t i = 0; i < m->mesh.tets.size(); ++i)
        for (size_t a = 0; a < 4; ++a) out[4 * i + a] = m->mesh.tets[i][a];
}

void libfive_tetmesh_faces(libfive_tetmesh* m, int32_t* out)
{
    for (size_t i = 0; i < m->mesh.faces.size(); ++i)
        for (size_t a = 0; a < 3; ++a) out[3 * i + a] = m->mesh.faces[i][a];
}

void libfive_tetmesh_quality(libfive_tetmesh* m, double* out)
{
    const auto q = fea::meshQuality(m->mesh);
    out[0] = q.volume;
    out[1] = q.minDihedral;
    out[2] = q.maxDihedral;
    out[3] = q.meanMinDihedral;
    out[4] = q.minVolume;
    out[5] = double(q.inverted);
    out[6] = double(q.badFaces);
    out[7] = double(q.openEdges);
    out[8] = q.boundarySurfaceArea;
    out[9] = double(m->mesh.degenerate);
    out[10] = double(q.folded);
    out[11] = double(m->mesh.featureVertices);
    out[12] = double(m->mesh.featuresReverted);
}

void libfive_tetmesh_delete(libfive_tetmesh* m)
{
    delete m;
}

struct libfive_tetfea_
{
    std::shared_ptr<fea::TetProblem> problem;       // (shared: a viewer that draws the steps of its result keeps it alive)
    std::string message;
    bool prepared = false, solved = false;    uint64_t salt = 0;                  // the serials of the results, from the whole problem (0: counted)
    libfive_tree origin = nullptr;            // (the part a grown design space was made from: see TopOpt::origin)
    libfive_tree startField = nullptr;        // (the design to start from: see TopOpt::startField)
    libfive_tree startDomain = nullptr;       // (where it is known: see TopOpt::startDomain)
    libfive_tree frontierBlocked = nullptr;   // (see TopOpt::frontierBlocked)
    bool stopAtEdge = false;                  // (see TopOpt::stopAtEdge)
    std::vector<double> resume;               // (see TopOpt::resume)
    double frontierDistance = 0;              // (see TopOpt::frontierDistance)
    std::vector<float> surfaceVerts;          // (the surface of the design that libfive_tetfea_surface made, until it is copied out)
    std::vector<uint32_t> surfaceTris;
    double sharpness = 16.0;                  // (see TopOpt::sharpness)
    std::vector<fea::TetProblem::TopOpt::Mirror> mirrors;   // (see TopOpt::mirrors)
    bool symmetryAuto = false;
    // What the optimisation is asked for (see TopOpt::measures, program)
    std::vector<fea::TetProblem::TopOpt::Measure> measures;
    fea::topopt::Program program;
    std::string label;
    double startDensity = 0.3, density = 0.0, objectiveSign = 1.0;
};

std::shared_ptr<libfive::fea::TetProblem> libfive::fea::tetProblemOf(void* handle)
{
    return handle ? static_cast<libfive_tetfea_*>(handle)->problem : nullptr;
}

libfive_tetfea* libfive_tetfea_new(libfive_tree shape, libfive_region3 r, float h, float E, float nu)
{
    auto f = new libfive_tetfea_;
    f->problem.reset(new fea::TetProblem(
        Tree(shape), Eigen::Vector3d(r.X.lower, r.Y.lower, r.Z.lower),
        Eigen::Vector3d(r.X.upper, r.Y.upper, r.Z.upper), h, E, nu));
    return f;
}

// A mesh made elsewhere, as the solvers take it (see fea::meshFromArrays)
static bool tetMeshFromArrays(int64_t nodes, const double* positions, int64_t tets, const int32_t* connectivity,
                              std::shared_ptr<fea::TetMesh>& out, std::string& message)
{
    out = std::make_shared<fea::TetMesh>();
    if (nodes <= 0 || tets <= 0)
    {
        message = "the mesh has no tetrahedra";
        return false;
    }
    return fea::meshFromArrays(size_t(nodes), positions, size_t(tets), connectivity, *out, message);
}

int libfive_tetfea_set_mesh(libfive_tetfea* f, int64_t node_count, const double* positions, int64_t tet_count, const int32_t* tets)
{
    std::shared_ptr<fea::TetMesh> mesh;
    if (!tetMeshFromArrays(node_count, positions, tet_count, tets, mesh, f->message)) return 0;
    f->problem->setMesh(mesh);
    f->prepared = f->solved = false;
    return 1;
}

void libfive_tetfea_add_support(libfive_tetfea* f, libfive_tree region, int x, int y, int z, double dx, double dy, double dz)
{
    f->problem->addSupport(Tree(region), x != 0, y != 0, z != 0, -1, Eigen::Vector3d(dx, dy, dz));
    f->prepared = f->solved = false;
}

void libfive_tetfea_add_turn(libfive_tetfea* f, libfive_tree region, int x, int y, int z, double ax, double ay, double az)
{
    f->problem->addTurn(Tree(region), x != 0, y != 0, z != 0, Eigen::Vector3d(ax, ay, az));
    f->prepared = f->solved = false;
}

void libfive_tetfea_add_force(libfive_tetfea* f, libfive_tree region, float fx, float fy, float fz)
{
    f->problem->addForce(Tree(region), Eigen::Vector3d(fx, fy, fz));
    f->prepared = f->solved = false;
}

void libfive_tetfea_add_force_case(libfive_tetfea* f, libfive_tree region, float fx, float fy, float fz,
                                   int load_case)
{
    f->problem->addForce(Tree(region), Eigen::Vector3d(fx, fy, fz), load_case);
    f->prepared = f->solved = false;
}

void libfive_tetfea_set_gravity(libfive_tetfea* f, float gx, float gy, float gz, float density)
{
    f->problem->setGravity(Eigen::Vector3d(gx, gy, gz), density);
    f->prepared = f->solved = false;
}

void libfive_tetfea_set_thermal(libfive_tetfea* f, libfive_tree temperature, float alpha, float reference)
{
    f->problem->setThermal(Tree(temperature), alpha, reference);
    f->prepared = f->solved = false;
}

void libfive_tetfea_set_stiffness_field(libfive_tetfea* f, libfive_tree E)
{
    f->problem->setStiffnessField(Tree(E));
    f->prepared = f->solved = false;
}

void libfive_tetfea_set_density_field(libfive_tetfea* f, libfive_tree density)
{
    f->problem->setDensityField(Tree(density));
    f->prepared = f->solved = false;
}

void libfive_tetfea_set_expansion_field(libfive_tetfea* f, libfive_tree alpha)
{
    f->problem->setExpansionField(Tree(alpha));
    f->prepared = f->solved = false;
}

void libfive_tetfea_set_order(libfive_tetfea* f, int order)
{
    f->problem->setOrder(order);
    f->prepared = f->solved = false;
}

void libfive_tetfea_add_force_profile(libfive_tetfea* f, libfive_tree region, float fx, float fy, float fz,
                                      int load_case, libfive_tree profile)
{
    f->problem->addForceProfile(Tree(region), Eigen::Vector3d(fx, fy, fz), load_case, Tree(profile));
    f->prepared = f->solved = false;
}

void libfive_tetfea_add_pressure(libfive_tetfea* f, libfive_tree region, float value, int load_case)
{
    f->problem->addPressure(Tree(region), double(value), load_case, Tree::invalid());
    f->prepared = f->solved = false;
}

void libfive_tetfea_add_pressure_profile(libfive_tetfea* f, libfive_tree region, float value, int load_case, libfive_tree profile)
{
    f->problem->addPressure(Tree(region), double(value), load_case, Tree(profile));
    f->prepared = f->solved = false;
}

int libfive_tetfea_prepare(libfive_tetfea* f)
{
    f->message.clear();
    f->prepared = f->problem->prepare(f->message);
    return f->prepared ? 1 : 0;
}

uint64_t libfive_tetfea_hash(libfive_tetfea* f)
{
    return f->prepared ? f->problem->hash() : 0;
}

int libfive_tetfea_save(libfive_tetfea* f, const char* path)
{
    if (!f || !path || !f->problem) return 0;
    return fea::ResultIO::save(*f->problem, path) ? 1 : 0;
}

libfive_tetfea* libfive_tetfea_load(const char* path)
{
    if (!path) return nullptr;
    auto p = fea::ResultIO::loadTet(path);
    if (!p) return nullptr;
    auto f = new libfive_tetfea_;
    f->problem = std::move(p);
    f->prepared = f->solved = true;
    return f;
}

void libfive_tetfea_set_salt(libfive_tetfea* f, uint64_t salt)
{
    if (f) f->salt = salt;
}

void libfive_tetfea_set_origin(libfive_tetfea* f, libfive_tree origin)
{
    if (f) f->origin = origin;
}

void libfive_tetfea_set_start_field(libfive_tetfea* f, libfive_tree field)
{
    if (f) f->startField = field;
}

void libfive_tetfea_set_start_domain(libfive_tetfea* f, libfive_tree region)
{
    if (f) f->startDomain = region;
}

void libfive_tetfea_set_frontier_blocked(libfive_tetfea* f, libfive_tree region)
{
    if (f) f->frontierBlocked = region;
}

void libfive_tetfea_set_condition_body(libfive_tetfea* f, libfive_tree body, double slack)
{
    if (f && f->problem && body) f->problem->setConditionBody(Tree(body), slack);
}

void libfive_tetfea_set_condition_surface(libfive_tetfea* f, int on)
{
    if (f && f->problem) f->problem->setConditionSurface(on != 0);
}

void libfive_tetfea_set_stop_at_edge(libfive_tetfea* f, int on)
{
    if (f) f->stopAtEdge = on != 0;
}

void libfive_tetfea_set_resume(libfive_tetfea* f, const double* state, int count)
{
    if (!f) return;
    f->resume.clear();
    if (state && count > 0) f->resume.assign(state, state + count);
}

int libfive_tetfea_resume(libfive_tetfea* f, double* out, int max)
{
    if (!f || !f->problem) return 0;
    const auto& r = f->problem->resumeState();
    const int n = int(std::min<size_t>(r.size(), size_t(std::max(0, max))));
    for (int i = 0; i < n; ++i) out[i] = r[size_t(i)];
    return int(r.size());
}

void libfive_tetfea_set_frontier_distance(libfive_tetfea* f, double distance)
{
    if (f) f->frontierDistance = distance;
}

double libfive_tetfea_cut_threshold(libfive_tetfea* f)
{
    return f && f->problem ? f->problem->cutThreshold() : 0.5;
}

double libfive_tetfea_frontier(libfive_tetfea* f)
{
    return f && f->problem ? f->problem->frontierDensity() : 0.0;
}

int libfive_tetfea_surface(libfive_tetfea* f, double level, int64_t* counts)
{
    if (!f || !f->problem || !counts) return 0;
    f->surfaceVerts.clear();
    f->surfaceTris.clear();
    if (!f->problem->finalSurface(level, f->surfaceVerts, f->surfaceTris)) return 0;
    counts[0] = int64_t(f->surfaceVerts.size() / 3);
    counts[1] = int64_t(f->surfaceTris.size() / 3);
    return 1;
}

void libfive_tetfea_surface_copy(libfive_tetfea* f, float* verts, uint32_t* tris)
{
    if (!f) return;
    if (verts) std::copy(f->surfaceVerts.begin(), f->surfaceVerts.end(), verts);
    if (tris) std::copy(f->surfaceTris.begin(), f->surfaceTris.end(), tris);
}

void libfive_tetfea_set_sharpness(libfive_tetfea* f, double sharpness)
{
    if (f) f->sharpness = sharpness;
}

void libfive_tetfea_mark_modal_case(libfive_tetfea* f, int load_case)
{
    if (!f) return;
    f->problem->markModalCase(load_case);
    f->prepared = false;
}

void libfive_tetfea_opt_clear(libfive_tetfea* f)
{
    if (!f) return;
    f->measures.clear();
    f->program = fea::topopt::Program();
    f->label.clear();
}

int libfive_tetfea_opt_measure(libfive_tetfea* f, int kind, int load_case, int index, double a, double b, double c)
{
    if (!f) return -1;
    fea::TetProblem::TopOpt::Measure m;
    m.kind = kind;
    m.loadCase = load_case;
    m.index = index;
    m.a = a;
    m.b = b;
    m.c = c;
    f->measures.push_back(m);
    return int(f->measures.size()) - 1;
}

void libfive_tetfea_opt_op(libfive_tetfea* f, int code, double value, int index)
{
    if (!f) return;
    fea::topopt::Program::Op op;
    op.code = code;
    op.value = value;
    op.index = index;
    f->program.ops.push_back(op);
}

void libfive_tetfea_opt_start(libfive_tetfea* f, double start_density, double material_density, const char* label, double sign)
{
    if (!f) return;
    f->startDensity = start_density;
    f->density = material_density;
    f->label = label ? label : "";
    f->objectiveSign = sign;
}

int libfive_tetfea_measure_history(libfive_tetfea* f, int outputs, int index, double* out, int max)
{
    if (!f) return 0;
    const auto& h = outputs ? f->problem->outputHistory() : f->problem->baseHistory();
    const int n = std::min<int>(max, int(h.size()));
    for (int k = 0; k < n; ++k) out[k] = index >= 0 && size_t(index) < h[size_t(k)].size() ? h[size_t(k)][size_t(index)] : 0.0;
    return n;
}

void libfive_tetfea_add_support_case(libfive_tetfea* f, libfive_tree region, int x, int y, int z, double dx, double dy, double dz, int load_case)
{
    f->problem->addSupport(Tree(region), x != 0, y != 0, z != 0, load_case, Eigen::Vector3d(dx, dy, dz));
    f->prepared = false;
}

void libfive_tetfea_add_mirror(libfive_tetfea* f, int axis, double at, int at_centre)
{
    if (!f) return;
    fea::TetProblem::TopOpt::Mirror m;
    m.axis = axis;
    m.at = at;
    m.atCentre = at_centre != 0;
    f->mirrors.push_back(m);
}

void libfive_tetfea_set_symmetry_auto(libfive_tetfea* f, int on)
{
    if (f) f->symmetryAuto = on != 0;
}

int libfive_tetfea_mirror(libfive_tetfea* f, int axis, double* at)
{
    if (!f) return 0;
    for (const auto& m : f->problem->mirrorsUsed())
        if (m.axis == axis)
        {
            if (at) *at = m.at;
            return m.atCentre ? 2 : 1;          // (2: found by itself, 1: asked for)
        }
    return 0;
}

int libfive_tetfea_solve(libfive_tetfea* f, int max_iterations, float tolerance)
{
    f->message.clear();
    f->solved = f->problem->solve(max_iterations, tolerance, f->message, &libfive::run_progress::cancelFlag());
    if (f->solved) fea::ResultIO::assignSerials(*f->problem, f->salt);
    return f->solved ? 1 : 0;
}

const char* libfive_tetfea_message(libfive_tetfea* f)
{
    return f->message.c_str();
}

libfive_tree libfive_tetfea_field(libfive_tetfea* f, int field)
{
    if (!f->solved) return nullptr;
    Tree t = fea::meshFieldTree(f->problem->result(), field);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

float libfive_tetfea_field_min(libfive_tetfea* f, int field)
{
    if (!f->solved || field < 0 || field >= fea::Result::FIELD_COUNT) return 0;
    return f->problem->result()->minValue[field];
}

float libfive_tetfea_field_max(libfive_tetfea* f, int field)
{
    if (!f->solved || field < 0 || field >= fea::Result::FIELD_COUNT) return 0;
    return f->problem->result()->maxValue[field];
}

double libfive_tetfea_stat(libfive_tetfea* f, int which)
{
    auto r = f->problem->result();
    if (!r || !f->solved) return 0;
    if (which == 20 || which >= 100) return residualSample(r->residualHistory, which);
    switch (which)
    {
        case 0: return r->elements;
        case 1: return r->nodes;
        case 2: return r->dofs;
        case 3: return r->iterations;
        case 4: return r->residual;
        case 5: return r->seconds;
        case 6: return r->volume;
        case 7: return r->compliance;
        case 8: case 9: case 10: return r->reaction[which - 8];
        case 11: case 12: case 13: return r->totalLoad[which - 11];
        case 14: return r->fixedNodes;
        case 15: return r->loadedNodes;
        case 19: return r->looseElements;
        default: return 0;
    }
}

double libfive_tetfea_mesh_volume(libfive_tetfea* f)
{
    auto m = f->problem->mesh();
    if (!m) return 0;
    double volume = 0;
    for (const auto& t : m->tets)
    {
        const Eigen::Vector3d a = m->pos[size_t(t[1])] - m->pos[size_t(t[0])];
        const Eigen::Vector3d b = m->pos[size_t(t[2])] - m->pos[size_t(t[0])];
        const Eigen::Vector3d c = m->pos[size_t(t[3])] - m->pos[size_t(t[0])];
        volume += std::abs(a.dot(b.cross(c))) / 6.0;
    }
    return volume;
}

void libfive_tetfea_counts(libfive_tetfea* f, int64_t* out)
{
    auto m = f->problem->mesh();
    out[0] = m ? int64_t(m->pos.size()) : 0;
    out[1] = m ? int64_t(m->tets.size()) : 0;
    out[2] = m ? int64_t(m->faces.size()) : 0;
}

void libfive_tetfea_mesh(libfive_tetfea* f, float* vertices, int32_t* tets, int32_t* faces, int32_t* face_tet)
{
    auto m = f->problem->mesh();
    if (!m) return;
    for (size_t i = 0; i < m->pos.size(); ++i)
        for (int a = 0; a < 3; ++a) vertices[3 * i + size_t(a)] = float(m->pos[i][a]);
    for (size_t i = 0; i < m->tets.size(); ++i)
        for (size_t a = 0; a < 4; ++a) tets[4 * i + a] = m->tets[i][a];
    for (size_t i = 0; i < m->faces.size(); ++i)
    {
        for (size_t a = 0; a < 3; ++a) faces[3 * i + a] = m->faces[i][a];
        face_tet[i] = m->faceTet[i];
    }
}

void libfive_tetfea_node_displacements(libfive_tetfea* f, float* out)
{
    auto r = f->problem->result();
    if (!r || !f->solved) return;
    const size_t n = r->mesh->pos.size();
    for (size_t i = 0; i < n; ++i)
    {
        out[3 * i] = r->fields[fea::Result::UX][i];
        out[3 * i + 1] = r->fields[fea::Result::UY][i];
        out[3 * i + 2] = r->fields[fea::Result::UZ][i];
    }
}

int64_t libfive_tetfea_element_values(libfive_tetfea* f, int field, float* out, int64_t capacity)
{
    auto r = f->problem->result();
    if (!r || !f->solved) return 0;
    std::vector<float> v;
    r->elementValues(field, v);
    if (out)
    {
        const size_t n = std::min(v.size(), size_t(std::max<int64_t>(0, capacity)));
        std::copy(v.begin(), v.begin() + std::ptrdiff_t(n), out);
    }
    return int64_t(v.size());
}

int libfive_tetfea_element_range(libfive_tetfea* f, int field, float* lo, float* hi)
{
    auto r = f->problem->result();
    if (!r || !f->solved) return 0;
    std::vector<float> v;
    r->elementValues(field, v);
    if (v.empty()) return 0;
    const auto mm = std::minmax_element(v.begin(), v.end());
    *lo = *mm.first;
    *hi = *mm.second;
    return 1;
}

int libfive_tetfea_optimize(libfive_tetfea* f, float penalty, float filter_radius,
                            int iterations, const libfive_tree* keep, int keep_count,
                            const libfive_tree* avoid, int avoid_count, int solver_iterations, float tolerance,
                            int extrude)
{
    fea::TetProblem::TopOpt s;
    s.extrude = extrude;
    s.sharpness = f->sharpness;
    s.mirrors = f->mirrors;
    s.symmetryAuto = f->symmetryAuto;
    if (f->origin) s.origin = Tree(f->origin);
    if (f->startField) s.startField = Tree(f->startField);
    if (f->startDomain) s.startDomain = Tree(f->startDomain);
    if (f->frontierBlocked) s.frontierBlocked = Tree(f->frontierBlocked);
    s.stopAtEdge = f->stopAtEdge;
    s.resume = f->resume;
    s.frontierDistance = f->frontierDistance;
    s.measures = f->measures;
    s.program = f->program;
    s.program.measures = int(f->measures.size());
    s.objectiveLabel = f->label;
    s.objectiveSign = f->objectiveSign;
    s.startDensity = f->startDensity;
    s.density = f->density;
    s.penalty = penalty;
    s.filterRadius = filter_radius;
    s.iterations = iterations;
    s.solverIterations = solver_iterations;
    s.tolerance = tolerance;
    for (int i = 0; i < keep_count; ++i) s.keep.push_back(Tree(keep[i]));
    for (int i = 0; i < avoid_count; ++i) s.avoid.push_back(Tree(avoid[i]));
    f->message.clear();
    const bool ok = f->problem->optimize(s, f->message, &libfive::run_progress::cancelFlag());
    if (ok) fea::ResultIO::assignSerials(*f->problem, f->salt);
    return ok ? 1 : 0;
}

libfive_tree libfive_tetfea_density(libfive_tetfea* f)
{
    auto r = f->problem->densityResult();
    if (!r) return nullptr;
    Tree t = fea::meshFieldTree(r, 0, true);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

libfive_tree libfive_tetfea_design(libfive_tetfea* f)
{
    auto r = f->problem->designResult();
    if (!r) return nullptr;
    Tree t = fea::meshFieldTree(r, 0, true);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

int libfive_tetfea_history(libfive_tetfea* f, double* out, int max)
{
    const auto& h = f->problem->complianceHistory();
    const int n = std::min<int>(max, int(h.size()));
    for (int i = 0; i < n; ++i) out[i] = h[size_t(i)];
    return n;
}


int libfive_tetfea_pieces(libfive_tetfea* f, double threshold, double margin)
{
    return f->problem->pieces(threshold, margin);
}

libfive_tree libfive_tetfea_density_at(libfive_tetfea* f, int k)
{
    if (k < 0) return nullptr;
    auto r = f->problem->densityResultAt(size_t(k));
    if (!r) return nullptr;
    Tree t = fea::meshFieldTree(r, 0, true);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

int libfive_tetfea_modal(libfive_tetfea* f, int count, float density, int max_iterations, float tolerance)
{
    f->message.clear();
    const bool ok = f->problem->modal(count, density, max_iterations, tolerance, f->message, &libfive::run_progress::cancelFlag());
    if (ok) fea::ResultIO::assignSerials(*f->problem, f->salt);
    return ok ? 1 : 0;
}

int libfive_tetfea_mode_count(libfive_tetfea* f)
{
    return int(f->problem->frequencies().size());
}

double libfive_tetfea_mode_frequency(libfive_tetfea* f, int i)
{
    const auto& fr = f->problem->frequencies();
    return i >= 0 && size_t(i) < fr.size() ? fr[size_t(i)] : 0.0;
}

libfive_tree libfive_tetfea_mode_field(libfive_tetfea* f, int i, int field)
{
    auto r = f->problem->mode(i);
    if (!r) return nullptr;
    Tree t = fea::meshFieldTree(r, field);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

float libfive_tetfea_mode_field_min(libfive_tetfea* f, int i, int field)
{
    auto r = f->problem->mode(i);
    if (!r || field < 0 || field >= fea::Result::FIELD_COUNT) return 0;
    return r->minValue[field];
}

float libfive_tetfea_mode_field_max(libfive_tetfea* f, int i, int field)
{
    auto r = f->problem->mode(i);
    if (!r || field < 0 || field >= fea::Result::FIELD_COUNT) return 0;
    return r->maxValue[field];
}

// What the element display takes of a result: the mesh, and each tetrahedron's value of a field
static void copyTetMesh(const std::shared_ptr<const fea::TetMesh>& m, int64_t* counts)
{
    counts[0] = m ? int64_t(m->pos.size()) : 0;
    counts[1] = m ? int64_t(m->tets.size()) : 0;
    counts[2] = m ? int64_t(m->faces.size()) : 0;
}

static void copyTetMesh(const std::shared_ptr<const fea::TetMesh>& m, float* vertices, int32_t* tets, int32_t* faces, int32_t* face_tet)
{
    if (!m) return;
    for (size_t i = 0; i < m->pos.size(); ++i)
        for (int a = 0; a < 3; ++a) vertices[3 * i + size_t(a)] = float(m->pos[i][a]);
    for (size_t i = 0; i < m->tets.size(); ++i)
        for (size_t a = 0; a < 4; ++a) tets[4 * i + a] = m->tets[i][a];
    for (size_t i = 0; i < m->faces.size(); ++i)
    {
        for (size_t a = 0; a < 3; ++a) faces[3 * i + a] = m->faces[i][a];
        face_tet[i] = m->faceTet[i];
    }
}

static int64_t copyElementValues(const std::vector<float>& v, float* out, int64_t capacity)
{
    if (out)
    {
        const size_t n = std::min(v.size(), size_t(std::max<int64_t>(0, capacity)));
        std::copy(v.begin(), v.begin() + std::ptrdiff_t(n), out);
    }
    return int64_t(v.size());
}

// The mean of a field's values at the four vertices of each tetrahedron (a field that is linear in the element: its value at its centre)
static void meanOfVertices(const fea::MeshResult& r, int field, std::vector<float>& out)
{
    const size_t nt = r.mesh->tets.size();
    out.assign(nt, 0.0f);
    if (field < 0 || field >= fea::Result::FIELD_COUNT || r.fields[field].size() != r.mesh->pos.size()) return;
    for (size_t t = 0; t < nt; ++t)
    {
        double s = 0;
        for (int q = 0; q < 4; ++q) s += r.fields[field][size_t(r.mesh->tets[t][size_t(q)])];
        out[t] = float(s / 4.0);
    }
}

void libfive_tetfea_mode_node_displacements(libfive_tetfea* f, int i, float* out)
{
    auto r = f->problem->mode(i);
    if (!r || !r->mesh) return;
    const size_t n = r->mesh->pos.size();
    if (r->fields[fea::Result::UX].size() != n) return;
    for (size_t k = 0; k < n; ++k)
    {
        out[3 * k] = r->fields[fea::Result::UX][k];
        out[3 * k + 1] = r->fields[fea::Result::UY][k];
        out[3 * k + 2] = r->fields[fea::Result::UZ][k];
    }
}

int64_t libfive_tetfea_mode_element_values(libfive_tetfea* f, int i, int field, float* out, int64_t capacity)
{
    auto r = f->problem->mode(i);
    if (!r || !r->mesh) return 0;
    std::vector<float> v;
    r->elementValues(field, v);
    return copyElementValues(v, out, capacity);
}

void libfive_tetfea_delete(libfive_tetfea* f)
{
    delete f;
}

struct libfive_tetthermal_
{
    std::unique_ptr<fea::TetThermalProblem> problem;
    std::string message;
    bool prepared = false, solved = false;    uint64_t salt = 0;                  // the serials of the results, from the whole problem (0: counted)
    std::vector<fea::topopt::Mirror> mirrors;     // (planes the design is to be kept symmetric about, asked for)
    bool symmetryAuto = false;
    // What the density-based optimisation is asked for (libfive_tetthermal_opt_*): the measures, the formulas over them, the objective's name and sign
    std::vector<fea::TetThermalProblem::DensityMeasureSpec> measures;
    fea::topopt::Program program;
    std::string label;
    double objectiveSign = 1.0, sharpness = 16.0, startDensity = 0.3;
};

libfive_tetthermal* libfive_tetthermal_new(libfive_tree shape, libfive_region3 r, float h, float conductivity)
{
    auto f = new libfive_tetthermal_;
    f->problem.reset(new fea::TetThermalProblem(
        Tree(shape), Eigen::Vector3d(r.X.lower, r.Y.lower, r.Z.lower),
        Eigen::Vector3d(r.X.upper, r.Y.upper, r.Z.upper), h, conductivity));
    return f;
}

int libfive_tetthermal_set_mesh(libfive_tetthermal* f, int64_t node_count, const double* positions, int64_t tet_count, const int32_t* tets)
{
    std::shared_ptr<fea::TetMesh> mesh;
    if (!tetMeshFromArrays(node_count, positions, tet_count, tets, mesh, f->message)) return 0;
    f->problem->setMesh(mesh);
    f->prepared = f->solved = false;
    return 1;
}

void libfive_tetthermal_add_temperature(libfive_tetthermal* f, libfive_tree region, float value)
{
    f->problem->addTemperature(Tree(region), value);
    f->prepared = f->solved = false;
}

void libfive_tetthermal_add_heat(libfive_tetthermal* f, libfive_tree region, float watts)
{
    f->problem->addHeat(Tree(region), watts);
    f->prepared = f->solved = false;
}

void libfive_tetthermal_add_generation(libfive_tetthermal* f, libfive_tree region, float watts)
{
    f->problem->addGeneration(Tree(region), watts);
    f->prepared = f->solved = false;
}

void libfive_tetthermal_add_convection(libfive_tetthermal* f, libfive_tree region, float coefficient, float ambient)
{
    f->problem->addConvection(Tree(region), coefficient, ambient);
    f->prepared = f->solved = false;
}

void libfive_tetthermal_set_conductivity_field(libfive_tetthermal* f, libfive_tree k)
{
    f->problem->setConductivityField(Tree(k));
    f->prepared = f->solved = false;
}

void libfive_tetthermal_add_temperature_field(libfive_tetthermal* f, libfive_tree region, float value, libfive_tree field)
{
    f->problem->addTemperatureField(Tree(region), value, field ? Tree(field) : Tree::invalid());
    f->prepared = f->solved = false;
}

void libfive_tetthermal_add_heat_profile(libfive_tetthermal* f, libfive_tree region, float watts, libfive_tree profile)
{
    f->problem->addHeatProfile(Tree(region), watts, Tree(profile));
    f->prepared = f->solved = false;
}

void libfive_tetthermal_add_generation_profile(libfive_tetthermal* f, libfive_tree region, float watts, libfive_tree profile)
{
    f->problem->addGenerationProfile(Tree(region), watts, Tree(profile));
    f->prepared = f->solved = false;
}

void libfive_tetthermal_add_convection_fields(libfive_tetthermal* f, libfive_tree region, float coefficient,
                                              libfive_tree coefficient_field, float ambient, libfive_tree ambient_field)
{
    f->problem->addConvectionFields(Tree(region), coefficient, coefficient_field ? Tree(coefficient_field) : Tree::invalid(),
                                    ambient, ambient_field ? Tree(ambient_field) : Tree::invalid());
    f->prepared = f->solved = false;
}

int libfive_tetthermal_prepare(libfive_tetthermal* f)
{
    f->message.clear();
    f->prepared = f->problem->prepare(f->message);
    return f->prepared ? 1 : 0;
}

uint64_t libfive_tetthermal_hash(libfive_tetthermal* f)
{
    return f->prepared ? f->problem->hash() : 0;
}

int libfive_tetthermal_save(libfive_tetthermal* f, const char* path)
{
    if (!f || !path || !f->problem) return 0;
    return fea::ResultIO::save(*f->problem, path) ? 1 : 0;
}

libfive_tetthermal* libfive_tetthermal_load(const char* path)
{
    if (!path) return nullptr;
    auto p = fea::ResultIO::loadTetThermal(path);
    if (!p) return nullptr;
    auto f = new libfive_tetthermal_;
    f->problem = std::move(p);
    f->prepared = f->solved = true;
    return f;
}

void libfive_tetthermal_set_salt(libfive_tetthermal* f, uint64_t salt)
{
    if (f) f->salt = salt;
}

int libfive_tetthermal_solve(libfive_tetthermal* f, int max_iterations, float tolerance)
{
    f->message.clear();
    f->solved = f->problem->solve(max_iterations, tolerance, f->message, &libfive::run_progress::cancelFlag());
    if (f->solved) fea::ResultIO::assignSerials(*f->problem, f->salt);
    return f->solved ? 1 : 0;
}

const char* libfive_tetthermal_message(libfive_tetthermal* f)
{
    return f->message.c_str();
}

void libfive_tetthermal_counts(libfive_tetthermal* f, int64_t* out)
{
    copyTetMesh(f->problem->mesh(), out);
}

void libfive_tetthermal_mesh(libfive_tetthermal* f, float* vertices, int32_t* tets, int32_t* faces, int32_t* face_tet)
{
    copyTetMesh(f->problem->mesh(), vertices, tets, faces, face_tet);
}

int64_t libfive_tetthermal_element_values(libfive_tetthermal* f, int field, float* out, int64_t capacity)
{
    auto r = f->problem->result();
    if (!r || !f->solved || !r->mesh) return 0;
    const size_t nt = r->mesh->tets.size();
    std::vector<float> v;
    if (field >= 1 && field <= 4 && r->elementStress.size() == nt)
    {
        // (the heat flux of the element itself, constant in it: |q| and qx qy qz)
        const size_t slot = field == 1 ? 3 : size_t(field - 2);
        v.resize(nt);
        for (size_t t = 0; t < nt; ++t) v[t] = r->elementStress[t][slot];
    }
    else
        meanOfVertices(*r, field, v);
    return copyElementValues(v, out, capacity);
}

libfive_tree libfive_tetthermal_field(libfive_tetthermal* f, int field)
{
    if (!f->solved) return nullptr;
    Tree t = fea::meshFieldTree(f->problem->result(), field);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

float libfive_tetthermal_field_min(libfive_tetthermal* f, int field)
{
    if (!f->solved || field < 0 || field >= fea::Result::FIELD_COUNT) return 0;
    return f->problem->result()->minValue[field];
}

float libfive_tetthermal_field_max(libfive_tetthermal* f, int field)
{
    if (!f->solved || field < 0 || field >= fea::Result::FIELD_COUNT) return 0;
    return f->problem->result()->maxValue[field];
}

double libfive_tetthermal_stat(libfive_tetthermal* f, int which)
{
    if (which == 9) return f->problem->stepsBack();
    if (which == 10) return f->problem->designVolume();
    auto r = f->problem->result();
    if (!r || !f->solved) return 0;
    switch (which)
    {
        case 0: return r->elements;
        case 1: return r->nodes;
        case 2: return r->iterations;
        case 3: return r->residual;
        case 4: return r->seconds;
        case 5: return r->heatIn;
        case 6: return r->heatOutFixed;
        case 7: return r->heatOutConvection;
        case 8: return f->problem->inputTemperature();
        case 11: return r->volume;
        default: return 0;
    }
}

void libfive_tetthermal_opt_clear(libfive_tetthermal* f)
{
    if (!f) return;
    f->measures.clear();
    f->program = fea::topopt::Program();
    f->label.clear();
}

int libfive_tetthermal_opt_measure(libfive_tetthermal* f, int kind, double a, double b, double c)
{
    if (!f) return -1;
    fea::TetThermalProblem::DensityMeasureSpec m;
    m.kind = kind;
    m.a = a;
    m.b = b;
    m.c = c;
    f->measures.push_back(m);
    return int(f->measures.size()) - 1;
}

void libfive_tetthermal_opt_op(libfive_tetthermal* f, int code, double value, int index)
{
    if (!f) return;
    fea::topopt::Program::Op op;
    op.code = code;
    op.value = value;
    op.index = index;
    f->program.ops.push_back(op);
}

void libfive_tetthermal_opt_start(libfive_tetthermal* f, double start_density, const char* label, double sign, double sharpness)
{
    if (!f) return;
    f->startDensity = start_density;
    f->label = label ? label : "";
    f->objectiveSign = sign;
    f->sharpness = sharpness;
}

void libfive_tetthermal_add_mirror(libfive_tetthermal* f, int axis, double at, int at_centre)
{
    if (!f) return;
    fea::topopt::Mirror m;
    m.axis = axis;
    m.at = at;
    m.atCentre = at_centre != 0;
    f->mirrors.push_back(m);
}

void libfive_tetthermal_set_symmetry_auto(libfive_tetthermal* f, int on)
{
    if (f) f->symmetryAuto = on != 0;
}

int libfive_tetthermal_mirror(libfive_tetthermal* f, int axis, double* at)
{
    if (!f) return 0;
    for (const auto& m : f->problem->mirrorsUsed())
        if (m.axis == axis)
        {
            if (at) *at = m.at;
            return m.atCentre ? 2 : 1;          // (2: found by itself, 1: asked for)
        }
    return 0;
}

int libfive_tetthermal_optimize_density(libfive_tetthermal* f, float penalty, float filter_radius, int iterations, const libfive_tree* keep, int keep_count,
                                        const libfive_tree* avoid, int avoid_count, int solver_iterations, float tolerance, int extrude)
{
    f->message.clear();
    fea::TetThermalProblem::DensityOpt s;
    s.extrude = extrude;
    s.sharpness = f->sharpness;
    s.mirrors = f->mirrors;
    s.symmetryAuto = f->symmetryAuto;
    s.measures = f->measures;
    s.program = f->program;
    s.program.measures = int(f->measures.size());
    s.objectiveLabel = f->label;
    s.objectiveSign = f->objectiveSign;
    s.startDensity = f->startDensity;
    s.penalty = penalty;
    s.filterRadius = filter_radius;
    s.iterations = iterations;
    s.solverIterations = solver_iterations;
    s.tolerance = tolerance;
    for (int i = 0; i < keep_count; ++i) s.keep.push_back(Tree(keep[i]));
    for (int i = 0; i < avoid_count; ++i) s.avoid.push_back(Tree(avoid[i]));
    const bool ok = f->problem->optimizeDensity(s, f->message, &libfive::run_progress::cancelFlag());
    if (ok) fea::ResultIO::assignSerials(*f->problem, f->salt);
    return ok ? 1 : 0;
}

int libfive_tetthermal_measure_history(libfive_tetthermal* f, int outputs, int index, double* out, int max)
{
    if (!f) return 0;
    const auto& h = outputs ? f->problem->outputHistory() : f->problem->baseHistory();
    const int n = std::min<int>(max, int(h.size()));
    for (int k = 0; k < n; ++k) out[k] = index >= 0 && size_t(index) < h[size_t(k)].size() ? h[size_t(k)][size_t(index)] : 0.0;
    return n;
}

libfive_tree libfive_tetthermal_density(libfive_tetthermal* f)
{
    auto r = f->problem->densityResult();
    if (!r) return nullptr;
    Tree t = fea::meshFieldTree(r, 0, true);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

libfive_tree libfive_tetthermal_density_at(libfive_tetthermal* f, int k)
{
    if (k < 0) return nullptr;
    auto r = f->problem->densityResultAt(size_t(k));
    if (!r) return nullptr;
    Tree t = fea::meshFieldTree(r, 0, true);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

int libfive_tetthermal_history(libfive_tetthermal* f, double* out, int max)
{
    const auto& h = f->problem->designHistory();
    const int n = std::min<int>(max, int(h.size()));
    for (int i = 0; i < n; ++i) out[i] = h[size_t(i)];
    return n;
}

double libfive_tetthermal_cut_threshold(libfive_tetthermal* f)
{
    return f && f->problem ? f->problem->cutThreshold() : 0.5;
}

int libfive_tetthermal_pieces(libfive_tetthermal* f, double threshold, double margin)
{
    return f->problem->pieces(threshold, margin);
}

void libfive_tetthermal_delete(libfive_tetthermal* f)
{
    delete f;
}

////////////////////////////////////////////////////////////////////////////////
// Flow on the tetrahedral mesh

struct libfive_tetflow_
{
    std::unique_ptr<fea::TetFlowProblem> problem;
    std::string message;
    bool prepared = false, solved = false;    uint64_t salt = 0;                  // the serials of the results, from the whole problem (0: counted)
    std::vector<fea::topopt::Mirror> mirrors;     // (planes the design is to be kept symmetric about, asked for)
    bool symmetryAuto = false;
    // What the density-based optimisation is asked for (libfive_tetflow_opt_*): the kind of each measure, the formulas over them, the objective's name and sign
    std::vector<int> measures;
    fea::topopt::Program program;
    std::string label;
    double objectiveSign = 1.0, sharpness = 16.0;
};

libfive_tetflow* libfive_tetflow_new(libfive_tree domain, libfive_region3 r, float h, float density, float viscosity)
{
    auto f = new libfive_tetflow_;
    f->problem.reset(new fea::TetFlowProblem(
        Tree(domain), Eigen::Vector3d(r.X.lower, r.Y.lower, r.Z.lower),
        Eigen::Vector3d(r.X.upper, r.Y.upper, r.Z.upper), h, density, viscosity));
    return f;
}

int libfive_tetflow_set_mesh(libfive_tetflow* f, int64_t node_count, const double* positions, int64_t tet_count, const int32_t* tets)
{
    std::shared_ptr<fea::TetMesh> mesh;
    if (!tetMeshFromArrays(node_count, positions, tet_count, tets, mesh, f->message)) return 0;
    f->problem->setMesh(mesh);
    f->prepared = f->solved = false;
    return 1;
}

void libfive_tetflow_add_inlet(libfive_tetflow* f, libfive_tree region, float dx, float dy, float dz, float speed,
                               float flow_rate, int profile)
{
    f->problem->addInlet(Tree(region), Eigen::Vector3d(dx, dy, dz), speed, flow_rate, profile);
    f->prepared = f->solved = false;
}

void libfive_tetflow_add_outlet(libfive_tetflow* f, libfive_tree region, float pressure)
{
    f->problem->addOutlet(Tree(region), pressure);
    f->prepared = f->solved = false;
}

void libfive_tetflow_add_wall(libfive_tetflow* f, libfive_tree region, float vx, float vy, float vz)
{
    f->problem->addWall(Tree(region), Eigen::Vector3d(vx, vy, vz));
    f->prepared = f->solved = false;
}

void libfive_tetflow_add_slip(libfive_tetflow* f, libfive_tree region)
{
    f->problem->addSlip(Tree(region));
    f->prepared = f->solved = false;
}

void libfive_tetflow_set_gravity(libfive_tetflow* f, float gx, float gy, float gz)
{
    f->problem->setBodyForce(Eigen::Vector3d(gx, gy, gz));
    f->prepared = f->solved = false;
}

void libfive_tetflow_set_options(libfive_tetflow* f, int stokes, int nonlinear_iterations, float relaxation,
                                 int direct_limit, int linear_iterations, float linear_tolerance, int newton)
{
    fea::TetFlowProblem::Options o;
    o.stokes = stokes != 0;
    if (nonlinear_iterations > 0) o.nonlinearIterations = nonlinear_iterations;
    if (relaxation > 0) o.relaxation = relaxation;
    if (direct_limit > 0) o.directLimit = direct_limit;
    if (linear_iterations > 0) o.linearIterations = linear_iterations;
    if (linear_tolerance > 0) o.linearTolerance = linear_tolerance;
    o.newton = newton != 0;
    f->problem->setOptions(o);
    f->prepared = f->solved = false;
}

int libfive_tetflow_prepare(libfive_tetflow* f)
{
    f->message.clear();
    f->prepared = f->problem->prepare(f->message);
    return f->prepared ? 1 : 0;
}

uint64_t libfive_tetflow_hash(libfive_tetflow* f)
{
    return f->prepared ? f->problem->hash() : 0;
}

int libfive_tetflow_save(libfive_tetflow* f, const char* path)
{
    if (!f || !path || !f->problem) return 0;
    return fea::ResultIO::save(*f->problem, path) ? 1 : 0;
}

libfive_tetflow* libfive_tetflow_load(const char* path)
{
    if (!path) return nullptr;
    auto p = fea::ResultIO::loadTetFlow(path);
    if (!p) return nullptr;
    auto f = new libfive_tetflow_;
    f->problem = std::move(p);
    f->prepared = f->solved = true;
    return f;
}

void libfive_tetflow_set_salt(libfive_tetflow* f, uint64_t salt)
{
    if (f) f->salt = salt;
}

int libfive_tetflow_solve(libfive_tetflow* f, float tolerance)
{
    f->message.clear();
    f->solved = f->problem->solve(tolerance, f->message, &libfive::run_progress::cancelFlag());
    if (f->solved) fea::ResultIO::assignSerials(*f->problem, f->salt);
    return f->solved ? 1 : 0;
}

const char* libfive_tetflow_message(libfive_tetflow* f)
{
    return f->message.c_str();
}

const char* libfive_tetflow_warning(libfive_tetflow* f)
{
    return f->problem->warning().c_str();
}

void libfive_tetflow_counts(libfive_tetflow* f, int64_t* out)
{
    copyTetMesh(f->problem->mesh(), out);
}

void libfive_tetflow_mesh(libfive_tetflow* f, float* vertices, int32_t* tets, int32_t* faces, int32_t* face_tet)
{
    copyTetMesh(f->problem->mesh(), vertices, tets, faces, face_tet);
}

int64_t libfive_tetflow_element_values(libfive_tetflow* f, int field, float* out, int64_t capacity)
{
    if (!f->solved || field < 0 || field >= fea::TetFlowProblem::FLOW_FIELD_COUNT) return 0;
    auto r = f->problem->result();
    if (!r || !r->mesh) return 0;
    const size_t nt = r->mesh->tets.size();
    std::vector<float> v;
    if (field == fea::TetFlowProblem::SPEED)
    {
        // (the speed of the element's mean velocity)
        std::vector<float> vx, vy, vz;
        meanOfVertices(*r, fea::TetFlowProblem::VX, vx);
        meanOfVertices(*r, fea::TetFlowProblem::VY, vy);
        meanOfVertices(*r, fea::TetFlowProblem::VZ, vz);
        v.resize(nt);
        for (size_t t = 0; t < nt; ++t) v[t] = std::sqrt(vx[t] * vx[t] + vy[t] * vy[t] + vz[t] * vz[t]);
    }
    else
        meanOfVertices(*r, field, v);
    return copyElementValues(v, out, capacity);
}

libfive_tree libfive_tetflow_field(libfive_tetflow* f, int field)
{
    if (!f->solved || field < 0 || field >= fea::TetFlowProblem::FLOW_FIELD_COUNT) return nullptr;
    Tree t = fea::meshFieldTree(f->problem->result(), field);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

float libfive_tetflow_field_min(libfive_tetflow* f, int field)
{
    if (!f->solved || field < 0 || field >= fea::TetFlowProblem::FLOW_FIELD_COUNT) return 0;
    return f->problem->result()->minValue[field];
}

float libfive_tetflow_field_max(libfive_tetflow* f, int field)
{
    if (!f->solved || field < 0 || field >= fea::TetFlowProblem::FLOW_FIELD_COUNT) return 0;
    return f->problem->result()->maxValue[field];
}

double libfive_tetflow_stat(libfive_tetflow* f, int which)
{
    if (!f->solved) return 0;
    const auto& s = f->problem->stats();
    switch (which)
    {
        case 0: return s.elements;
        case 1: return s.nodes;
        case 2: return s.unknowns;
        case 3: return s.nonlinearIterations;
        case 4: return s.residual;
        case 5: return s.seconds;
        case 6: return s.inletFlow;
        case 7: return s.outletFlow;
        case 8: return s.imbalance;
        case 9: return s.pressureDrop;
        case 10: return s.maxSpeed;
        case 11: return s.dissipation;
        case 12: return s.reynolds;
        case 13: return s.cellReynolds;
        case 14: return s.hydraulicDiameter;
        case 15: return s.elementsAcross;
        case 16: return s.wallForce.x();
        case 17: return s.wallForce.y();
        case 18: return s.wallForce.z();
        case 19: return s.converged ? 1 : 0;
        case 20: return s.linearSolver;
        case 21: return s.wallFlow;
        case 22: { auto r = f->problem->densityResult(); return r ? r->volume : 0; }
        case 23: return f->problem->optStepsBack();
        case 24: return f->problem->optStop();
        case 25: return f->problem->bodyVolume();
        case 26: return f->problem->designVolume();
        case 27: return f->problem->pieces();
        case 28: return double(f->problem->meshMirrors());
        default: return 0;
    }
}

int libfive_tetflow_items(libfive_tetflow* f, int kind, double* out, int max)
{
    if (!f->solved) return 0;
    if (kind == 2)
    {
        const auto& w = f->problem->wallForces();
        for (int i = 0; i < int(w.size()) && 3 * i + 2 < max; ++i)
            for (int a = 0; a < 3; ++a) out[3 * i + a] = w[size_t(i)][a];
        return int(w.size());
    }
    const auto& v = kind == 0 ? f->problem->inletFlows() : f->problem->outletFlows();
    for (int i = 0; i < int(v.size()) && i < max; ++i) out[i] = v[size_t(i)];
    return int(v.size());
}

int libfive_tetflow_solve_transient(libfive_tetflow* f, float dt, int steps, int store_every, float tolerance)
{
    f->message.clear();
    f->solved = f->problem->solveTransient(dt, steps, store_every, tolerance, f->message, &libfive::run_progress::cancelFlag());
    if (f->solved) fea::ResultIO::assignSerials(*f->problem, f->salt);
    return f->solved ? 1 : 0;
}

int libfive_tetflow_step_count(libfive_tetflow* f)
{
    return f->solved ? int(f->problem->stepCount()) : 0;
}

double libfive_tetflow_step_time(libfive_tetflow* f, int k)
{
    return (f->solved && k >= 0) ? f->problem->stepTime(size_t(k)) : 0.0;
}

int libfive_tetflow_step_iteration(libfive_tetflow* f, int k)
{
    return (f->solved && k >= 0) ? f->problem->stepIteration(size_t(k)) : -1;
}

libfive_tree libfive_tetflow_step_field(libfive_tetflow* f, int k, int field)
{
    if (!f->solved || k < 0 || field < 0 || field >= fea::TetFlowProblem::FLOW_FIELD_COUNT) return nullptr;
    auto r = f->problem->stepResult(size_t(k));
    if (!r) return nullptr;
    Tree t = fea::meshFieldTree(r, field);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

float libfive_tetflow_step_field_min(libfive_tetflow* f, int k, int field)
{
    if (!f->solved || k < 0 || field < 0 || field >= fea::TetFlowProblem::FLOW_FIELD_COUNT) return 0;
    auto r = f->problem->stepResult(size_t(k));
    return r ? r->minValue[field] : 0.0f;
}

float libfive_tetflow_step_field_max(libfive_tetflow* f, int k, int field)
{
    if (!f->solved || k < 0 || field < 0 || field >= fea::TetFlowProblem::FLOW_FIELD_COUNT) return 0;
    auto r = f->problem->stepResult(size_t(k));
    return r ? r->maxValue[field] : 0.0f;
}

double libfive_tetflow_step_stat(libfive_tetflow* f, int k, int which)
{
    if (!f->solved || k < 0 || size_t(k) >= f->problem->stepCount()) return 0;
    const auto& s = f->problem->stepStats(size_t(k));
    switch (which)
    {
        case 0: return s.elements;
        case 1: return s.nodes;
        case 2: return s.unknowns;
        case 3: return s.nonlinearIterations;
        case 4: return s.residual;
        case 5: return s.seconds;
        case 6: return s.inletFlow;
        case 7: return s.outletFlow;
        case 8: return s.imbalance;
        case 9: return s.pressureDrop;
        case 10: return s.maxSpeed;
        case 11: return s.dissipation;
        case 12: return s.reynolds;
        case 13: return s.cellReynolds;
        case 14: return s.hydraulicDiameter;
        case 15: return s.elementsAcross;
        case 16: return s.wallForce.x();
        case 17: return s.wallForce.y();
        case 18: return s.wallForce.z();
        case 19: return s.converged ? 1 : 0;
        case 20: return s.linearSolver;
        case 21: return s.wallFlow;
        default: return 0;
    }
}

int libfive_tetflow_streamlines(libfive_tetflow* f, int k, const double* seeds, int n, double max_time, int max_points,
                                int backward, double* out, int capacity, int* counts)
{
    if (!f->solved) return 0;
    auto r = k < 0 ? f->problem->result() : f->problem->stepResult(size_t(k));
    if (!r) return 0;
    std::vector<Eigen::Vector3d> pts;
    for (int i = 0; i < n; ++i) pts.emplace_back(seeds[3 * i], seeds[3 * i + 1], seeds[3 * i + 2]);
    std::vector<std::vector<std::array<double, 5>>> lines;
    f->problem->streamlines(r, pts, max_time, std::max(2, max_points), backward != 0, lines);
    int need = 0;
    for (const auto& l : lines) need += int(l.size()) * 5;
    int pos = 0;
    for (size_t i = 0; i < lines.size(); ++i)
    {
        if (counts && int(i) < n) counts[i] = int(lines[i].size());
        for (const auto& p : lines[i])
            for (int c = 0; c < 5; ++c)
            {
                if (pos < capacity) out[pos] = p[size_t(c)];
                ++pos;
            }
    }
    if (counts)
        for (int i = int(lines.size()); i < n; ++i) counts[i] = 0;
    return need;
}

int libfive_tetflow_inlet_seeds(libfive_tetflow* f, int n, double* out)
{
    if (!f->prepared) return 0;
    const auto pts = f->problem->inletSeeds(n);
    for (size_t i = 0; i < pts.size(); ++i)
        for (int c = 0; c < 3; ++c) out[3 * i + size_t(c)] = pts[i][c];
    return int(pts.size());
}

void libfive_tetflow_opt_clear(libfive_tetflow* f)
{
    if (!f) return;
    f->measures.clear();
    f->program = fea::topopt::Program();
    f->label.clear();
}

int libfive_tetflow_opt_measure(libfive_tetflow* f, int kind)
{
    if (!f) return -1;
    f->measures.push_back(kind);
    return int(f->measures.size()) - 1;
}

void libfive_tetflow_opt_op(libfive_tetflow* f, int code, double value, int index)
{
    if (!f) return;
    fea::topopt::Program::Op op;
    op.code = code;
    op.value = value;
    op.index = index;
    f->program.ops.push_back(op);
}

void libfive_tetflow_opt_start(libfive_tetflow* f, const char* label, double sign, double sharpness)
{
    if (!f) return;
    f->label = label ? label : "";
    f->objectiveSign = sign;
    f->sharpness = sharpness;
}

int libfive_tetflow_optimize_density(libfive_tetflow* f, libfive_tree body, libfive_tree region, float dx, float dy, float dz, float lx, float ly,
                                     float lz, float filter_radius, int iterations, const libfive_tree* keep, int keep_count,
                                     const libfive_tree* avoid, int avoid_count, int extrude, float darcy)
{
    f->message.clear();
    fea::TetFlowProblem::DensityOpt s;
    if (body) s.body = Tree(body);
    if (region) s.region = Tree(region);
    s.flowDir = Eigen::Vector3d(dx, dy, dz);
    s.liftDir = Eigen::Vector3d(lx, ly, lz);
    s.filterRadius = filter_radius;
    s.iterations = iterations;
    s.extrude = extrude;
    if (darcy > 0) s.darcy = darcy;
    for (int i = 0; i < keep_count; ++i) s.keep.push_back(Tree(keep[i]));
    for (int i = 0; i < avoid_count; ++i) s.avoid.push_back(Tree(avoid[i]));
    for (const auto& m : f->mirrors) s.mirrors.push_back({m.axis, m.at, m.atCentre});
    s.symmetryAuto = f->symmetryAuto;
    s.measures = f->measures;
    s.program = f->program;
    s.program.measures = int(f->measures.size());
    s.objectiveLabel = f->label;
    s.objectiveSign = f->objectiveSign;
    s.sharpness = f->sharpness;
    const bool ok = f->problem->optimizeDensity(s, f->message, &libfive::run_progress::cancelFlag());
    f->solved = ok;
    if (ok) fea::ResultIO::assignSerials(*f->problem, f->salt);
    return ok ? 1 : 0;
}

int libfive_tetflow_measure_history(libfive_tetflow* f, int outputs, int index, double* out, int max)
{
    if (!f) return 0;
    const auto& h = outputs ? f->problem->outputHistory() : f->problem->baseHistory();
    const int n = std::min<int>(max, int(h.size()));
    for (int k = 0; k < n; ++k) out[k] = index >= 0 && size_t(index) < h[size_t(k)].size() ? h[size_t(k)][size_t(index)] : 0.0;
    return n;
}

void libfive_tetflow_add_mirror(libfive_tetflow* f, int axis, double at, int at_centre)
{
    if (!f) return;
    fea::topopt::Mirror m;
    m.axis = axis;
    m.at = at;
    m.atCentre = at_centre != 0;
    f->mirrors.push_back(m);
}

void libfive_tetflow_set_symmetry_auto(libfive_tetflow* f, int on)
{
    if (f) f->symmetryAuto = on != 0;
}

void libfive_tetflow_set_mesh_mirrors(libfive_tetflow* f, int count, const int* axes, const double* at)
{
    if (!f) return;
    std::vector<fea::MeshMirror> planes;
    for (int k = 0; k < count; ++k)
    {
        fea::MeshMirror m;
        m.axis = axes[k];
        m.at = at[k];
        planes.push_back(m);
    }
    f->problem->setMeshMirrors(std::move(planes));
}

int libfive_tetflow_mirror(libfive_tetflow* f, int axis, double* at)
{
    if (!f) return 0;
    for (const auto& m : f->problem->mirrorsUsed())
        if (m.axis == axis)
        {
            if (at) *at = m.at;
            return m.found ? 2 : 1;             // (2: found by itself, 1: asked for)
        }
    return 0;
}

void libfive_tetflow_direction(libfive_tetflow* f, int kind, double* out3)
{
    const Eigen::Vector3d d = kind == 1 ? f->problem->liftDirection() : f->problem->flowDirection();
    for (int c = 0; c < 3; ++c) out3[c] = d[c];
}

libfive_tree libfive_tetflow_level(libfive_tetflow* f)
{
    auto r = f->problem->densityResult();
    if (!r) return nullptr;
    Tree t = fea::meshFieldTree(r, 0, true);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

int libfive_tetflow_history(libfive_tetflow* f, int kind, double* out, int max)
{
    const auto& h = kind == 1 ? f->problem->liftHistory() : f->problem->dragHistory();
    for (int i = 0; i < int(h.size()) && i < max; ++i) out[i] = h[size_t(i)];
    return int(h.size());
}

libfive_tree libfive_tetflow_level_at(libfive_tetflow* f, int k)
{
    if (k < 0) return nullptr;
    auto r = f->problem->densityResultAt(size_t(k));
    if (!r) return nullptr;
    Tree t = fea::meshFieldTree(r, 0, true);
    if (!t.is_valid()) return nullptr;
    return t.release();
}

void libfive_tetflow_delete(libfive_tetflow* f)
{
    delete f;
}

void libfive_fea_delete(libfive_fea* f)
{
    delete f;
}

struct libfive_thermal_
{
    std::unique_ptr<fea::ThermalProblem> problem;
    std::string message;
    bool solved = false;    uint64_t salt = 0;                  // the serials of the results, from the whole problem (0: counted)
};

libfive_thermal* libfive_thermal_new(libfive_tree shape, libfive_region3 r,
                                     float element_size, float conductivity)
{
    auto t = new libfive_thermal_;
    t->problem.reset(new fea::ThermalProblem(
        Tree(shape), Eigen::Vector3d(r.X.lower, r.Y.lower, r.Z.lower),
        Eigen::Vector3d(r.X.upper, r.Y.upper, r.Z.upper), element_size, conductivity));
    return t;
}

void libfive_thermal_set_element(libfive_thermal* t, int element)
{
    t->problem->setElement(element == 0 ? fea::Element::Tet : fea::Element::Hex);
}

void libfive_thermal_add_temperature(libfive_thermal* t, libfive_tree region, float value)
{
    t->problem->addTemperature(Tree(region), value);
}

void libfive_thermal_add_heat(libfive_thermal* t, libfive_tree region, float power)
{
    t->problem->addHeat(Tree(region), power);
}

void libfive_thermal_add_convection(libfive_thermal* t, libfive_tree region, float coefficient,
                                    float ambient)
{
    t->problem->addConvection(Tree(region), coefficient, ambient);
}

void libfive_thermal_add_generation(libfive_thermal* t, libfive_tree region, float power)
{
    t->problem->addGeneration(Tree(region), power);
}

int libfive_thermal_prepare(libfive_thermal* t)
{
    t->message.clear();
    return t->problem->prepare(t->message) ? 1 : 0;
}

uint64_t libfive_thermal_hash(libfive_thermal* t)
{
    return t->problem->hash();
}

int libfive_thermal_save(libfive_thermal* f, const char* path)
{
    if (!f || !path || !f->problem) return 0;
    return fea::ResultIO::save(*f->problem, path) ? 1 : 0;
}

libfive_thermal* libfive_thermal_load(const char* path)
{
    if (!path) return nullptr;
    auto p = fea::ResultIO::loadThermal(path);
    if (!p) return nullptr;
    auto f = new libfive_thermal_;
    f->problem = std::move(p);
    f->solved = true;
    return f;
}

void libfive_thermal_set_salt(libfive_thermal* f, uint64_t salt)
{
    if (f) f->salt = salt;
}

int libfive_thermal_solve(libfive_thermal* t, int max_iterations, float tolerance)
{
    t->message.clear();
    t->solved = t->problem->solve(max_iterations, tolerance, t->message);
    if (t->solved) fea::ResultIO::assignSerials(*t->problem, t->salt);
    return t->solved ? 1 : 0;
}

const char* libfive_thermal_message(libfive_thermal* t)
{
    return t->message.c_str();
}

libfive_tree libfive_thermal_field(libfive_thermal* t, int field)
{
    if (!t->solved || field < 0 || field > 4) return nullptr;
    Tree f = fea::fieldTree(t->problem->result(), field);
    if (!f.is_valid()) return nullptr;
    return f.release();
}

float libfive_thermal_field_min(libfive_thermal* t, int field)
{
    if (!t->solved || field < 0 || field > 4) return 0;
    return t->problem->result()->minValue[field];
}

float libfive_thermal_field_max(libfive_thermal* t, int field)
{
    if (!t->solved || field < 0 || field > 4) return 0;
    return t->problem->result()->maxValue[field];
}

double libfive_thermal_stat(libfive_thermal* t, int which)
{
    const auto& p = *t->problem;
    switch (which)
    {
        case 0: return p.elements;
        case 1: return p.nodes;
        case 2: return p.iterations;
        case 3: return p.residual;
        case 4: return p.seconds;
        case 5: return p.heatIn;
        case 6: return p.heatOutFixed;
        case 7: return p.heatOutConvection;
        default: return 0;
    }
}

void libfive_thermal_delete(libfive_thermal* t)
{
    delete t;
}

namespace {
struct CompiledTree
{
    CompiledTree(const Tree& t) : tree(t), deck(std::make_shared<Deck>(t)) {}
    Tree tree;                              // (kept, so that the tree the tape was made of is not freed and its address is not another tree's)
    std::shared_ptr<Deck> deck;
    std::vector<std::shared_ptr<Deck>> others;
    std::vector<std::unique_ptr<ArrayEvaluator>> evaluators;
    std::map<Tree::Id, float> numbers;
    std::mutex use;
};
std::mutex compiledLock;
std::list<std::shared_ptr<CompiledTree>> compiledTrees;

std::shared_ptr<CompiledTree> compiledTreeOf(const Tree& tree)
{
    std::lock_guard<std::mutex> g(compiledLock);
    for (auto it = compiledTrees.begin(); it != compiledTrees.end(); ++it)
    {
        if ((*it)->tree.id() == tree.id())
        {
            auto found = *it;
            compiledTrees.splice(compiledTrees.begin(), compiledTrees, it);
            return found;
        }
    }
    auto made = std::make_shared<CompiledTree>(tree);
    compiledTrees.push_front(made);
    if (compiledTrees.size() > 4) compiledTrees.pop_back();
    return made;
}

void readPoints(ArrayEvaluator& e, const float* xyz, float* out, size_t first, size_t last)
{
    const size_t N = ArrayEvaluator::N;
    for (size_t start = first; start < last; start += N)
    {
        const size_t count_ = std::min(N, last - start);
        for (size_t k = 0; k < count_; ++k)
        {
            const float* p = xyz + 3 * (start + k);
            e.set(Eigen::Vector3f(p[0], p[1], p[2]), k);
        }
        const auto vs = e.values(count_);
        for (size_t k = 0; k < count_; ++k) out[start + k] = vs(k);
    }
}

void readShared(CompiledTree& c, const float* xyz, float* out, size_t n, const std::map<Tree::Id, float>* vars)
{
    std::map<Tree::Id, float> numbers;
    DefaultVars::forEach([&](Tree::Id id, float value) { numbers[id] = value; });
    if (vars) for (const auto& v : *vars) numbers[v.first] = v.second;
    if (numbers != c.numbers) { c.evaluators.clear(); c.numbers = numbers; }

    // (at most 128 MB of kept evaluators for a tree: each holds 256 numbers a clause)
    const size_t bytes = (c.deck->num_clauses + 1) * ArrayEvaluator::N * sizeof(float);
    const size_t room = std::max<size_t>(1, (size_t(128) << 20) / bytes);
    const size_t cores = std::max(1u, std::thread::hardware_concurrency());
    const size_t threads = c.deck->oracles.empty() ? 1 : std::min(std::min(cores, room), std::max<size_t>(1, n / 16));
    while (c.others.size() + 1 < threads) c.others.push_back(std::make_shared<Deck>(c.tree));
    if (c.evaluators.size() < threads) c.evaluators.resize(threads);

    const auto read = [&](size_t thread, size_t first, size_t last) {
        auto& kept = c.evaluators[thread];
        if (!kept)
        {
            const auto& deck = thread == 0 ? c.deck : c.others[thread - 1];
            if (vars) kept.reset(new ArrayEvaluator(deck, *vars));
            else      kept.reset(new ArrayEvaluator(deck));
        }
        readPoints(*kept, xyz, out, first, last);
    };
    if (threads <= 1)
    {
        read(0, 0, n);
        return;
    }
    const size_t per = (n + threads - 1) / threads;
    std::vector<std::thread> pool;
    for (size_t k = 1; k < threads; ++k)
    {
        const size_t a = k * per, b = std::min(n, a + per);
        if (a < b) pool.emplace_back(read, k, a, b);
    }
    read(0, 0, std::min(n, per));
    for (auto& th : pool) th.join();
}
}

void libfive_tree_eval_points_vars(libfive_tree t, const float* xyz, int n, float* out,
                                   const libfive_tree* vars, const float* values, int count)
{
    if (!t || n <= 0) return;
    const Tree tree(t);
    std::map<Tree::Id, float> m;
    for (int i = 0; i < count; ++i) m[static_cast<Tree::Id>(vars[i])] = values[i];
    if (n <= 4096)
    {
        const auto compiled = compiledTreeOf(tree);
        std::lock_guard<std::mutex> use(compiled->use);
        readShared(*compiled, xyz, out, size_t(n), &m);
        return;
    }
    parallelChunks(size_t(n), 4096, [&](size_t first, size_t last) {
        ArrayEvaluator e(tree, m);
        const size_t N = ArrayEvaluator::N;
        for (size_t start = first; start < last; start += N)
        {
            const size_t count_ = std::min(N, last - start);
            for (size_t k = 0; k < count_; ++k)
            {
                const float* p = xyz + 3 * (start + k);
                e.set(Eigen::Vector3f(p[0], p[1], p[2]), k);
            }
            const auto vs = e.values(count_);
            for (size_t k = 0; k < count_; ++k) out[start + k] = vs(k);
        }
    });
}

void libfive_tree_eval_points(libfive_tree t, const float* xyz, int n, float* out)
{
    if (!t || n <= 0) return;
    const Tree tree(t);
    if (n <= 4096)
    {
        const auto compiled = compiledTreeOf(tree);
        std::lock_guard<std::mutex> use(compiled->use);
        readShared(*compiled, xyz, out, size_t(n), nullptr);     // (the numbers the kernel knows the variables by: DefaultVars)
        return;
    }
    parallelChunks(size_t(n), 4096, [&](size_t first, size_t last) {
        ArrayEvaluator e(tree);
        const size_t N = ArrayEvaluator::N;
        for (size_t start = first; start < last; start += N)
        {
            const size_t count = std::min(N, last - start);
            for (size_t k = 0; k < count; ++k)
            {
                const float* p = xyz + 3 * (start + k);
                e.set(Eigen::Vector3f(p[0], p[1], p[2]), k);
            }
            const auto vs = e.values(count);
            for (size_t k = 0; k < count; ++k) out[start + k] = vs(k);
        }
    });
}

namespace {
std::string lattice_error;
std::string lattice_warning;     // what the last conformal layout leaves in doubt (libfive_lattice_last_warning)

libfive_graph* toC(const libfive::lattice::Graph& g)
{
    auto out = new libfive_graph;
    out->node_count = int(g.nodes.size());
    out->beam_count = int(g.beams.size());
    out->nodes = new float[g.nodes.size() * 3 + 1];
    out->beams = new int[g.beams.size() * 2 + 1];
    for (size_t i = 0; i < g.nodes.size(); ++i)
        for (int a = 0; a < 3; ++a) out->nodes[3 * i + a] = float(g.nodes[i][a]);
    for (size_t i = 0; i < g.beams.size(); ++i)
    {
        out->beams[2 * i] = g.beams[i][0];
        out->beams[2 * i + 1] = g.beams[i][1];
    }
    return out;
}
}   // anonymous namespace

libfive_graph* libfive_lattice_volume_graph(libfive_tree body, libfive_region3 region,
                                            float spacing, int mode, int relax, unsigned seed)
{
    lattice_error.clear();
    try
    {
        const auto g = libfive::lattice::volumeGraph(
                Tree(body), Eigen::Vector3d(region.X.lower, region.Y.lower, region.Z.lower),
                Eigen::Vector3d(region.X.upper, region.Y.upper, region.Z.upper),
                spacing, mode, relax, seed, lattice_error);
        if (g.beams.empty())
        {
            if (lattice_error.empty()) lattice_error = "no beams";
            return nullptr;
        }
        return toC(g);
    }
    catch (const std::exception& e)
    {
        lattice_error = e.what();
        return nullptr;
    }
}

libfive_graph* libfive_lattice_surface_graph(libfive_tree body, libfive_region3 region,
                                             float spacing, int mode, unsigned seed)
{
    lattice_error.clear();
    try
    {
        const auto g = libfive::lattice::surfaceGraph(
                Tree(body), Eigen::Vector3d(region.X.lower, region.Y.lower, region.Z.lower),
                Eigen::Vector3d(region.X.upper, region.Y.upper, region.Z.upper),
                spacing, mode, seed, lattice_error);
        if (g.beams.empty())
        {
            if (lattice_error.empty()) lattice_error = "no beams";
            return nullptr;
        }
        return toC(g);
    }
    catch (const std::exception& e)
    {
        lattice_error = e.what();
        return nullptr;
    }
}

libfive_graph* libfive_lattice_points_graph(const float* points, int count, int mode)
{
    lattice_error.clear();
    std::vector<Eigen::Vector3d> pts;
    for (int i = 0; i < count; ++i)
        pts.emplace_back(points[3 * i], points[3 * i + 1], points[3 * i + 2]);
    if (pts.size() < 4)
    {
        lattice_error = "need at least 4 points";
        return nullptr;
    }
    return toC(libfive::lattice::pointsGraph(pts, mode));
}

libfive_graph* libfive_surface_cells(libfive_tree body, const libfive_tree* vars, const float* values, int var_count,
                                     const double* lo3, const double* hi3, const double* direction3, int grid_offset,
                                     int layout, libfive_tree region,
                                     double cell, const float* unit_beams, int unit_beam_count,
                                     double depth, int layers, double radius, double height_dir, double lift, double* info)
{
    lattice_error.clear();
    lattice_warning.clear();
    if (!body || !lo3 || !hi3 || !direction3 || !unit_beams || unit_beam_count < 1)
    {
        lattice_error = "no body, or the cell has no beams";
        return nullptr;
    }
    std::map<Tree::Id, float> m;
    for (int i = 0; i < var_count; ++i) m[static_cast<Tree::Id>(vars[i])] = values[i];
    std::vector<std::array<Eigen::Vector3d, 2>> beams;
    beams.resize(static_cast<size_t>(unit_beam_count));
    for (int i = 0; i < unit_beam_count; i++)
        for (int e = 0; e < 2; e++)
            beams[size_t(i)][size_t(e)] = Eigen::Vector3d(unit_beams[6 * i + 3 * e], unit_beams[6 * i + 3 * e + 1],
                                                          unit_beams[6 * i + 3 * e + 2]);
    libfive::lattice::Graph g;
    libfive::lattice::SurfaceBeamsInfo stats;
    Eigen::Vector3d used = Eigen::Vector3d::Zero();
    std::string error;
    std::unique_ptr<Tree> regionTree;
    if (region) regionTree.reset(new Tree(region));
    if (!libfive::lattice::fieldCells(Tree(body), m, Eigen::Vector3d(lo3[0], lo3[1], lo3[2]),
                                      Eigen::Vector3d(hi3[0], hi3[1], hi3[2]),
                                      Eigen::Vector3d(direction3[0], direction3[1], direction3[2]), grid_offset, layout,
                                      regionTree.get(), cell,
                                      beams, depth, layers, radius, height_dir, lift, g.nodes, g.beams, stats, used, error))
    {
        lattice_error = error;
        return nullptr;
    }
    lattice_warning = stats.warning;
    if (info)
    {
        info[0] = double(stats.cells);
        info[1] = double(stats.cellsDropped);
        info[2] = double(stats.nodes);
        info[3] = double(stats.beams);
        info[4] = used[0];
        info[5] = used[1];
        info[6] = used[2];
        info[7] = stats.radius;
        info[8] = double(stats.layers);
        info[9] = stats.thickness;
    }
    return toC(g);
}

libfive_surface_patch* libfive_surface_select(libfive_tree body, const libfive_tree* vars, const float* values, int var_count,
                                              const double* lo3, const double* hi3, const double* seed3,
                                              double angle_degrees, int mode, double max_radius, double spacing)
{
    lattice_error.clear();
    if (!body || !lo3 || !hi3 || !seed3)
    {
        lattice_error = "no body, or no seed";
        return nullptr;
    }
    std::map<Tree::Id, float> m;
    for (int i = 0; i < var_count; ++i) m[static_cast<Tree::Id>(vars[i])] = values[i];
    libfive::lattice::SurfacePatch patch;
    std::string error;
    if (!libfive::lattice::selectSurfacePatch(Tree(body), m, Eigen::Vector3d(seed3[0], seed3[1], seed3[2]), angle_degrees, mode,
                                              max_radius, spacing, Eigen::Vector3d(lo3[0], lo3[1], lo3[2]),
                                              Eigen::Vector3d(hi3[0], hi3[1], hi3[2]), patch, error))
    {
        lattice_error = error;
        return nullptr;
    }
    auto* out = new libfive_surface_patch;
    out->count = uint32_t(patch.points.size());
    out->points = new float[3 * patch.points.size()];
    out->normals = new float[3 * patch.points.size()];
    for (size_t i = 0; i < patch.points.size(); ++i)
        for (int k = 0; k < 3; ++k)
        {
            out->points[3 * i + size_t(k)] = float(patch.points[i][k]);
            out->normals[3 * i + size_t(k)] = float(patch.normals[i][k]);
        }
    for (int k = 0; k < 3; ++k) out->seed_point[k] = patch.seedPoint[k];
    out->seed_distance = patch.seedDistance;
    out->spacing = patch.spacing;
    out->stopped = patch.stopped ? 1 : 0;
    return out;
}

void libfive_surface_patch_delete(libfive_surface_patch* p)
{
    if (!p) return;
    delete[] p->points;
    delete[] p->normals;
    delete p;
}

libfive_tree libfive_points_surface(const float* xyz, const float* normals, uint32_t count, double sigma)
{
    lattice_error.clear();
    if (!xyz || !normals || count == 0 || !(sigma > 0))
    {
        lattice_error = "no points, or no width for the surface they make";
        return nullptr;
    }
    std::vector<Eigen::Vector3d> pts(count), nrm(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        pts[i] = Eigen::Vector3d(xyz[3 * i], xyz[3 * i + 1], xyz[3 * i + 2]);
        nrm[i] = Eigen::Vector3d(normals[3 * i], normals[3 * i + 1], normals[3 * i + 2]);
    }
    return libfive::lattice::orientedPointsTree(pts, nrm, sigma).release();
}

libfive_tree libfive_points_distance(const float* xyz, uint32_t count)
{
    lattice_error.clear();
    if (!xyz || !count)
    {
        lattice_error = "there are no points";
        return nullptr;
    }
    std::vector<Eigen::Vector3d> pts;
    pts.reserve(count);
    for (uint32_t i = 0; i < count; ++i) pts.emplace_back(xyz[3 * i], xyz[3 * i + 1], xyz[3 * i + 2]);
    return libfive::lattice::pointsDistanceTree(pts).release();
}

libfive_tree libfive_surface_tpms(libfive_tree body, const libfive_tree* vars, const float* values, int var_count,
                                  const double* lo3, const double* hi3, const double* direction3, int grid_offset,
                                  int layout, libfive_tree region,
                                  double cell, double depth, int layers, double height_dir, double lift, int kind, double thickness,
                                  int style, double offset, double skin, double* info)
{
    lattice_error.clear();
    lattice_warning.clear();
    if (!body || !lo3 || !hi3 || !direction3)
    {
        lattice_error = "no body";
        return nullptr;
    }
    std::map<Tree::Id, float> m;
    for (int i = 0; i < var_count; ++i) m[static_cast<Tree::Id>(vars[i])] = values[i];
    libfive::lattice::SurfaceBeamsInfo stats;
    Eigen::Vector3d used = Eigen::Vector3d::Zero();
    std::string error;
    std::vector<Tree> out;
    std::unique_ptr<Tree> regionTree;
    if (region) regionTree.reset(new Tree(region));
    if (!libfive::lattice::fieldCellTpms(Tree(body), m, Eigen::Vector3d(lo3[0], lo3[1], lo3[2]),
                                         Eigen::Vector3d(hi3[0], hi3[1], hi3[2]),
                                         Eigen::Vector3d(direction3[0], direction3[1], direction3[2]), grid_offset, layout,
                                         regionTree.get(), cell, depth, layers,
                                         height_dir, lift, kind, thickness, style, offset, skin, out, stats, used, error))
    {
        lattice_error = error;
        return nullptr;
    }
    lattice_warning = stats.warning;
    if (info)
    {
        info[0] = double(stats.cells);
        info[1] = 0;
        info[2] = double(stats.nodes);
        info[3] = 0;
        info[4] = used[0];
        info[5] = used[1];
        info[6] = used[2];
        info[7] = 0;
        info[8] = double(stats.layers);
        info[9] = stats.thickness;
    }
    return out[0].release();
}

void libfive_graph_delete(libfive_graph* g)
{
    if (!g) return;
    delete[] g->nodes;
    delete[] g->beams;
    delete g;
}

const char* libfive_lattice_last_error(void)
{
    return lattice_error.c_str();
}

const char* libfive_lattice_last_warning(void)
{
    return lattice_warning.c_str();
}

libfive_tree libfive_beam_lattice(const float* nodes, int node_count, const int* beams,
                                  int beam_count, const float* radii, float blend)
{
    libfive::lattice::Graph g;
    std::vector<double> r;
    for (int i = 0; i < node_count; ++i)
    {
        g.nodes.emplace_back(nodes[3 * i], nodes[3 * i + 1], nodes[3 * i + 2]);
        r.push_back(radii[i]);
    }
    for (int i = 0; i < beam_count; ++i)
    {
        const int a = beams[2 * i], b = beams[2 * i + 1];
        if (a >= 0 && b >= 0 && a < node_count && b < node_count && a != b)
            g.beams.push_back({a, b});
    }
    return libfive::lattice::beamLattice(g, r, blend).release();
}

static std::vector<libfive::pointshapes::Control> pointshapeControls(const double* pos, const int* smooth, const int* turned, const double* rotate, const double* scale,
                                                                       const double* influence, const double* radius, const double* normal, int n)
{
    std::vector<libfive::pointshapes::Control> controls(size_t(std::max(0, n)));
    for (int i = 0; i < n; ++i)
    {
        auto& c = controls[size_t(i)];
        c.pos = Eigen::Vector3d(pos[3 * i], pos[3 * i + 1], pos[3 * i + 2]);
        c.smooth = smooth ? smooth[i] : -1;
        c.turned = turned && turned[i];
        if (rotate) c.rotate = Eigen::Vector3d(rotate[3 * i], rotate[3 * i + 1], rotate[3 * i + 2]);
        if (scale) c.scale = scale[i];
        if (influence) c.influence = influence[i];
        if (radius) c.radius = radius[i];
        if (normal)
        {
            c.planar = true;
            c.normal = Eigen::Vector3d(normal[0], normal[1], normal[2]);
        }
    }
    return controls;
}

int libfive_pointshape_polyline(const double* pos, const int* smooth, const int* turned, const double* rotate, const double* scale, const double* influence, const double* radius,
                                const double* normal, int n, int smooth_default, int closed, int pieces, int arc_pieces,
                                double* out_vertices, int* out_owner, double* out_t, int capacity)
{
    const auto controls = pointshapeControls(pos, smooth, turned, rotate, scale, influence, radius, normal, n);
    std::vector<std::pair<int, double>> owners;
    const auto v = libfive::pointshapes::polyline(controls, smooth_default != 0, closed != 0, pieces, &owners, arc_pieces);
    if (int(v.size()) > capacity) return int(v.size());
    for (size_t i = 0; i < v.size(); ++i)
    {
        out_vertices[3 * i] = v[i].x();
        out_vertices[3 * i + 1] = v[i].y();
        out_vertices[3 * i + 2] = v[i].z();
        if (out_owner) out_owner[i] = owners[i].first;
        if (out_t) out_t[i] = owners[i].second;
    }
    return int(v.size());
}

int libfive_pointshape_fillets(const double* pos, const int* smooth, const double* radius, const double* normal, int n, int smooth_default, int closed,
                               double* out, int capacity)
{
    const auto controls = pointshapeControls(pos, smooth, nullptr, nullptr, nullptr, nullptr, radius, normal, n);
    const auto arcs = libfive::pointshapes::fillets(controls, smooth_default != 0, closed != 0);
    if (int(arcs.size()) > capacity) return int(arcs.size());
    for (size_t i = 0; i < arcs.size(); ++i)
    {
        const auto& f = arcs[i];
        double* o = out + 11 * i;
        o[0] = double(f.control);
        for (int k = 0; k < 3; ++k)
        {
            o[1 + k] = f.a[k];
            o[4 + k] = f.b[k];
            o[7 + k] = f.centre[k];
        }
        o[10] = f.radius;
    }
    return int(arcs.size());
}

bool libfive_pointshape_plane(const double* pos, int n, double* frame)
{
    std::vector<Eigen::Vector3d> p;
    for (int i = 0; i < n; ++i) p.emplace_back(pos[3 * i], pos[3 * i + 1], pos[3 * i + 2]);
    return libfive::pointshapes::planeOf(p, frame);
}

libfive_tree libfive_field_gradient(libfive_tree t, int mode)
{
    return libfive::fields::gradientField(Tree(t), mode).release();
}

libfive_tree libfive_field_thickness(libfive_tree t, float max_thickness)
{
    return libfive::fields::thicknessField(Tree(t), max_thickness).release();
}

libfive_tree libfive_field_points(const float* xyz, const float* values, int n, int k,
                                  float power)
{
    std::vector<Eigen::Vector3d> pts;
    std::vector<double> vals;
    for (int i = 0; i < n; ++i)
    {
        pts.emplace_back(xyz[3 * i], xyz[3 * i + 1], xyz[3 * i + 2]);
        vals.push_back(values[i]);
    }
    return libfive::fields::pointCloudField(pts, vals, k, power).release();
}

libfive_tree libfive_field_noise(float scale, int octaves, unsigned seed, float gain,
                                 float lacunarity)
{
    return libfive::fields::noiseField(scale, octaves, seed, gain, lacunarity).release();
}

libfive_tree libfive_field_cellular(float scale, unsigned seed, int mode, float jitter)
{
    return libfive::fields::cellularField(scale, seed, mode, jitter).release();
}

libfive_tree libfive_field_overhang_lattice(libfive_tree part, const libfive_tree* vars, const float* values, int nvars,
                                            const double* frame, const int* dims, double pitch, double tan_slope, double reach,
                                            double min_z, int negate, double force_lo, double force_hi, double* stats, libfive_tree keep)
{
    if (!part || !frame || !dims) return nullptr;
    libfive::fields::OverhangLatticeParams p;
    const Tree keepTree = keep ? Tree(keep) : Tree::invalid();          // (the regions that are kept, or none: held until the lattice is made)
    if (keep) p.keep = &keepTree;
    for (int i = 0; i < 3; ++i) p.origin[i] = frame[i];
    for (int i = 0; i < 9; ++i) p.axes[i] = frame[3 + i];
    for (int i = 0; i < 3; ++i) p.n[i] = dims[i];
    p.pitch = pitch;
    p.tanSlope = tan_slope;
    p.reach = reach;
    p.minZ = min_z;
    p.mode = negate;                 // (1: the air is read the other way round, for a cut; 2: the draft)
    p.negate = negate == 1;
    p.forceLo = force_lo;
    p.forceHi = force_hi;
    std::map<Tree::Id, float> m;
    for (int i = 0; i < nvars; ++i) m[static_cast<Tree::Id>(vars[i])] = values[i];
    Tree out = libfive::fields::overhangLattice(Tree(part), m, p, stats);
    if (!out.is_valid()) return nullptr;
    return out.release();
}

libfive_tree libfive_field_bake_lattice(libfive_tree field, libfive_tree part, const libfive_tree* vars, const float* values, int nvars,
                                        const double* frame, const int* dims, double pitch, double reach, double* stats, libfive_tree* zone)
{
    if (!field || !part || !frame || !dims) return nullptr;
    libfive::fields::OverhangLatticeParams p;
    for (int i = 0; i < 3; ++i) p.origin[i] = frame[i];
    for (int i = 0; i < 9; ++i) p.axes[i] = frame[3 + i];
    for (int i = 0; i < 3; ++i) p.n[i] = dims[i];
    p.pitch = pitch;
    p.tanSlope = 0.0;
    p.reach = reach;
    p.minZ = 0.0;
    p.mode = 0;
    p.negate = false;
    p.forceLo = 1.0e30;
    p.forceHi = -1.0e30;
    std::map<Tree::Id, float> m;
    for (int i = 0; i < nvars; ++i) m[static_cast<Tree::Id>(vars[i])] = values[i];
    Tree z = Tree::invalid();
    Tree out = libfive::fields::bakeLattice(Tree(field), Tree(part), m, p, stats, zone ? &z : nullptr);
    if (!out.is_valid()) return nullptr;
    if (zone) *zone = z.is_valid() ? z.release() : nullptr;
    return out.release();
}

libfive_tree libfive_field_curvature(libfive_tree t, float h)
{
    return libfive::fields::curvatureField(Tree(t), h).release();
}

libfive_vec3 libfive_tree_eval_d(libfive_tree t, libfive_vec3 p)
{
    DerivArrayEvaluator e((Tree(t)));
    auto v = e.deriv({p.x, p.y, p.z});
    return {v.x(), v.y(), v.z()};
}

char* libfive_tree_print(libfive_tree t)
{
    std::stringstream ss;
    ss << Tree(t);
    const auto str = ss.str();

    auto out = static_cast<char*>(malloc(str.size() + 1 * sizeof(char)));
    memcpy(out, str.c_str(), str.size() + 1);
    return out;
}

char* libfive_tree_content_key(libfive_tree t)
{
    const auto str = treeContentKey(Tree(t));

    auto out = static_cast<char*>(malloc(str.size() + 1 * sizeof(char)));
    memcpy(out, str.c_str(), str.size() + 1);
    return out;
}

char* libfive_tree_persistent_key(libfive_tree t, const libfive_tree* vars, const float* values, int count)
{
    std::map<Tree::Id, float> m;
    for (int i = 0; i < count; ++i) m[static_cast<Tree::Id>(vars[i])] = values[i];
    // (of the tree as it was built: the optimizer's output differs from run to run in the order of operands)
    const auto str = treePersistentKey(Tree(t), m);
    if (str.empty()) return nullptr;
    auto out = static_cast<char*>(malloc(str.size() + 1 * sizeof(char)));
    memcpy(out, str.c_str(), str.size() + 1);
    return out;
}

int libfive_tree_expose_count(libfive_tree t)
{
    return int(exposableConstants(Tree(t)).size());
}

void libfive_tree_expose_values(libfive_tree t, float* out)
{
    const auto values = exposableConstants(Tree(t));
    for (size_t i = 0; i < values.size(); ++i) out[i] = values[i];
}

libfive_tree libfive_tree_expose(libfive_tree t, libfive_tree* with, int count)
{
    std::vector<Tree> trees;
    for (int i = 0; i < count; ++i) trees.push_back(Tree(with[i]));
    const Tree out = exposeConstants(Tree(t), trees);
    if (out == Tree::invalid()) return nullptr;
    return Tree(out).release();
}

void libfive_free_str(char* ptr) {
    free(ptr);
}

////////////////////////////////////////////////////////////////////////////////

libfive_contours* libfive_tree_render_slice(libfive_tree tree,
        libfive_region2 R, float z, float res)
{
    Region<2> region({R.X.lower, R.Y.lower}, {R.X.upper, R.Y.upper},
            Region<2>::Perp(z));
    BRepSettings settings;
    settings.min_feature = 1/res;
    auto cs = Contours::render(Tree(tree), region, settings);

    auto out = new libfive_contours;
    out->count = cs->contours.size();
    out->cs = new libfive_contour[out->count];

    size_t i=0;
    for (auto& c : cs->contours)
    {
        out->cs[i].count = c.size();
        out->cs[i].pts = new libfive_vec2[c.size()];

        size_t j=0;
        for (auto& pt : c)
        {
            out->cs[i].pts[j++] = {pt.x(), pt.y()};
        }
        i++;
    }

    return out;
}

libfive_contours3* libfive_tree_render_slice3(libfive_tree tree,
                                              libfive_region2 R, float z, float res)
{
    Region<2> region({R.X.lower, R.Y.lower}, {R.X.upper, R.Y.upper},
            Region<2>::Perp(z));
    BRepSettings settings;
    settings.min_feature = 1/res;
    auto cs = Contours::render(Tree(tree), region, settings);

    auto out = new libfive_contours3;
    out->count = cs->contours.size();
    out->cs = new libfive_contour3[out->count];

    size_t i=0;
    for (auto& c : cs->contours)
    {
        out->cs[i].count = c.size();
        out->cs[i].pts = new libfive_vec3[c.size()];

        size_t j=0;
        for (auto& pt : c)
        {
          // each 2D contour point is converted to a 3D point (with
          // this function's z argument as the Z coordinate)
          out->cs[i].pts[j++] = {pt.x(), pt.y(), z};
        }
        i++;
    }

    return out;
}

void libfive_tree_save_slice(libfive_tree tree, libfive_region2 R, float z, float res,
                        const char* f)
{
    Region<2> region({R.X.lower, R.Y.lower}, {R.X.upper, R.Y.upper},
            Region<2>::Perp(z));
    BRepSettings settings;
    settings.min_feature = 1/res;
    auto cs = Contours::render(Tree(tree), region, settings);
    cs->saveSVG(f);
}

namespace {

class CancelWithRun
{
public:
    explicit CancelWithRun(const BRepSettings& settings)
        : m_watch([this, &settings] {
            std::unique_lock<std::mutex> lock(m_mutex);
            while (!m_done)
            {
                if (libfive::run_progress::cancelFlag().load())
                {
                    settings.cancel.store(true);
                    break;
                }
                m_wake.wait_for(lock, std::chrono::milliseconds(50));
            }
        })
    {}

    ~CancelWithRun()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_done = true;
        }
        m_wake.notify_all();
        m_watch.join();
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_done = false;
    std::thread m_watch;        // (the last member: it runs as soon as it is made, and uses the ones above)
};

}   // namespace

libfive_mesh* libfive_tree_render_mesh_(libfive_tree tree, libfive_region3 R,
                                        const BRepSettings& settings,
                                        const std::map<Tree::Id, float>* vars = nullptr)
{
    Region<3> region({R.X.lower, R.Y.lower, R.Z.lower},
                     {R.X.upper, R.Y.upper, R.Z.upper});
    const CancelWithRun stop_with_run(settings);
    std::unique_ptr<Mesh> ms;
    if (vars && !vars->empty())
    {
        // (one evaluator for each worker, with the numbers of the variables)
        const auto t = Tree(tree).optimized();
        std::vector<Evaluator, Eigen::aligned_allocator<Evaluator>> es;
        es.reserve(settings.workers);
        for (unsigned i = 0; i < settings.workers; ++i)
        {
            es.emplace_back(Evaluator(t, *vars));
        }
        ms = Mesh::render(es.data(), region, settings);
    }
    else
    {
        ms = Mesh::render(Tree(tree), region, settings);
    }
    if (ms.get() == nullptr)
    {
        fprintf(stderr, "libfive_tree_render_mesh: got empty mesh\n");
        return nullptr;
    }

    auto out = new libfive_mesh;
    out->verts = new libfive_vec3[ms->verts.size()];
    out->vert_count = ms->verts.size();
    out->tris = new libfive_tri[ms->branes.size()];
    out->tri_count = ms->branes.size();

    size_t i;

    i=0;
    for (auto& v : ms->verts)
    {
        out->verts[i++] = {v.x(), v.y(), v.z()};
    }

    i=0;
    for (auto& t : ms->branes)
    {
        out->tris[i++] = {(uint32_t)t.x(), (uint32_t)t.y(), (uint32_t)t.z()};
    }

    return out;
}

libfive_mesh* libfive_tree_render_mesh(libfive_tree tree, libfive_region3 R, float res) {
  BRepSettings settings;
  settings.min_feature = 1/res;
  return libfive_tree_render_mesh_(tree, R, settings);
}

libfive_mesh* libfive_tree_render_mesh_vars(libfive_tree tree, libfive_region3 R, float res,
                                            const libfive_tree* vars, const float* values, int count) {
  BRepSettings settings;
  settings.min_feature = 1/res;
  std::map<Tree::Id, float> m;
  for (int i = 0; i < count; ++i) m[static_cast<Tree::Id>(vars[i])] = values[i];
  return libfive_tree_render_mesh_(tree, R, settings, &m);
}

libfive_mesh* libfive_tree_render_mesh_st(libfive_tree tree, libfive_region3 R, float res) {
  BRepSettings settings;
  settings.min_feature = 1/res;
  settings.workers = 1;
  return libfive_tree_render_mesh_(tree, R, settings);
}

libfive_mesh* libfive_tree_render_mesh_algo(libfive_tree tree, libfive_region3 R, float res,
                                             int algo, double max_err, int workers) {
  BRepSettings settings;
  settings.min_feature = 1/res;
  settings.workers = workers;
  settings.max_err = max_err;
  settings.alg = static_cast<BRepAlgorithm>(algo);
  return libfive_tree_render_mesh_(tree, R, settings);
}
 
libfive_mesh_coords* libfive_tree_render_mesh_coords(libfive_tree tree,
                                                     libfive_region3 R,
                                                     float res)
{
    Region<3> region({R.X.lower, R.Y.lower, R.Z.lower},
                     {R.X.upper, R.Y.upper, R.Z.upper});
    BRepSettings settings;
    settings.min_feature = 1/res;
    const CancelWithRun stop_with_run(settings);
    auto ms = Mesh::render(Tree(tree), region, settings);
    if (ms.get() == nullptr)
    {
        fprintf(stderr, "libfive_tree_render_mesh_coords: got empty mesh\n");
        return nullptr;
    }

    auto out = new libfive_mesh_coords;
    out->verts = new libfive_vec3[ms->verts.size()];
    out->vert_count = ms->verts.size();
    // need 4 times the count of triangles for coordinate indices
    // (3 vertices separated by -1 for each triangle)
    out->coord_indices = new int32_t[4 * ms->branes.size()];
    out->coord_index_count = 4 * ms->branes.size();

    size_t i;

    i=0;
    for (auto& v : ms->verts)
    {
        out->verts[i++] = {v.x(), v.y(), v.z()};
    }

    i=0;
    for (auto& t : ms->branes)
    {
      out->coord_indices[i++] = (int32_t)t.x();
      out->coord_indices[i++] = (int32_t)t.y();
      out->coord_indices[i++] = (int32_t)t.z();
      out->coord_indices[i++] = -1;
    }

    return out;
}

bool libfive_tree_save_mesh(libfive_tree tree, libfive_region3 R, float res, const char* f)
{
    Region<3> region({R.X.lower, R.Y.lower, R.Z.lower},
                     {R.X.upper, R.Y.upper, R.Z.upper});

    BRepSettings settings;
    settings.min_feature = 1/res;
    const CancelWithRun stop_with_run(settings);
    auto ms = Mesh::render(Tree(tree), region, settings);
    return ms && ms->saveSTL(f);
}

bool libfive_evaluator_save_mesh(libfive_evaluator evaluator, libfive_region3 R, const char *f)
{
    Region<3> region({R.X.lower, R.Y.lower, R.Z.lower},
                     {R.X.upper, R.Y.upper, R.Z.upper});

    BRepSettings settings; // TODO: pass it in as an argument
    settings.workers = 1;  // NOTE: temporary limitation
    auto ms = Mesh::render(evaluator, region, settings);
    return ms->saveSTL(f);
}

bool libfive_tree_save_meshes(
        libfive_tree trees[], libfive_region3 R,
        float res, float quality, const char* f)
{
    Region<3> region({R.X.lower, R.Y.lower, R.Z.lower},
                     {R.X.upper, R.Y.upper, R.Z.upper});

    BRepSettings settings;
    settings.min_feature = 1/res;
    settings.max_err = pow(10, -quality);
    const CancelWithRun stop_with_run(settings);
    std::list<const libfive::Mesh*> meshes;
    bool complete = true;
    for (unsigned i=0; trees[i] != nullptr; ++i){
        auto ms = Mesh::render(Tree(trees[i]), region, settings);
        if (!ms) { complete = false; break; }       // (stopped with the run: no file of half the bodies)
        meshes.push_back(ms.release());
    }

    const bool out = complete && Mesh::saveSTL(f, meshes);
    for (auto& m : meshes) {
        delete m;
    }
    return out;
}

libfive_pixels* libfive_tree_render_pixels(libfive_tree tree, libfive_region2 R,
                                 float z, float res)
{
    Voxels v({R.X.lower, R.Y.lower, z},
             {R.X.upper, R.Y.upper, z}, res);
    std::atomic_bool abort(false);
    auto h = Heightmap::render(Tree(tree), v, abort);

    libfive_pixels* out = new libfive_pixels;
    out->width = h->depth.cols();
    out->height = h->depth.rows();
    out->pixels = new bool[out->width * out->height];

    size_t i=0;
    for (unsigned y=0; y < out->height; ++y)
    {
        for (unsigned x=0; x < out->width; ++x)
        {
            out->pixels[i++] = !std::isinf(h->depth(y, x));
        }
    }

    return out;
}

libfive_evaluator libfive_tree_evaluator(libfive_tree tree, libfive_vars vars)
{
    std::map<libfive::Tree::Id, float> mapOfVars;
    for (unsigned i = 0; i < vars.size; ++i)
    {
        auto treeId = static_cast<libfive::Tree::Id>(vars.vars[i]);
        mapOfVars.insert(std::make_pair(treeId, vars.values[i]));
    }
    // TODO: For more than one worker
    return new Evaluator(Tree(tree), mapOfVars);
}

bool libfive_evaluator_update_vars(libfive_evaluator eval_tree, libfive_vars vars)
{
    std::map<libfive::Tree::Id, float> mapOfVars;
    for (unsigned i = 0; i < vars.size; ++i)
    {
        auto treeId = static_cast<libfive::Tree::Id>(vars.vars[i]);
        mapOfVars.insert(std::make_pair(treeId, vars.values[i]));
    }

    return eval_tree->updateVars(mapOfVars);
}

void libfive_evaluator_delete(libfive_evaluator ptr)
{
    // TODO: For more than one worker
    std::cout << "libfive_evaluator_delete";
    delete ptr;
}

////////////////////////////////////////////////////////////////////////////////

// These variables are injected into the compiler as definitions
const char* libfive_git_version(void)
{
    return GIT_TAG;
}

const char* libfive_git_revision(void)
{
    return GIT_REV;
}

const char* libfive_git_branch(void)
{
    return GIT_BRANCH;
}

////////////////////////////////////////////////////////////////////////////////
// Debug: on an access violation anywhere in the process, print the faulting
// thread's native stack (function, file:line where debug info exists) to
// stderr.  For tracking down crashes in the multi-threaded mesher.
#ifdef _WIN32
#define NOMINMAX
#include <atomic>
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")

static LONG WINAPI libfiveCrashHandler(EXCEPTION_POINTERS* info)
{
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    static std::atomic<bool> once{false};
    if (once.exchange(true)) return EXCEPTION_CONTINUE_SEARCH;
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(proc, nullptr, TRUE);
    CONTEXT ctx = *info->ContextRecord;
    STACKFRAME64 frame = {};
    frame.AddrPC.Offset = ctx.Rip;    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Rbp; frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Rsp; frame.AddrStack.Mode = AddrModeFlat;
    fprintf(stderr, "[crash] access violation at %p (%s address %p)\n",
            info->ExceptionRecord->ExceptionAddress,
            info->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
            (void*)info->ExceptionRecord->ExceptionInformation[1]);
    for (int k = 0; k < 40; k++) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(), &frame, &ctx,
                         nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) break;
        char buf[sizeof(SYMBOL_INFO) + 512];
        auto sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 511;
        DWORD64 disp = 0;
        IMAGEHLP_LINE64 line = {};
        line.SizeOfStruct = sizeof(line);
        DWORD ldisp = 0;
        const bool haveSym = SymFromAddr(proc, frame.AddrPC.Offset, &disp, sym);
        const bool haveLine = SymGetLineFromAddr64(proc, frame.AddrPC.Offset, &ldisp, &line);
        fprintf(stderr, "[crash]   #%d %s  %s:%lu\n", k, haveSym ? sym->Name : "?",
                haveLine ? line.FileName : "?", haveLine ? line.LineNumber : 0ul);
    }
    // The code addresses found on the stack as they are, each as module + offset (what a map file of the library names): a jump to a bad address
    // (a call through a freed object) leaves nothing that the walk above can follow
    const DWORD64 sp = info->ContextRecord->Rsp;
    HMODULE ripModule = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(info->ContextRecord->Rip), &ripModule);
    fprintf(stderr, "[crash] rip %p (%s)\n", reinterpret_cast<void*>(info->ContextRecord->Rip), ripModule ? "in a module" : "in no module");
    int shown = 0;
    for (int k = 0; k < 400 && shown < 40; k++) {
        DWORD64 value = 0;
        if (!ReadProcessMemory(proc, reinterpret_cast<const void*>(sp + 8 * DWORD64(k)), &value, sizeof(value), nullptr)) break;
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<const void*>(value), &mbi, sizeof(mbi))) continue;
        if (!(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) continue;
        HMODULE module = nullptr;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCSTR>(value), &module)) continue;
        char name[MAX_PATH] = {};
        GetModuleFileNameA(module, name, MAX_PATH);
        const char* base = strrchr(name, '\\');
        fprintf(stderr, "[crash]   stack+%d: %s+0x%llx\n", 8 * k, base ? base + 1 : name,
                static_cast<unsigned long long>(value - reinterpret_cast<DWORD64>(module)));
        ++shown;
    }
    fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

void libfive_debug_crash_handler(void)
{
    AddVectoredExceptionHandler(1, libfiveCrashHandler);
}
#else
void libfive_debug_crash_handler(void) {}
#endif
