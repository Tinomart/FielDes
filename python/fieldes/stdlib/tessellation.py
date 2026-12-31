'''
tessellate(): the exact surface of anything -- a model, a file -- made triangles and the exact distance to them.

It is a module of its own because it is not a way of importing: on a model it is an operation, a way to a true distance
field.  It reads a file
too, and then the importer's own helpers say what the file is.

This Source Code Form is subject to the terms of the Mozilla Public
License, v. 2.0. If a copy of the MPL was not distributed with this file,
You can obtain one at http://mozilla.org/MPL/2.0/.
'''
import ctypes
import os

from fieldes.ffi import lib, libfive_region_t, libfive_interval_t, libfive_mesh_import_info_t
from fieldes.shape import Shape
from fieldes.stdlib import tessellated_import as _tess
from fieldes.stdlib.content_cache import content_cached
from fieldes.stdlib.fields import _s, _shape_bounds, render_mesh, _vars_key
from fieldes.stdlib.importing import _path_of, _kind_of, _import_mesh, _mark_imported

__all__ = ['tessellate']


def tessellate(source, units='mm', file_units=None, rev=None, cache=True, quality=64, thickness=None, bounds=None,
               resolution=None):
    ''' The exact surface, as a distance field.  `source` is

        a file          a STEP file: every part as the triangles of its faces (free-form faces refined inside their
                        outlines until no triangle turns the surface by more than 2 pi over `quality`), made the exact signed
                        distance field -- nothing is reconstructed or fitted, so a gear, a thread, a sculpted body or a
                        thin wall is what the file says.  A mesh file: what import_model() makes of it.
                        Returns [(shape, bounds)] as import_model() does.  A surface body that does not close is made a
                        sheet `thickness` thick
        a field         any shape: its surface is meshed (`resolution` samples per unit, default about 200 along its
                        longest side; `bounds` = ((x0, y0, z0), (x1, y1, z1)) if they cannot be found) and the result is
                        the exact signed distance to that mesh.  Booleans, blends and warps have fields that are only
                        roughly a distance; after this offsets and shells are uniform.  Returns a shape.  (A feature
                        thinner than the mesh cells falls between its samples: raise `resolution`)
        a list          of (shape, bounds) -- what import_model() returns -- or of shapes: each tessellated

        What it costs: tessellating a part with many free-form faces takes seconds (done once, on all the processor's
        threads, kept in <file>.fieldes-tessellation); the distance field a fraction of a second; meshing it 0.5 to 2.8
        times as long as a reconstructed part.  What it is not: a rebuilt solid -- the planes of the part are triangles
        here.  The faces of a part from a STEP file are dragged all the same (handles(): those of that solid, rebuilt
        from the file when first asked).  units, rev, cache: see import_model() '''
    if isinstance(source, (str, os.PathLike)):
        path = _path_of(source, 'tessellate')
        kind = _kind_of(path)
        if kind is None:
            raise ValueError('tessellate({!r}): not a file it can read; use a STEP file or a mesh'.format(path))
        if kind == 'mesh':
            return _mark_imported([_import_mesh(path, units, file_units, rev)])
        if file_units is not None:
            raise ValueError('tessellate: file_units is for mesh files; a STEP file declares its units')
        parts, names, note = _tess._tessellate_step(path, units=units, quality=quality, cache=cache, rev=rev,
                                                    thickness=thickness)
        print('{}: {}'.format(os.path.basename(path), note))
        return _mark_imported(parts)
    if isinstance(source, (list, tuple)):
        if _is_part(source):                  # (one (shape, bounds))
            return (tessellate(source[0], bounds=source[1], resolution=resolution), source[1])
        return [tessellate(item, bounds=bounds, resolution=resolution) for item in source]
    shape = _s(source)
    if getattr(shape, '_tessellated_import', False):
        return shape                      # (it is the distance to its own triangles already)
    lo, hi = _shape_bounds(shape, bounds)
    size = max(hi[i] - lo[i] for i in range(3)) or 1.0
    res = float(resolution) if resolution else 200.0 / size
    return _tessellate_field(shape, tuple(lo), tuple(hi), res, _vars_key())


def _is_part(item):
    return (isinstance(item, (tuple, list)) and len(item) == 2 and isinstance(item[0], Shape)
            and isinstance(item[1], (tuple, list)) and len(item[1]) == 2)


@content_cached('tessellate', limit=8)
def _tessellate_field(shape, lo, hi, resolution, script_vars):
    ''' The signed distance to the mesh of a field's surface, '''
    size = max(hi[i] - lo[i] for i in range(3)) or 1.0
    pad = 0.03 * size
    region = libfive_region_t(*[libfive_interval_t(a - pad, b + pad) for a, b in zip(lo, hi)])
    mesh_p = render_mesh(shape, region, resolution)
    if not mesh_p:
        raise ValueError('tessellate: the shape could not be meshed')
    try:
        mesh = mesh_p[0]
        if mesh.tri_count == 0:
            raise ValueError('tessellate: the shape has no surface in its bounds')
        verts = ctypes.cast(mesh.verts, ctypes.POINTER(ctypes.c_float))
        tris = ctypes.cast(mesh.tris, ctypes.POINTER(ctypes.c_uint32))
        info = libfive_mesh_import_info_t()
        ptr = lib.libfive_mesh_from_arrays(verts, mesh.vert_count, tris, mesh.tri_count, 1.0, ctypes.byref(info))
    finally:
        lib.libfive_mesh_delete(mesh_p)
    if not ptr:
        raise ValueError('tessellate: ' + lib.libfive_import_mesh_last_message().decode('utf-8', 'replace'))
    out = Shape(ptr)
    out._bounds = (tuple(lo), tuple(hi))
    out._tessellated_import = True
    return out
