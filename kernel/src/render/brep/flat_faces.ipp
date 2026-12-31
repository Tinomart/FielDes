/*
libfive: a CAD kernel for modeling with implicit functions

This Source Code Form is subject to the terms of the Mozilla Public
License, v. 2.0. If a copy of the MPL was not distributed with this file,
You can obtain one at http://mozilla.org/MPL/2.0/.
*/
//  1. A triangle is flat when the field's slope is the same at four places inside it, the field is zero there and the
//     triangle lies across that slope.  Only a triangle beside one of its own direction (or beside a sliver) is asked.
//  2. (Before 1.) Points closer than the tolerance are one point, and two triangles back to back go: dual contouring
//     can leave such pairs of slivers on a sharp edge.
//     A triangle that crosses a sharp edge from one face to the next is cut where the faces meet.
//  3. Flat triangles that share edges and a plane are one face; slivers whose corners lie in that plane belong to it.
//  4. A point on a straight edge between two faces, used by nothing else, is dropped from both.
//  5. Each face is triangulated from its outline and the outlines of its holes.  A face whose outline is not simple,
//     or whose new triangles do not cover the same area, stays as it was.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <numeric>
#include <thread>
#include <unordered_map>
#include <vector>

#include <manifold/polygon.h>

#include "libfive/eval/evaluator.hpp"
#include "libfive/render/brep/mesh.hpp"
#include "libfive/render/brep/region.hpp"
#include "libfive/render/brep/settings.hpp"

