/*
libfive: a CAD kernel for modeling with implicit functions

Copyright (C) 2017  Matt Keeter

This Source Code Form is subject to the terms of the Mozilla Public
License, v. 2.0. If a copy of the MPL was not distributed with this file,
You can obtain one at http://mozilla.org/MPL/2.0/.
*/
#include <algorithm>
#include <cmath>
#include <numeric>
#include <fstream>
#include <boost/algorithm/string/predicate.hpp>

#include <manifold/polygon.h>

#include <cstdlib>
#include <functional>
#include <iostream>

#include "libfive/eval/evaluator.hpp"
#include "libfive/eval/eval_array.hpp"

#include "libfive/render/brep/mesh.hpp"
#include "libfive/render/brep/contours.hpp"
#include "libfive/render/brep/dual.hpp"
#include "libfive/render/brep/region.hpp"
#include "libfive/render/brep/settings.hpp"

// Dual contouring
#include "libfive/render/brep/dc/dc_worker_pool.hpp"
#include "libfive/render/brep/dc/dc_mesher.hpp"

// Simplex meshing
#include "libfive/render/brep/simplex/simplex_worker_pool.hpp"
#include "libfive/render/brep/simplex/simplex_mesher.hpp"

// Hybrid meshing
#include "libfive/render/brep/hybrid/hybrid_worker_pool.hpp"
#include "libfive/render/brep/hybrid/hybrid_mesher.hpp"

#include "flat_faces.ipp"

