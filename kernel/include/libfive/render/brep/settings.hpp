/*
libfive: a CAD kernel for modeling with implicit functions
Copyright (C) 2019  Matt Keeter

This Source Code Form is subject to the terms of the Mozilla Public
License, v. 2.0. If a copy of the MPL was not distributed with this file,
You can obtain one at http://mozilla.org/MPL/2.0/.
*/
#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>

namespace libfive {

// Forward declarations
class ProgressHandler;
class FreeThreadHandler;
class VolTree;

enum BRepAlgorithm {
    DUAL_CONTOURING,
    ISO_SIMPLEX,
    HYBRID,
};

struct BRepSettings {
public:
    BRepSettings()
    {
        reset();
    }

    void reset() {
        min_feature = 0.1;
        max_err = 1e-8;
        workers = 8;
        alg = DUAL_CONTOURING;
        free_thread_handler = nullptr;
        low_priority = false;
        progress_handler = nullptr;
        cancel.store(false);
        vol = nullptr;
        painted = nullptr;
    }

    /*  What is painted on the surface, when something is (the colour of a field, a material): one number for each of the n points of
     *  the mesh in `xyz` (x, y, z after each other) into `out`.  A colour is read at the points of a mesh and runs between them, so a
     *  flat face is made of few triangles only where this reads the same at all of its points.  It is called from several threads at
     *  once, `worker` (below `workers`) says from which  */
    std::function<void(unsigned worker, const float* xyz, size_t n, float* out)> painted;

    /*  The meshing region is subdivided until the smallest region edge
     *  is below min_feature in size.  Make this smaller to get a
     *  higher-resolution model. */
    double min_feature;

    /*  This value is used when deciding whether to collapse cells.  If it
     *  is very small, then only linear regions are merged.  Set as -1 to
     *  completely disable cell merging.  */
    double max_err;

    /*  Number of worker threads to use while meshing.  This must be > 0;
     *  otherwise the renderer will segfault. */
    unsigned workers;

    /*  This is the meshing algorti */
    BRepAlgorithm alg;

    /*  Whether the worker threads run at a lower priority than the rest of the program's: a long render that goes on in the
     *  background, which must not take the processor from what is made meanwhile (a small shape that was changed, the window).  It
     *  still uses every core that nothing else wants.  */
    bool low_priority;

    /*  Optional function called when a thread finds itself without anything
     *  to do.  This can be used to keep threads from spinning if libfive
     *  is embedded in a larger application with its own pooling system. */
    FreeThreadHandler* free_thread_handler;

    /*  Optional class that wraps a progress callback.  */
    ProgressHandler* progress_handler;

    /*  Optional acceleration structure */
    const VolTree* vol;

    mutable std::atomic_bool cancel;
};

}