namespace libfive {
namespace {

using FlatTri = std::array<uint32_t, 3>;
struct FlatPlane { Eigen::Vector3d n = Eigen::Vector3d::Zero(); double d = 0; };

inline uint64_t flatEdge(uint32_t a, uint32_t b) { return (uint64_t(a) << 32) | b; }

// the triangle written from its lowest point, its turn kept
inline FlatTri turned(const FlatTri& t)
{
    const int k = t[0] < t[1] ? (t[0] < t[2] ? 0 : 2) : (t[1] < t[2] ? 1 : 2);
    return FlatTri{{t[k], t[(k + 1) % 3], t[(k + 2) % 3]}};
}

void evenFace(std::vector<FlatTri>& tris, const std::map<uint32_t, uint32_t>& outline, const FlatPlane& plane, std::vector<Eigen::Vector3d>& P)
{
    std::unordered_map<uint32_t, uint32_t> previous;
    for (const auto& kv : outline) {
        previous[kv.second] = kv.first;
    }
    std::unordered_map<uint32_t, double> spacing;          // how finely the face is outlined at a point
    for (const auto& kv : outline) {
        spacing[kv.first] = 0.5 * ((P[kv.second] - P[kv.first]).norm() + (P[previous[kv.first]] - P[kv.first]).norm());
    }
    std::unordered_map<uint64_t, uint32_t> half;           // an edge, walked from one point to the other: its triangle
    const auto link = [&](uint32_t t) {
        for (int e = 0; e < 3; ++e) {
            half[flatEdge(tris[t][e], tris[t][(e + 1) % 3])] = t;
        }
    };
    for (uint32_t t = 0; t < tris.size(); ++t) {
        link(t);
    }
    const auto third = [&](uint32_t t, uint32_t a, uint32_t b) {
        for (int c = 0; c < 3; ++c) {
            if (tris[t][c] != a && tris[t][c] != b) {
                return tris[t][c];
            }
        }
        return UINT32_MAX;
    };
    const auto forward = [&](uint32_t a, uint32_t b, uint32_t c) { return (P[b] - P[a]).cross(P[c] - P[a]).dot(plane.n) > 0; };
    // every turn raises the smallest angle of its two triangles, so this ends
    const auto turn = [&]() {
        for (int pass = 0; pass < 60; ++pass) {
            bool any = false;
            for (uint32_t t = 0; t < tris.size(); ++t) {
                for (int e = 0; e < 3; ++e) {
                    const uint32_t a = tris[t][e], b = tris[t][(e + 1) % 3];
                    const auto other = half.find(flatEdge(b, a));
                    if (other == half.end() || other->second == t) {
                        continue;          // (an edge of the outline)
                    }
                    const uint32_t s = other->second, c = third(t, a, b), d = third(s, a, b);
                    if (c == UINT32_MAX || d == UINT32_MAX || c == d || half.count(flatEdge(c, d)) || half.count(flatEdge(d, c))) {
                        continue;
                    }
                    // (turned when the two angles across from the edge make more than a half turn together: the other diagonal then has the larger smallest angle)
                    const Eigen::Vector3d ac = P[a] - P[c], bc = P[b] - P[c], ad = P[a] - P[d], bd = P[b] - P[d];
                    if (ac.dot(bc) * ad.cross(bd).norm() + ad.dot(bd) * ac.cross(bc).norm() >= -1e-9 * ac.norm() * bc.norm() * ad.norm() * bd.norm() ||
                        !forward(a, d, c) || !forward(d, b, c)) {
                        continue;
                    }
                    half.erase(flatEdge(a, b));
                    half.erase(flatEdge(b, a));
                    tris[t] = FlatTri{{a, d, c}};
                    tris[s] = FlatTri{{d, b, c}};
                    link(t);
                    link(s);
                    any = true;
                    break;
                }
            }
            if (!any) {
                break;
            }
        }
    };
    // how large a triangle may be at a place: as fine as the outline where that is near, coarser by the distance from it; no point is put closer than half of that to another
    std::vector<std::pair<Eigen::Vector3d, double>> rim;
    std::vector<uint32_t> own;
    for (const auto& kv : outline) {
        rim.push_back({P[kv.first], spacing[kv.first]});
        own.push_back(kv.first);
    }
    const auto sizeAt = [&](const Eigen::Vector3d& x) {
        double h = -1;
        for (const auto& r : rim) {
            const double here = r.second + (x - r.first).norm();
            h = h < 0 ? here : std::min(h, here);
        }
        return h;
    };
    const auto crowded = [&](const Eigen::Vector3d& x, double size) {
        for (uint32_t v : own) {
            if ((x - P[v]).squaredNorm() < 0.25 * size * size) {
                return true;
            }
        }
        return false;
    };
    const auto thinness = [&](uint32_t t) {
        const Eigen::Vector3d a = P[tris[t][0]], b = P[tris[t][1]], c = P[tris[t][2]];
        const double longest = std::max({(b - a).squaredNorm(), (c - b).squaredNorm(), (a - c).squaredNorm()});
        const double twice = (b - a).cross(c - a).norm();
        return twice > 0 ? longest / twice : 1e30;
    };
    const Eigen::Vector3d axis1 = plane.n.unitOrthogonal(), axis2 = plane.n.cross(axis1);
    const auto flatPoint = [&](uint32_t v) { return Eigen::Vector2d(P[v].dot(axis1), P[v].dot(axis2)); };
    // a point inside one triangle: three of it in its place
    const auto into = [&](uint32_t t, uint32_t m) {
        const FlatTri was = tris[t];
        tris[t] = FlatTri{{was[0], was[1], m}};
        tris.push_back(FlatTri{{was[1], was[2], m}});
        tris.push_back(FlatTri{{was[2], was[0], m}});
        link(t);
        link(uint32_t(tris.size() - 2));
        link(uint32_t(tris.size() - 1));
    };
    const auto encroaches = [&](const Eigen::Vector3d& x) {
        for (const auto& kv : outline) {
            const Eigen::Vector3d u = x - P[kv.first], v = x - P[kv.second];
            if (u.dot(v) < -0.866 * u.norm() * v.norm()) {
                return true;
            }
        }
        return false;
    };
    // (tiny triangles cost the graphics card as well as long thin ones: at most one point for each point of the outline)
    const size_t limit = P.size() + outline.size();
    for (int round = 0; round < 24; ++round) {
        turn();
        std::vector<std::pair<double, uint32_t>> wanted;
        for (uint32_t t = 0; t < tris.size(); ++t) {
            const double thin = thinness(t);
            if (thin > 10) {
                wanted.push_back({-thin, t});          // (thinnest first, the same order every time)
            }
        }
        if (wanted.empty() || P.size() >= limit) {
            break;
        }
        std::sort(wanted.begin(), wanted.end());
        bool added = false;
        std::vector<char> touched(tris.size(), 0);
        for (const auto& w : wanted) {
            const uint32_t t = w.second;
            if (P.size() >= limit) {
                break;
            }
            if (touched[t]) {
                continue;
            }
            // the middle of the circle round the triangle; where that lies outside the face or close to a point, the middle of the longest side that is not on the outline
            const Eigen::Vector2d a = flatPoint(tris[t][0]), b = flatPoint(tris[t][1]) - a, c = flatPoint(tris[t][2]) - a;
            const double twice = 2 * (b.x() * c.y() - b.y() * c.x());
            if (twice > 0) {
                const Eigen::Vector2d middle = a + Eigen::Vector2d(c.y() * b.squaredNorm() - b.y() * c.squaredNorm(), b.x() * c.squaredNorm() - c.x() * b.squaredNorm()) / twice;
                const Eigen::Vector3d point = axis1 * middle.x() + axis2 * middle.y() + plane.n * plane.d;
                const double size = sizeAt(point);
                bool placed = false;
                if (!crowded(point, size) && !encroaches(point)) {
                    // the triangle the point lies in is walked to from this one, across the side the point lies beyond (a search of all of them takes seconds on a large face); the outline ends the walk
                    uint32_t s = t;
                    for (size_t step = 0; step < tris.size() && !placed; ++step) {
                        int beyond = -1;
                        for (int e = 0; e < 3 && beyond < 0; ++e) {
                            const Eigen::Vector2d p = flatPoint(tris[s][e]), side = flatPoint(tris[s][(e + 1) % 3]) - p, to = middle - p;
                            if (side.x() * to.y() - side.y() * to.x() <= 1e-6 * side.squaredNorm()) {
                                beyond = e;
                            }
                        }
                        if (beyond < 0) {
                            if (s < touched.size() && !touched[s]) {
                                const uint32_t m = uint32_t(P.size());
                                P.push_back(point);
                                own.push_back(m);
                                spacing[m] = size;
                                touched[s] = 1;
                                into(s, m);
                                placed = added = true;
                            }
                            break;
                        }
                        const auto next = half.find(flatEdge(tris[s][(beyond + 1) % 3], tris[s][beyond]));
                        if (next == half.end() || next->second == s) {
                            break;
                        }
                        s = next->second;
                    }
                }
                if (placed) {
                    continue;
                }
            }
            int longest = -1;
            double length = 0;
            for (int e = 0; e < 3; ++e) {
                const uint32_t p = tris[t][e], q = tris[t][(e + 1) % 3];
                if (half.count(flatEdge(q, p)) && (P[p] - P[q]).norm() > length) {
                    length = (P[p] - P[q]).norm();
                    longest = e;
                }
            }
            if (longest < 0) {
                continue;
            }
            const uint32_t a2 = tris[t][longest], b2 = tris[t][(longest + 1) % 3], s = half.at(flatEdge(b2, a2));
            if (s == t || s >= touched.size() || touched[s]) {
                continue;
            }
            Eigen::Vector3d point = 0.5 * (P[a2] + P[b2]);
            point -= (plane.n.dot(point) - plane.d) * plane.n;
            const double size = sizeAt(point);
            if (crowded(point, size) || encroaches(point)) {
                continue;
            }
            const uint32_t c2 = third(t, a2, b2), d2 = third(s, a2, b2), m = uint32_t(P.size());
            P.push_back(point);
            own.push_back(m);
            spacing[m] = size;
            half.erase(flatEdge(a2, b2));
            half.erase(flatEdge(b2, a2));
            touched[t] = touched[s] = 1;
            tris[t] = FlatTri{{a2, m, c2}};
            tris[s] = FlatTri{{b2, m, d2}};
            tris.push_back(FlatTri{{m, b2, c2}});
            tris.push_back(FlatTri{{m, a2, d2}});
            link(t);
            link(s);
            link(uint32_t(tris.size() - 2));
            link(uint32_t(tris.size() - 1));
            added = true;
        }
        if (!added) {
            break;
        }
    }
    turn();
}

void clipShortest(manifold::PolygonsIdx& polys, std::vector<FlatTri>& made)
{
    const auto cross = [](const manifold::vec2& a, const manifold::vec2& b, const manifold::vec2& p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); };
    const auto length = [](const manifold::vec2& a, const manifold::vec2& b) { return std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)); };
    for (auto& loop : polys) {
        const size_t n = loop.size();
        if (n <= 3) {
            continue;
        }
        std::vector<size_t> prev(n), next(n);
        std::vector<char> gone(n, 0);
        std::vector<double> keyed(n, -1);
        std::map<std::pair<double, size_t>, char> todo;          // (the corner with the shortest new side first)
        for (size_t i = 0; i < n; ++i) {
            prev[i] = (i + n - 1) % n;
            next[i] = (i + 1) % n;
        }
        const auto offer = [&](size_t i) {
            if (keyed[i] >= 0) {
                todo.erase({keyed[i], i});
                keyed[i] = -1;
            }
            const manifold::vec2 a = loop[prev[i]].pos, b = loop[i].pos, c = loop[next[i]].pos;
            if (cross(a, b, c) > 1e-4 * length(a, b) * length(b, c)) {          // (the face is on the left of its outline)
                keyed[i] = length(a, c);
                todo[{keyed[i], i}] = 1;
            }
        };
        for (size_t i = 0; i < n; ++i) {
            offer(i);
        }
        size_t left = n;
        while (left > 3 && !todo.empty()) {
            const size_t i = todo.begin()->first.second;
            todo.erase(todo.begin());
            keyed[i] = -1;
            const size_t h = prev[i], j = next[i];
            const manifold::vec2 a = loop[h].pos, b = loop[i].pos, c = loop[j].pos;
            const double x0 = std::min({a.x, b.x, c.x}), x1 = std::max({a.x, b.x, c.x}), y0 = std::min({a.y, b.y, c.y}), y1 = std::max({a.y, b.y, c.y});
            bool free = true;
            for (const auto& other : polys) {
                for (size_t k = 0; k < other.size() && free; ++k) {
                    const manifold::vec2 p = other[k].pos;
                    if (p.x < x0 || p.x > x1 || p.y < y0 || p.y > y1) {
                        continue;
                    }
                    const int v = other[k].idx;
                    if (v == loop[h].idx || v == loop[i].idx || v == loop[j].idx || (&other == &loop && gone[k])) {
                        continue;
                    }
                    free = !(cross(a, b, p) >= 0 && cross(b, c, p) >= 0 && cross(c, a, p) >= 0);
                }
            }
            if (!free) {
                continue;          // (offered again when a neighbour of it changes)
            }
            made.push_back(FlatTri{{uint32_t(loop[h].idx), uint32_t(loop[i].idx), uint32_t(loop[j].idx)}});
            gone[i] = 1;
            --left;
            next[h] = j;
            prev[j] = h;
            offer(h);
            offer(j);
        }
        manifold::SimplePolygonIdx kept;
        for (size_t k = 0; k < n; ++k) {
            if (!gone[k]) {
                kept.push_back(loop[k]);
            }
        }
        loop.swap(kept);
    }
}