namespace libfive {

std::unique_ptr<Mesh> Mesh::render(const Tree& t_, const Region<3>& r,
                                   const BRepSettings& settings)
{
    std::vector<Evaluator, Eigen::aligned_allocator<Evaluator>> es;
    es.reserve(settings.workers);
    const auto t = t_.optimized();
    for (unsigned i=0; i < settings.workers; ++i) {
        es.emplace_back(Evaluator(t));
    }

    return render(es.data(), r, settings);
}

std::unique_ptr<Mesh> Mesh::render(
        Evaluator* es,
        const Region<3>& r, const BRepSettings& settings)
{
    std::unique_ptr<Mesh> out;
    if (settings.alg == DUAL_CONTOURING)
    {
        if (settings.progress_handler) {
            // Pool::build, Dual::walk, t.reset
            settings.progress_handler->start({1, 1, 1});
        }
        auto t = DCWorkerPool<3>::build(es, r, settings);

        if (settings.cancel.load() || t.get() == nullptr) {
            if (settings.progress_handler) {
                settings.progress_handler->finish();
            }
            return nullptr;
        }

        // Perform marching squares
        out = Dual<3>::walk<DCMesher>(t, settings);

        // TODO: check for early return here again
        t.reset(settings);

        if (out) {
            flattenFaces(*out, es, r, settings);
        }
    }
    else if (settings.alg == ISO_SIMPLEX)
    {
        if (settings.progress_handler) {
            // Pool::build, Dual::walk, t->assignIndices, t.reset
            settings.progress_handler->start({1, 1, 1});
        }
        auto t = SimplexWorkerPool<3>::build(es, r, settings);

        if (settings.cancel.load() || t.get() == nullptr) {
            if (settings.progress_handler) {
                settings.progress_handler->finish();
            }
            return nullptr;
        }

        t->assignIndices(settings);

        out = Dual<3>::walk_<SimplexMesher>(t, settings,
                [&](PerThreadBRep<3>& brep, int i) {
                    return SimplexMesher(brep, &es[i]);
                });
        t.reset(settings);
    }
    else if (settings.alg == HYBRID)
    {
        if (settings.progress_handler) {
            // Pool::build, Dual::walk, t->assignIndices, t.reset
            settings.progress_handler->start({1, 1, 1});
        }
        auto t = HybridWorkerPool<3>::build(es, r, settings);

        if (settings.cancel.load() || t.get() == nullptr) {
            if (settings.progress_handler) {
                settings.progress_handler->finish();
            }
            return nullptr;
        }

        t->assignIndices(settings);

        out = Dual<3>::walk_<HybridMesher>(t, settings,
                [&](PerThreadBRep<3>& brep, int i) {
                    return HybridMesher(brep, &es[i]);
                });
        t.reset(settings);
    }

    if (settings.progress_handler) {
        settings.progress_handler->finish();
    }
    return out;
}

std::unique_ptr<Mesh> Mesh::renderFlat(
        const Tree& t, const std::map<Tree::Id, float>& vars,
        const Region<3>& r, const double* frame, BRepSettings& settings,
        std::vector<std::vector<Eigen::Vector3f>>* outlines)
{
    auto out = std::make_unique<Mesh>();
    if (outlines) {
        outlines->clear();
    }

    // The plane: a point and two unit vectors
    Eigen::Vector3d o(0, 0, 0), u(1, 0, 0), v(0, 1, 0);
    if (frame) {
        o = Eigen::Vector3d(frame[0], frame[1], frame[2]);
        u = Eigen::Vector3d(frame[3], frame[4], frame[5]);
        v = Eigen::Vector3d(frame[6], frame[7], frame[8]);
        if (!(u.norm() > 1e-9) || !(v.norm() > 1e-9) || !o.allFinite() ||
            !u.allFinite() || !v.allFinite()) {
            return out;
        }
        u.normalize();
        v -= u * u.dot(v);
        if (!(v.norm() > 1e-9)) {
            return out;
        }
        v.normalize();
    }
    const Eigen::Vector3d n = u.cross(v);

    // Where the plane is in the region: the extent of the corners in the
    // plane's own coordinates (s along u, t along v), and whether the plane is
    // between them at all
    double smin = 1e300, smax = -1e300, tmin = 1e300, tmax = -1e300;
    double wmin = 1e300, wmax = -1e300;
    for (int k = 0; k < 8; ++k) {
        const Eigen::Vector3d c(
            (k & 1) ? r.upper.x() : r.lower.x(),
            (k & 2) ? r.upper.y() : r.lower.y(),
            (k & 4) ? r.upper.z() : r.lower.z());
        const Eigen::Vector3d d = c - o;
        smin = std::min(smin, d.dot(u));
        smax = std::max(smax, d.dot(u));
        tmin = std::min(tmin, d.dot(v));
        tmax = std::max(tmax, d.dot(v));
        wmin = std::min(wmin, d.dot(n));
        wmax = std::max(wmax, d.dot(n));
    }
    if (!(wmin <= 0 && wmax >= 0)) {
        return out;
    }

    // The face is cut by a box a cell and a half inside the region, so that a
    // shape that reaches the region's edge still has a closed outline
    const double inset = 1.5 * settings.min_feature;
    double lo[3], hi[3];
    for (int a = 0; a < 3; ++a) {
        lo[a] = r.lower[a] + inset;
        hi[a] = r.upper[a] - inset;
        if (!(hi[a] > lo[a])) {
            return out;
        }
    }
    auto slab = [&](const Tree& axis, int a) {
        return Tree::binary(Opcode::OP_SUB,
            Tree::unary(Opcode::OP_ABS,
                Tree::binary(Opcode::OP_SUB, axis, Tree(0.5 * (lo[a] + hi[a])))),
            Tree(0.5 * (hi[a] - lo[a])));
    };
    const Tree box = Tree::binary(Opcode::OP_MAX, slab(Tree::X(), 0),
        Tree::binary(Opcode::OP_MAX, slab(Tree::Y(), 1), slab(Tree::Z(), 2)));
    Tree clipped = Tree::binary(Opcode::OP_MAX, t, box);

    // The field read in the plane: x, y, z are the point o + s u + t v
    auto place = [&](int a) {
        return Tree::binary(Opcode::OP_ADD,
            Tree::binary(Opcode::OP_ADD, Tree(o[a]),
                Tree::binary(Opcode::OP_MUL, Tree(u[a]), Tree::X())),
            Tree::binary(Opcode::OP_MUL, Tree(v[a]), Tree::Y()));
    };
    if (frame) {
        clipped = clipped.remap(place(0), place(1), place(2));
    }

    std::vector<Evaluator, Eigen::aligned_allocator<Evaluator>> es;
    es.reserve(settings.workers);
    for (unsigned i=0; i < settings.workers; ++i) {
        es.emplace_back(Evaluator(clipped, vars));
    }

    if (settings.progress_handler) {
        // Pool::build, Dual::walk
        settings.progress_handler->start({1, 1, 1});
    }
    const Region<2> plane({smin, tmin}, {smax, tmax}, Region<2>::Perp(0.0));
    auto cs = Contours::render(es.data(), plane, settings);
    if (settings.progress_handler) {
        settings.progress_handler->finish();
    }
    if (cs.get() == nullptr || settings.cancel.load()) {
        return nullptr;
    }

    // The outlines (closed: the first point is the last), their points numbered
    // from the mesh's own vertices
    std::vector<std::vector<Eigen::Vector2d>> loops;
    const bool report = std::getenv("FIELDES_TIMING") != nullptr;
    for (const auto& c : cs->contours) {
        if (report && !c.empty()) {
            std::cerr << "[flat] contour of " << c.size() << " points, "
                      << (c.front() == c.back() ? "closed" : "OPEN") << ", from ("
                      << c.front().x() << ", " << c.front().y() << ") to ("
                      << c.back().x() << ", " << c.back().y() << ")" << std::endl;
        }
        if (c.size() < 4 || c.front() != c.back()) {
            continue;
        }
        std::vector<Eigen::Vector2d> loop;
        for (size_t i=0; i + 1 < c.size(); ++i) {
            loop.push_back(c[i].cast<double>());
        }
        loops.push_back(std::move(loop));
    }

    {
        ArrayEvaluator chk(clipped, vars);
        const double cell = settings.min_feature;
        const float hstep = float(0.05 * cell);
        // the distance of q from the surface (the value of the field over the length of its slope) and the point of the surface nearest to q along the slope
        const auto onSurface = [&](const Eigen::Vector2d& q, double* dist) {
            Eigen::Vector2d p = q;
            for (int it = 0; it < 4; ++it) {
                const float f0 = chk.value(Eigen::Vector3f(float(p.x()), float(p.y()), 0.0f));
                const float fx = chk.value(Eigen::Vector3f(float(p.x()) + hstep, float(p.y()), 0.0f));
                const float fy = chk.value(Eigen::Vector3f(float(p.x()), float(p.y()) + hstep, 0.0f));
                const Eigen::Vector2d g(double(fx - f0) / hstep, double(fy - f0) / hstep);
                const double g2 = g.squaredNorm();
                if (!std::isfinite(f0) || !(g2 > 1e-18)) {
                    if (it == 0) {
                        *dist = 1e300;
                    }
                    return p;
                }
                if (it == 0) {
                    *dist = std::abs(double(f0)) / std::sqrt(g2);
                }
                Eigen::Vector2d d = g * (double(f0) / g2);
                if (d.norm() > 2.0 * cell) {
                    d *= 2.0 * cell / d.norm();
                }
                p -= d;
                if (d.norm() < 0.02 * cell) {
                    break;
                }
            }
            return p;
        };
        std::function<void(const Eigen::Vector2d&, const Eigen::Vector2d&, int, std::vector<Eigen::Vector2d>&)> refine =
            [&](const Eigen::Vector2d& a, const Eigen::Vector2d& b, int depth, std::vector<Eigen::Vector2d>& pts) {
                const double len = (b - a).norm();
                if (depth <= 0 || !(len > 1.5 * cell)) {
                    return;
                }
                const Eigen::Vector2d mid = 0.5 * (a + b);
                double dist = 0;
                const Eigen::Vector2d p = onSurface(mid, &dist);
                if (!(dist > 0.2 * cell) || dist > 1e299 || (p - mid).norm() > 0.75 * len) {
                    return;
                }
                refine(a, p, depth - 1, pts);
                pts.push_back(p);
                refine(p, b, depth - 1, pts);
            };
        size_t inserted = 0;
        for (auto& loop : loops) {
            std::vector<Eigen::Vector2d> pts;
            pts.reserve(loop.size());
            for (size_t i = 0; i < loop.size(); ++i) {
                pts.push_back(loop[i]);
                refine(loop[i], loop[(i + 1) % loop.size()], 6, pts);
            }
            inserted += pts.size() - loop.size();
            loop.swap(pts);
        }
        const auto areaOf = [](const std::vector<Eigen::Vector2d>& p) {
            double s = 0;
            for (size_t i = 0; i < p.size(); ++i) {
                const auto& a0 = p[i];
                const auto& b0 = p[(i + 1) % p.size()];
                s += a0.x() * b0.y() - b0.x() * a0.y();
            }
            return 0.5 * s;
        };
        size_t bigger = 0;
        for (const auto& p : loops) {
            if (p.size() >= 9 || std::abs(areaOf(p)) >= 3.0 * cell * cell) {
                ++bigger;
            }
        }
        size_t debris = 0;
        if (bigger > 0 && bigger < loops.size()) {
            decltype(loops) kept;
            for (auto& p : loops) {
                if (p.size() >= 9 || std::abs(areaOf(p)) >= 3.0 * cell * cell) {
                    kept.push_back(std::move(p));
                } else {
                    ++debris;
                }
            }
            loops.swap(kept);
        }
        if (report) {
            std::cerr << "[flat] outline: " << inserted << " points put on the surface along edges that left it, " << debris << " loops of debris left out" << std::endl;
            for (size_t k = 0; k < loops.size(); ++k) {
                std::cerr << "[flat] loop " << k << ": " << loops[k].size() << " points, area " << areaOf(loops[k]);
                if (loops[k].size() <= 24) {
                    for (const auto& q : loops[k]) {
                        std::cerr << " (" << q.x() << "," << q.y() << ")";
                    }
                }
                std::cerr << std::endl;
            }
        }
    }

    // The outer outline has the most area: if it runs clockwise, every outline
    // does (the inside is on one side of all of them), and they are turned round
    auto area = [](const std::vector<Eigen::Vector2d>& p) {
        double a = 0;
        for (size_t i=0; i < p.size(); ++i) {
            const auto& a0 = p[i];
            const auto& b0 = p[(i + 1) % p.size()];
            a += a0.x() * b0.y() - b0.x() * a0.y();
        }
        return 0.5 * a;
    };
    double biggest = 0;
    for (const auto& p : loops) {
        const double a = area(p);
        if (std::abs(a) > std::abs(biggest)) {
            biggest = a;
        }
    }
    if (biggest < 0) {
        for (auto& p : loops) {
            std::reverse(p.begin(), p.end());
        }
    }

    auto at = [&](const Eigen::Vector2d& q) {
        const Eigen::Vector3d p = o + u * q.x() + v * q.y();
        return Eigen::Vector3f(float(p.x()), float(p.y()), float(p.z()));
    };
    manifold::PolygonsIdx polygons;
    for (const auto& p : loops) {
        manifold::SimplePolygonIdx poly;
        std::vector<Eigen::Vector3f> line;
        for (const auto& q : p) {
            poly.push_back({manifold::vec2(q.x(), q.y()), int(out->verts.size())});
            out->verts.push_back(at(q));
            line.push_back(out->verts.back());
        }
        if (outlines) {
            line.push_back(line.front());
            outlines->push_back(std::move(line));
        }
        polygons.push_back(std::move(poly));
    }
    if (!polygons.empty()) {
        try {
            for (const auto& tri : manifold::TriangulateIdx(polygons)) {
                out->branes.push_back(Eigen::Matrix<uint32_t, 3, 1>(
                    uint32_t(tri.x), uint32_t(tri.y), uint32_t(tri.z)));
            }
        } catch (const std::exception&) {
            // (an outline the triangulation cannot take is not drawn)
            out->branes.clear();
        }
    }
    if (!out->branes.empty()) {
        ArrayEvaluator check(clipped, vars);
        const float step = float(0.5 * settings.min_feature);
        decltype(out->branes) kept;
        kept.reserve(out->branes.size());
        size_t dropped = 0;
        for (const auto& tri : out->branes) {
            Eigen::Vector3d mid(0, 0, 0);
            for (int k = 0; k < 3; ++k) {
                mid += out->verts[tri[k]].cast<double>();
            }
            mid /= 3.0;
            const Eigen::Vector3d d = mid - o;
            const Eigen::Vector3f p(float(d.dot(u)), float(d.dot(v)), 0.0f);
            const float f0 = check.value(p);
            const float fx = check.value(p + Eigen::Vector3f(step, 0.0f, 0.0f));
            const float fy = check.value(p + Eigen::Vector3f(0.0f, step, 0.0f));
            const double slope = std::hypot(double(fx - f0), double(fy - f0)) / double(step);
            if (std::isfinite(f0) && f0 > 0.0f && double(f0) > 3.0 * settings.min_feature * std::max(slope, 1e-12)) {
                ++dropped;
            } else {
                kept.push_back(tri);
            }
        }
        if (report) {
            std::cerr << "[flat] cap: " << kept.size() << " triangles kept, " << dropped << " dropped where the field reads outside" << std::endl;
        }
        out->branes = std::move(kept);
    }
    return out;
}

void Mesh::line(const Eigen::Vector3f& a, const Eigen::Vector3f& b)
{
    uint32_t a_ = verts.size();
    verts.push_back(a);
    uint32_t b_ = verts.size();
    verts.push_back(b);

    branes.push_back({a_, a_, b_});
}

////////////////////////////////////////////////////////////////////////////////

bool Mesh::saveSTL(const std::string& filename,
                   const std::list<const Mesh*>& meshes)
{
    if (!boost::algorithm::iends_with(filename, ".stl"))
    {
        std::cerr << "Mesh::saveSTL: filename \"" << filename
                  << "\" does not end in .stl" << std::endl;
    }
    std::ofstream file;
    file.open(filename, std::ios::out | std::ios::binary);
    if (!file.is_open())
    {
        std::cout << "Mesh::saveSTL: could not open " << filename
                  << std::endl;
        return false;
    }

    // File header (giving human-readable info about file type)
    std::string header = "This is a binary STL exported from libfive.";
    file.write(header.c_str(), header.length());

    // Pad the rest of the header to 80 bytes
    for (int i=header.length(); i < 80; ++i)
    {
        file.put(' ');
    }

    // Write the triangle count to the file
    uint32_t num = std::accumulate(meshes.begin(), meshes.end(), (uint32_t)0,
            [](uint32_t i, const Mesh* m){ return i + m->branes.size(); });
    file.write(reinterpret_cast<char*>(&num), sizeof(num));

    for (const auto& m : meshes)
    {
        for (const auto& t : m->branes)
        {
            // Write out the normal vector for this face (all zeros)
            float norm[3] = {0, 0, 0};
            file.write(reinterpret_cast<char*>(&norm), sizeof(norm));

            // Iterate over vertices (which are indices into the verts list)
            for (unsigned i=0; i < 3; ++i)
            {
                auto v = m->verts[t[i]];
                float vert[3] = {v.x(), v.y(), v.z()};
                file.write(reinterpret_cast<char*>(&vert), sizeof(vert));
            }

            // Write out this face's attribute short
            uint16_t attrib = 0;
            file.write(reinterpret_cast<char*>(&attrib), sizeof(attrib));
        }
    }

    return true;
}

bool Mesh::saveSTL(const std::string& filename) const
{
    return saveSTL(filename, {this});
}

}   // namespace libfive