void flattenFaces(Mesh& mesh, Evaluator* es, const Region<3>& r, const BRepSettings& settings)
{
    if (mesh.branes.size() < 2) {
        return;
    }
    const auto started = std::chrono::steady_clock::now();
    const double cell = settings.min_feature;
    const double extent = std::max({r.upper[0] - r.lower[0], r.upper[1] - r.lower[1], r.upper[2] - r.lower[2]});
    const double tol = std::max(2e-3 * cell, 2e-6 * extent);

    std::vector<Eigen::Vector3d> P;
    P.reserve(mesh.verts.size());
    for (const auto& v : mesh.verts) {
        P.push_back(v.template cast<double>());
    }
    std::vector<FlatTri> T;
    T.reserve(mesh.branes.size());
    for (const auto& t : mesh.branes) {
        T.push_back(FlatTri{{uint32_t(t[0]), uint32_t(t[1]), uint32_t(t[2])}});
    }

    // the direction of each triangle; a sliver has none
    std::vector<Eigen::Vector3d> N;
    std::vector<char> sliver;
    const auto directions = [&]() {
        N.assign(T.size(), Eigen::Vector3d::Zero());
        sliver.assign(T.size(), 1);
        for (size_t i = 0; i < T.size(); ++i) {
            const Eigen::Vector3d a = P[T[i][0]], b = P[T[i][1]], c = P[T[i][2]];
            const Eigen::Vector3d n = (b - a).cross(c - a);
            const double longest = std::max({(b - a).squaredNorm(), (c - a).squaredNorm(), (c - b).squaredNorm()});
            if (n.norm() > 1e-3 * longest) {
                N[i] = n.normalized();
                sliver[i] = 0;
            }
        }
    };
    std::unordered_map<uint64_t, uint32_t> half;
    const auto edges = [&]() {
        half.clear();
        half.reserve(T.size() * 3);
        for (size_t i = 0; i < T.size(); ++i) {
            for (int e = 0; e < 3; ++e) {
                half[flatEdge(T[i][e], T[i][(e + 1) % 3])] = uint32_t(i);
            }
        }
    };
    const auto beside = [&](size_t i, int e) -> int64_t {
        const auto it = half.find(flatEdge(T[i][(e + 1) % 3], T[i][e]));
        return it == half.end() ? -1 : int64_t(it->second);
    };

    {
        std::vector<char> used(P.size(), 0);
        for (const auto& t : T) {
            used[t[0]] = used[t[1]] = used[t[2]] = 1;
        }
        std::vector<uint32_t> same(P.size());
        std::iota(same.begin(), same.end(), 0u);
        std::unordered_map<uint64_t, std::vector<uint32_t>> grid;
        const double step = 2 * tol;
        const auto key = [](int64_t x, int64_t y, int64_t z) {
            return (uint64_t(x) * 73856093u) ^ (uint64_t(y) * 19349663u) ^ (uint64_t(z) * 83492791u);
        };
        for (uint32_t i = 0; i < P.size(); ++i) {
            if (!used[i]) {
                continue;
            }
            const int64_t cx = int64_t(std::floor(P[i].x() / step));
            const int64_t cy = int64_t(std::floor(P[i].y() / step));
            const int64_t cz = int64_t(std::floor(P[i].z() / step));
            bool found = false;
            for (int dx = -1; dx <= 1 && !found; ++dx) {
                for (int dy = -1; dy <= 1 && !found; ++dy) {
                    for (int dz = -1; dz <= 1 && !found; ++dz) {
                        const auto it = grid.find(key(cx + dx, cy + dy, cz + dz));
                        if (it == grid.end()) {
                            continue;
                        }
                        for (uint32_t j : it->second) {
                            if ((P[j] - P[i]).norm() < tol) {
                                same[i] = j;
                                found = true;
                                break;
                            }
                        }
                    }
                }
            }
            if (!found) {
                grid[key(cx, cy, cz)].push_back(i);
            }
        }
        // (`turned`: the same three points in the same turn are one key; a triangle and one with the other turn enclose nothing)
        std::map<FlatTri, int> count;
        for (auto& t : T) {
            t = FlatTri{{same[t[0]], same[t[1]], same[t[2]]}};
            if (t[0] != t[1] && t[1] != t[2] && t[2] != t[0]) {
                ++count[turned(t)];
            }
        }
        std::map<FlatTri, int> cancel;
        for (const auto& kv : count) {
            const auto back = count.find(turned(FlatTri{{kv.first[0], kv.first[2], kv.first[1]}}));
            if (back != count.end()) {
                cancel[kv.first] = std::min(kv.second, back->second);
            }
        }
        size_t at = 0;
        for (size_t i = 0; i < T.size(); ++i) {
            const FlatTri t = T[i];
            if (t[0] == t[1] || t[1] == t[2] || t[2] == t[0]) {
                continue;
            }
            const auto c = cancel.find(turned(t));
            if (c != cancel.end() && c->second > 0) {
                --c->second;
                continue;
            }
            T[at++] = t;
        }
        T.resize(at);
    }
    directions();
    edges();

    for (int round = 0; round < 30; ++round) {
        std::vector<char> gone(T.size(), 0);
        std::vector<FlatTri> add;
        for (size_t i = 0; i < T.size(); ++i) {
            if (gone[i] || !sliver[i]) {
                continue;
            }
            int k = 0;
            for (int e = 1; e < 3; ++e) {
                if ((P[T[i][(e + 1) % 3]] - P[T[i][e]]).squaredNorm() > (P[T[i][(k + 1) % 3]] - P[T[i][k]]).squaredNorm()) {
                    k = e;
                }
            }
            const uint32_t a = T[i][k], b = T[i][(k + 1) % 3], m = T[i][(k + 2) % 3];
            const int64_t n = beside(i, k);
            if (n < 0 || size_t(n) == i || gone[n] || sliver[n]) {
                continue;
            }
            uint32_t w = UINT32_MAX;
            for (int c = 0; c < 3; ++c) {
                if (T[n][c] != a && T[n][c] != b) {
                    w = T[n][c];
                }
            }
            if (w == UINT32_MAX || w == m) {
                continue;
            }
            add.push_back(FlatTri{{b, m, w}});
            add.push_back(FlatTri{{m, a, w}});
            gone[i] = gone[n] = 1;
        }
        if (add.empty()) {
            break;
        }
        size_t at = 0;
        for (size_t i = 0; i < T.size(); ++i) {
            if (!gone[i]) {
                T[at++] = T[i];
            }
        }
        T.resize(at);
        T.insert(T.end(), add.begin(), add.end());
        directions();
        edges();
    }

    std::vector<size_t> asked;
    std::vector<char> flat, known;          // (known: the field has answered for the triangle as it is now)
    std::vector<FlatPlane> plane;
    double asking = 0, evening = 0;          // (milliseconds, for the log)
    size_t askedAll = 0, askRounds = 0;
    const auto askField = [&]() {
        const auto from = std::chrono::steady_clock::now();
        asked.clear();
        known.resize(T.size(), 0);
        flat.resize(T.size(), 0);
        plane.resize(T.size());
        for (size_t i = 0; i < T.size(); ++i) {
            if (sliver[i] || known[i]) {
                continue;
            }
            for (int e = 0; e < 3; ++e) {
                const int64_t j = beside(i, e);
                if (j >= 0 && (sliver[j] || std::abs(N[i].dot(N[j])) > 1 - 5e-7)) {
                    asked.push_back(i);
                    break;
                }
            }
        }
        if (asked.empty()) {
            return !settings.cancel.load();
        }
        askedAll += asked.size();
        ++askRounds;
        for (size_t i : asked) {
            known[i] = 1;
        }
        const size_t per = LIBFIVE_EVAL_ARRAY_SIZE / 4;
        std::atomic<size_t> next{0};
        const auto ask = [&](unsigned w) {
            Evaluator& e = es[w];
            for (size_t first = next.fetch_add(per); first < asked.size(); first = next.fetch_add(per)) {
                const size_t n = std::min(per, asked.size() - first);
                for (size_t k = 0; k < n; ++k) {
                    const FlatTri& t = T[asked[first + k]];
                    // just off the surface, along the triangle's own direction: exactly on a flat face a field like a box's
                    // has two sides of a min with the same value, and the slope there is whichever side is taken (often none)
                    const Eigen::Vector3d off = N[asked[first + k]] * (0.5 * tol);
                    const Eigen::Vector3d g = (P[t[0]] + P[t[1]] + P[t[2]]) / 3.0;
                    e.set((g + off).cast<float>(), 4 * k);
                    for (int c = 0; c < 3; ++c) {
                        e.set((0.5 * (g + P[t[c]]) + off).cast<float>(), 4 * k + 1 + c);
                    }
                }
                const auto got = e.derivs(4 * n);
                for (size_t k = 0; k < n; ++k) {
                    const size_t i = asked[first + k];
                    Eigen::Vector3d n0 = Eigen::Vector3d::Zero();
                    bool same = true;
                    for (int s = 0; s < 4 && same; ++s) {
                        const size_t col = 4 * k + s;
                        const Eigen::Vector3d slope(got(0, col), got(1, col), got(2, col));
                        const double len = slope.norm();
                        const double f = got(3, col);
                        if (!(len > 1e-9) || !(std::abs(f) <= tol * len)) {
                            same = false;
                        } else if (s == 0) {
                            n0 = slope / len;
                        } else if ((slope / len - n0).norm() > 1e-4) {
                            same = false;
                        }
                    }
                    if (!same || !(std::abs(N[i].dot(n0)) > 1 - 1e-3)) {
                        continue;
                    }
                    // (the slope points out of the body and is kept so: a triangle folded back onto its face has that direction too, not its own)
                    const double d = (n0.dot(P[T[i][0]]) + n0.dot(P[T[i][1]]) + n0.dot(P[T[i][2]])) / 3.0;
                    bool on = true;
                    for (int c = 0; c < 3; ++c) {
                        on = on && std::abs(n0.dot(P[T[i][c]]) - d) <= tol;
                    }
                    if (on) {
                        flat[i] = 1;
                        plane[i].n = n0;
                        plane[i].d = d;
                    }
                }
            }
        };
        const unsigned workers = asked.size() < 2 * per ? 1u : std::max(1u, unsigned(settings.workers));
        std::vector<std::thread> threads;
        for (unsigned w = 1; w < workers; ++w) {
            threads.emplace_back(ask, w);
        }
        ask(0);
        for (auto& t : threads) {
            t.join();
        }
        asking += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
        return !settings.cancel.load();
    };
    // (a triangle that a cut has made into another one: what was said of it is gone)
    const auto changed = [&](size_t i) { known[i] = 0; flat[i] = 0; };

    const auto onSurface = [&](const Eigen::Vector3d& x) {
        es[0].set(x.cast<float>(), 0);
        const auto got = es[0].derivs(1);
        const double len = Eigen::Vector3d(got(0, 0), got(1, 0), got(2, 0)).norm();
        return std::abs(got(3, 0)) <= tol * std::max(len, 1.0);
    };
    const auto cutEdges = [&]() {
        std::vector<FlatPlane> kinds;
        std::vector<int> kind(T.size(), -1);
        for (size_t i = 0; i < T.size(); ++i) {
            if (!flat[i]) {
                continue;
            }
            for (size_t k = 0; k < kinds.size() && kind[i] < 0; ++k) {
                if (kinds[k].n.dot(plane[i].n) > 1 - 1e-3 && std::abs(kinds[k].d - plane[i].d) <= tol) {
                    kind[i] = int(k);
                }
            }
            if (kind[i] < 0) {
                kind[i] = int(kinds.size());
                kinds.push_back(plane[i]);
            }
        }
        const auto lies = [&](uint32_t v, int k) { return std::abs(kinds[k].n.dot(P[v]) - kinds[k].d) <= tol; };
        std::vector<std::vector<int>> on(P.size());          // the faces each point lies on
        const auto put = [&](uint32_t v, int k) {
            if (std::find(on[v].begin(), on[v].end(), k) == on[v].end() && lies(v, k)) {
                on[v].push_back(k);
            }
        };
        for (size_t i = 0; i < T.size(); ++i) {
            for (int c = 0; c < 3 && kind[i] >= 0; ++c) {
                put(T[i][c], kind[i]);
            }
        }
        // (a point beside a sharp edge may have no flat triangle of its own: it takes the faces of its neighbours that it lies on)
        const auto first = on;
        for (const auto& t : T) {
            for (int e = 0; e < 3; ++e) {
                for (int k : first[t[e]]) {
                    put(t[(e + 1) % 3], k);
                    put(t[(e + 2) % 3], k);
                }
            }
        }
        const auto shared = [&](uint32_t a, uint32_t b) {
            for (int k : on[a]) {
                if (std::find(on[b].begin(), on[b].end(), k) != on[b].end()) {
                    return k;
                }
            }
            return -1;
        };
        const size_t count = T.size();
        std::vector<char> touched(count, 0);
        bool any = false;
        for (size_t i = 0; i < count; ++i) {
            for (int e = 0; e < 3 && !flat[i] && !touched[i]; ++e) {
                const uint32_t u = T[i][e], v = T[i][(e + 1) % 3], x = T[i][(e + 2) % 3];
                const int64_t j = beside(i, e);
                if (j < 0 || size_t(j) >= count || size_t(j) == i || touched[j] || shared(u, v) >= 0) {
                    continue;
                }
                uint32_t y = UINT32_MAX;
                for (int c = 0; c < 3; ++c) {
                    if (T[j][c] != u && T[j][c] != v) {
                        y = T[j][c];
                    }
                }
                const std::vector<int> fromU = on[u], fromV = on[v];
                uint32_t m = UINT32_MAX;
                for (int a : fromU) {
                    for (int b : fromV) {
                        if (y == UINT32_MAX || m != UINT32_MAX || lies(v, a) || lies(u, b)) {
                            continue;
                        }
                        const Eigen::Vector3d na = kinds[a].n, nb = kinds[b].n;
                        const double c = na.dot(nb);
                        if (std::abs(c) > 1 - 1e-6) {
                            continue;
                        }
                        const Eigen::Vector3d middle = 0.5 * (P[u] + P[v]);
                        const double ra = kinds[a].d - na.dot(middle), rb = kinds[b].d - nb.dot(middle);
                        const Eigen::Vector3d point = middle + na * ((ra - c * rb) / (1 - c * c)) + nb * ((rb - c * ra) / (1 - c * c));
                        if ((point - middle).norm() <= (P[v] - P[u]).norm() && (point - P[u]).norm() > tol && (point - P[v]).norm() > tol && onSurface(point)) {
                            m = uint32_t(P.size());
                            P.push_back(point);
                            on.push_back({a, b});
                        }
                    }
                }
                if (m == UINT32_MAX) {
                    continue;
                }
                T[i] = FlatTri{{u, m, x}};
                T[j] = FlatTri{{v, m, y}};
                T.push_back(FlatTri{{m, v, x}});
                T.push_back(FlatTri{{m, u, y}});
                touched[i] = touched[j] = 1;
                changed(i);
                changed(size_t(j));
                any = true;
            }
        }
        for (size_t i = 0; i < count; ++i) {
            if (flat[i] || touched[i]) {
                continue;
            }
            const uint32_t u = T[i][0], v = T[i][1], w = T[i][2];
            const int a = shared(u, v), b = shared(v, w), c = shared(w, u);
            if (a < 0 || b < 0 || c < 0 || a == b || b == c || c == a || lies(w, a) || lies(u, b) || lies(v, c)) {
                continue;
            }
            Eigen::Matrix3d normals;
            normals.row(0) = kinds[a].n;
            normals.row(1) = kinds[b].n;
            normals.row(2) = kinds[c].n;
            if (std::abs(normals.determinant()) < 1e-3) {
                continue;
            }
            const Eigen::Vector3d point = normals.inverse() * Eigen::Vector3d(kinds[a].d, kinds[b].d, kinds[c].d);
            const double longest = std::max({(P[v] - P[u]).norm(), (P[w] - P[v]).norm(), (P[u] - P[w]).norm()});
            if ((point - (P[u] + P[v] + P[w]) / 3.0).norm() > longest || (point - P[u]).norm() <= tol || (point - P[v]).norm() <= tol || (point - P[w]).norm() <= tol || !onSurface(point)) {
                continue;
            }
            const uint32_t m = uint32_t(P.size());
            P.push_back(point);
            T[i] = FlatTri{{u, v, m}};
            T.push_back(FlatTri{{v, w, m}});
            T.push_back(FlatTri{{w, u, m}});
            changed(i);
            any = true;
        }
        return any;
    };
    for (int round = 0;; ++round) {
        if (!askField()) {
            return;
        }
        if (round == 6 || !cutEdges()) {
            break;
        }
        directions();
        edges();
    }

    // 3. faces
    std::vector<int> face(T.size(), -1);
    std::vector<FlatPlane> faces;
    std::vector<std::vector<size_t>> members;
    for (size_t seed = 0; seed < T.size(); ++seed) {
        if (!flat[seed] || sliver[seed] || face[seed] >= 0) {
            continue;
        }
        const int f = int(faces.size());
        const FlatPlane p = plane[seed];
        faces.push_back(p);
        members.push_back({seed});
        face[seed] = f;
        for (size_t at = 0; at < members[f].size(); ++at) {
            const size_t i = members[f][at];
            for (int e = 0; e < 3; ++e) {
                const int64_t j = beside(i, e);
                if (j < 0 || face[j] >= 0) {
                    continue;
                }
                bool on = sliver[j] || (flat[j] ? plane[j].n : N[j]).dot(p.n) > 1 - 1e-3;
                for (int c = 0; c < 3 && on; ++c) {
                    on = std::abs(p.n.dot(P[T[j][c]]) - p.d) <= tol;
                }
                if (on) {
                    face[j] = f;
                    members[f].push_back(size_t(j));
                }
            }
        }
    }

    {
        std::vector<int> whole(faces.size());
        for (size_t f = 0; f < whole.size(); ++f) {
            whole[f] = int(f);
        }
        const auto root = [&](int f) {
            while (whole[f] != f) {
                f = whole[f] = whole[whole[f]];
            }
            return f;
        };
        std::vector<std::vector<int>> at(P.size());          // the patches that use each point
        for (size_t i = 0; i < T.size(); ++i) {
            if (face[i] < 0) {
                continue;
            }
            for (int c = 0; c < 3; ++c) {
                auto& here = at[T[i][c]];
                if (std::find(here.begin(), here.end(), face[i]) == here.end()) {
                    here.push_back(face[i]);
                }
            }
        }
        for (const auto& here : at) {
            for (size_t a = 0; a < here.size(); ++a) {
                for (size_t b = a + 1; b < here.size(); ++b) {
                    const FlatPlane &x = faces[here[a]], &y = faces[here[b]];
                    if (x.n.dot(y.n) > 1 - 1e-3 && std::abs(x.d - y.d) <= tol) {
                        whole[root(here[b])] = root(here[a]);
                    }
                }
            }
        }
        std::vector<int> number(faces.size(), -1);
        std::vector<FlatPlane> planes;
        std::vector<std::vector<size_t>> joined;
        for (size_t f = 0; f < faces.size(); ++f) {
            const int r = root(int(f));
            if (number[r] < 0) {
                number[r] = int(planes.size());
                planes.push_back(faces[r]);
                joined.emplace_back();
            }
            for (size_t i : members[f]) {
                face[i] = number[r];
                joined[number[r]].push_back(i);
            }
        }
        faces.swap(planes);
        members.swap(joined);
    }

    // 4. and 5.: outlines, dropped points, new triangles; a face that cannot take it stays, and the others are done again without it
    std::vector<char> failed(faces.size(), 0);
    std::vector<std::vector<FlatTri>> made(faces.size());

    if (settings.painted && !faces.empty()) {
        std::atomic<size_t> next{0};
        const auto look = [&](unsigned worker) {
            std::vector<uint32_t> points;
            std::vector<float> xyz, out;
            for (size_t f; (f = next.fetch_add(1)) < faces.size(); ) {
                points.clear();
                for (size_t i : members[f]) {
                    points.insert(points.end(), T[i].begin(), T[i].end());
                }
                std::sort(points.begin(), points.end());
                points.erase(std::unique(points.begin(), points.end()), points.end());
                float first = 0;
                for (size_t at = 0; at < points.size() && !failed[f]; at += 256) {
                    const size_t n = std::min<size_t>(256, points.size() - at);
                    xyz.clear();
                    for (size_t k = 0; k < n; ++k) {
                        for (int c = 0; c < 3; ++c) {
                            xyz.push_back(float(P[points[at + k]][c]));
                        }
                    }
                    out.assign(n, 0.0f);
                    settings.painted(worker, xyz.data(), n, out.data());
                    if (at == 0) {
                        first = out[0];
                    }
                    for (float v : out) {
                        if (std::isfinite(v) != std::isfinite(first) || (std::isfinite(v) && std::abs(v - first) > 1e-6f * std::max(1.0f, std::abs(first)))) {
                            failed[f] = 1;
                        }
                    }
                }
            }
        };
        std::vector<std::thread> lookers;
        const unsigned count = std::max(1u, std::min(settings.workers, std::max(1u, std::thread::hardware_concurrency())));
        for (unsigned w = 1; w < count; ++w) {
            lookers.emplace_back(look, w);
        }
        look(0);
        for (auto& t : lookers) {
            t.join();
        }
    }

    for (int round = 0; round < 6; ++round) {
        bool again = false;
        std::vector<std::map<uint32_t, uint32_t>> ahead(faces.size()), back(faces.size());
        std::map<uint32_t, uint32_t> twin;
        std::vector<uint32_t> pinched;
        for (size_t f = 0; f < faces.size(); ++f) {
            made[f].clear();
            if (failed[f]) {
                continue;
            }
            std::unordered_map<uint64_t, int> walked;
            for (size_t i : members[f]) {
                for (int e = 0; e < 3; ++e) {
                    ++walked[flatEdge(T[i][e], T[i][(e + 1) % 3])];
                }
            }
            std::map<uint32_t, std::vector<uint32_t>> to, from;
            for (const auto& kv : walked) {
                const uint32_t a = uint32_t(kv.first >> 32), b = uint32_t(kv.first);
                const auto other = walked.find(flatEdge(b, a));
                const int left = kv.second - (other == walked.end() ? 0 : other->second);
                if (left <= 0) {
                    continue;
                }
                if (left > 1) {
                    failed[f] = 1;          // (one edge of the outline walked twice)
                }
                to[a].push_back(b);
                from[b].push_back(a);
            }
            for (const auto& kv : to) {
                if (from[kv.first].size() != kv.second.size()) {
                    failed[f] = 1;
                }
            }
            for (const auto& kv : from) {
                if (to[kv.first].size() != kv.second.size()) {
                    failed[f] = 1;
                }
            }
            if (failed[f]) {
                continue;
            }
            // the point after each edge of the outline; where several edges leave a point, the one that keeps to the same side of the outline: the first clockwise from the way back
            const Eigen::Vector3d e1 = faces[f].n.unitOrthogonal(), e2 = faces[f].n.cross(e1);
            std::map<uint64_t, uint32_t> succ;
            for (const auto& kv : from) {
                const uint32_t v = kv.first;
                const std::vector<uint32_t>& leaving = to[v];
                for (uint32_t u : kv.second) {
                    uint32_t best = leaving[0];
                    if (leaving.size() > 1) {
                        const Eigen::Vector3d way = P[u] - P[v];
                        const double start = std::atan2(way.dot(e2), way.dot(e1));
                        double least = 100;
                        for (uint32_t w : leaving) {
                            const Eigen::Vector3d d = P[w] - P[v];
                            double turned_by = start - std::atan2(d.dot(e2), d.dot(e1));
                            while (turned_by <= 1e-9) {
                                turned_by += 2 * 3.14159265358979323846;
                            }
                            if (turned_by < least) {
                                least = turned_by;
                                best = w;
                            }
                        }
                    }
                    succ[flatEdge(u, v)] = best;
                }
            }
            std::map<uint64_t, char> visited;
            std::map<uint32_t, char> used;
            for (const auto& kv : succ) {
                uint32_t u = uint32_t(kv.first >> 32), v = uint32_t(kv.first);
                std::vector<uint32_t> loop;
                while (!visited[flatEdge(u, v)] && succ.count(flatEdge(u, v))) {
                    visited[flatEdge(u, v)] = 1;
                    loop.push_back(v);
                    const uint32_t w = succ.at(flatEdge(u, v));
                    u = v;
                    v = w;
                }
                for (auto& p : loop) {
                    if (used[p]) {
                        const uint32_t copy = uint32_t(P.size());
                        const Eigen::Vector3d here = P[p];
                        P.push_back(here);
                        twin[copy] = p;
                        pinched.push_back(p);
                        pinched.push_back(copy);
                        p = copy;
                    } else {
                        used[p] = 1;
                    }
                }
                for (size_t k = 0; k < loop.size(); ++k) {
                    ahead[f][loop[k]] = loop[(k + 1) % loop.size()];
                    back[f][loop[(k + 1) % loop.size()]] = loop[k];
                }
            }
        }

        // the faces at each point, and whether anything else uses it
        std::vector<std::array<int, 2>> at(P.size(), std::array<int, 2>{{-1, -1}});
        std::vector<char> other(P.size(), 0);
        for (uint32_t v : pinched) {
            other[v] = 1;          // (a point where an outline touches itself, and its twin, stay)
        }
        for (size_t i = 0; i < T.size(); ++i) {
            const int f = face[i];
            for (int c = 0; c < 3; ++c) {
                const uint32_t v = T[i][c];
                if (f < 0 || failed[f]) {
                    other[v] = 1;
                } else if (at[v][0] == -1 || at[v][0] == f) {
                    at[v][0] = f;
                } else if (at[v][1] == -1 || at[v][1] == f) {
                    at[v][1] = f;
                } else {
                    other[v] = 1;
                }
            }
        }
        for (uint32_t v = 0; v < P.size(); ++v) {
            const int f = at[v][0], g = at[v][1];
            if (other[v] || f < 0) {
                continue;
            }
            if (g < 0) {
                // (a point on a straight open side -- where the region cuts the body -- goes too)
                const auto fa = ahead[f].find(v), fb = back[f].find(v);
                if (fa == ahead[f].end() || fb == back[f].end()) {
                    continue;
                }
                const uint32_t pa = fb->second, na = fa->second;
                const Eigen::Vector3d side = P[na] - P[pa];
                if (half.count(flatEdge(v, pa)) || half.count(flatEdge(na, v)) || ahead[f][na] == pa || side.squaredNorm() <= 0 ||
                    (P[v] - P[pa]).cross(side).norm() > tol * side.norm() || (P[v] - P[pa]).dot(side) < 0 || (P[v] - P[na]).dot(side) > 0) {
                    continue;
                }
                ahead[f].erase(v);
                back[f].erase(v);
                ahead[f][pa] = na;
                back[f][na] = pa;
                continue;
            }
            const auto fa = ahead[f].find(v), fb = back[f].find(v), ga = ahead[g].find(v), gb = back[g].find(v);
            if (fa == ahead[f].end() || fb == back[f].end() || ga == ahead[g].end() || gb == back[g].end()) {
                continue;
            }
            const uint32_t pa = fb->second, na = fa->second;
            if (ga->second != pa || gb->second != na || ahead[f][na] == pa || ahead[g][pa] == na) {
                continue;
            }
            const Eigen::Vector3d line = P[na] - P[pa];
            const double len2 = line.squaredNorm();
            const double s = len2 > 0 ? std::max(0.0, std::min(1.0, (P[v] - P[pa]).dot(line) / len2)) : 0.0;
            if ((P[v] - P[pa] - s * line).norm() > tol) {
                continue;
            }
            ahead[f].erase(v);
            back[f].erase(v);
            ahead[f][pa] = na;
            back[f][na] = pa;
            ahead[g].erase(v);
            back[g].erase(v);
            ahead[g][na] = pa;
            back[g][pa] = na;
        }

        for (size_t f = 0; f < faces.size(); ++f) {
            if (failed[f]) {
                continue;
            }
            const Eigen::Vector3d n = faces[f].n;
            const Eigen::Vector3d u = n.unitOrthogonal(), w = n.cross(u);
            manifold::PolygonsIdx polys;
            std::map<uint32_t, char> seen;
            double perimeter = 0;
            for (const auto& kv : ahead[f]) {
                if (seen[kv.first]) {
                    continue;
                }
                manifold::SimplePolygonIdx poly;
                for (uint32_t v = kv.first; !seen[v]; v = ahead[f][v]) {
                    seen[v] = 1;
                    poly.push_back({manifold::vec2(P[v].dot(u), P[v].dot(w)), int(v)});
                    perimeter += (P[ahead[f][v]] - P[v]).norm();
                }
                if (poly.size() >= 3) {
                    polys.push_back(std::move(poly));
                }
            }
            double before = 0, after = 0;
            for (size_t i : members[f]) {
                before += 0.5 * (P[T[i][1]] - P[T[i][0]]).cross(P[T[i][2]] - P[T[i][0]]).dot(n);
            }
            // the corners with the shortest new side first, then what is left of the face
            clipShortest(polys, made[f]);
            try {
                for (const auto& tri : manifold::TriangulateIdx(polys)) {
                    made[f].push_back(FlatTri{{uint32_t(tri.x), uint32_t(tri.y), uint32_t(tri.z)}});
                }
            } catch (const std::exception&) {
                made[f].clear();
            }
            for (const auto& t : made[f]) {
                after += 0.5 * (P[t[1]] - P[t[0]]).cross(P[t[2]] - P[t[0]]).dot(n);
            }
            if (made[f].empty() || !(std::abs(after - before) <= 1e-3 * std::abs(before) + tol * perimeter)) {
                if (std::getenv("FIELDES_TIMING")) {
                    std::fprintf(stderr, "[mesh] a face is given up: %zu loops, %zu outline points, %zu triangles made, area %.9g before %.9g after\n",
                                 polys.size(), ahead[f].size(), made[f].size(), before, after);
                }
                failed[f] = 1;
                made[f].clear();
                again = true;
            } else {
                const auto fromEven = std::chrono::steady_clock::now();
                evenFace(made[f], ahead[f], faces[f], P);
                evening += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - fromEven).count();
                // (each twin is its point again; a triangle that then has one point twice has no area and goes)
                for (auto& t : made[f]) {
                    for (int c = 0; c < 3; ++c) {
                        const auto it = twin.find(t[c]);
                        if (it != twin.end()) {
                            t[c] = it->second;
                        }
                    }
                }
                made[f].erase(std::remove_if(made[f].begin(), made[f].end(), [](const FlatTri& t) { return t[0] == t[1] || t[1] == t[2] || t[2] == t[0]; }), made[f].end());
            }
        }
        if (!again) {
            break;
        }
        if (round == 5) {
            return;          // (the mesh stays as it was)
        }
    }

    if (std::getenv("FIELDES_TIMING")) {
        std::fprintf(stderr, "[mesh] flat test: %zu triangles, %zu asked in %zu rounds (%.0f ms), %zu flat; %zu faces, %zu of them kept as they were; evening them %.0f ms\n", T.size(), askedAll, askRounds, asking,
                     size_t(std::count(flat.begin(), flat.end(), 1)), faces.size(), size_t(std::count(failed.begin(), failed.end(), 1)), evening);
    }

    // the new mesh; points that nothing uses any more are left out (the first one stays: it is the mesher's empty one)
    std::vector<FlatTri> out;
    out.reserve(T.size());
    for (size_t i = 0; i < T.size(); ++i) {
        if (face[i] < 0 || failed[face[i]]) {
            out.push_back(T[i]);
        }
    }
    size_t done = 0;
    for (size_t f = 0; f < faces.size(); ++f) {
        if (!failed[f]) {
            out.insert(out.end(), made[f].begin(), made[f].end());
            ++done;
        }
    }
    if (!done) {
        return;
    }
    std::vector<uint32_t> index(P.size(), UINT32_MAX);
    auto verts = mesh.verts;
    verts.clear();
    if (!mesh.verts.empty()) {
        index[0] = 0;
        verts.push_back(mesh.verts[0]);
    }
    auto branes = mesh.branes;
    const size_t before = branes.size();
    branes.clear();
    for (const auto& t : out) {
        for (int c = 0; c < 3; ++c) {
            if (index[t[c]] == UINT32_MAX) {
                index[t[c]] = uint32_t(verts.size());
                // (a point that evenFace put inside a face is not one of the mesher's)
                if (size_t(t[c]) < mesh.verts.size()) {
                    verts.push_back(mesh.verts[t[c]]);
                } else {
                    verts.push_back(P[t[c]].template cast<float>());
                }
            }
        }
        branes.push_back({index[t[0]], index[t[1]], index[t[2]]});
    }
    mesh.verts.swap(verts);
    mesh.branes.swap(branes);
    if (std::getenv("FIELDES_TIMING")) {
        std::fprintf(stderr, "[mesh] flat faces: %zu faces, %zu -> %zu triangles, %.0f ms\n", done, before, mesh.branes.size(),
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    }
}

}   // anonymous namespace
}   // namespace libfive
