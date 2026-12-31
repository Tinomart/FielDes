"""
Python library of FielDes, built on the libfive CAD kernel

Originally generated from the C++ standard library (kernel/stdlib/libfive_stdlib.h) by the libfive
project; the generator is not part of FielDes, so this file is now maintained by hand.

This is fieldes.stdlib.transforms
"""

from fieldes.ffi import libfive_tree, tfloat, tvec2, tvec3, stdlib
from fieldes.shape import Shape

import ctypes

stdlib.move.argtypes = [libfive_tree, tvec3]
stdlib.move.restype = libfive_tree
def move(t, offset):
    """ Moves the given shape in 2D or 3D space
    """
    args = [Shape.wrap(t), list([Shape.wrap(i) for i in offset])]
    out = Shape(stdlib.move(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]])))
    # The box of a shape that has one is moved with it (plain numbers, or the numbers the var()s have in the script being run): the render region is
    # made to hold the models by these boxes, and one that is known need not be searched for
    box = getattr(t, '_bounds', None)
    if box:
        try:
            from fieldes.stdlib.handles import _var_numbers      # (handles imports this module)
            d = _var_numbers(list(offset))
        except Exception:
            d = None
        if d is not None and len(d) == 3:
            out._bounds = (tuple(float(box[0][k]) + d[k] for k in range(3)), tuple(float(box[1][k]) + d[k] for k in range(3)))
            if getattr(t, '_bounds_loose', False):
                out._bounds_loose = True
    return out

stdlib.reflect_x.argtypes = [libfive_tree, tfloat]
stdlib.reflect_x.restype = libfive_tree
def reflect_x(t, x0=0):
    """ Reflects a shape about the x origin or an optional offset
    """
    args = [Shape.wrap(t), Shape.wrap(x0)]
    return Shape(stdlib.reflect_x(
        args[0].ptr,
        args[1].ptr))

stdlib.reflect_y.argtypes = [libfive_tree, tfloat]
stdlib.reflect_y.restype = libfive_tree
def reflect_y(t, y0=0):
    """ Reflects a shape about the y origin or an optional offset
    """
    args = [Shape.wrap(t), Shape.wrap(y0)]
    return Shape(stdlib.reflect_y(
        args[0].ptr,
        args[1].ptr))

stdlib.reflect_z.argtypes = [libfive_tree, tfloat]
stdlib.reflect_z.restype = libfive_tree
def reflect_z(t, z0=0):
    """ Reflects a shape about the z origin or an optional offset
    """
    args = [Shape.wrap(t), Shape.wrap(z0)]
    return Shape(stdlib.reflect_z(
        args[0].ptr,
        args[1].ptr))

stdlib.reflect_xy.argtypes = [libfive_tree]
stdlib.reflect_xy.restype = libfive_tree
def reflect_xy(t):
    """ Reflects a shape about the plane X=Y
    """
    args = [Shape.wrap(t)]
    return Shape(stdlib.reflect_xy(
        args[0].ptr))

stdlib.reflect_yz.argtypes = [libfive_tree]
stdlib.reflect_yz.restype = libfive_tree
def reflect_yz(t):
    """ Reflects a shape about the plane Y=Z
    """
    args = [Shape.wrap(t)]
    return Shape(stdlib.reflect_yz(
        args[0].ptr))

stdlib.reflect_xz.argtypes = [libfive_tree]
stdlib.reflect_xz.restype = libfive_tree
def reflect_xz(t):
    """ Reflects a shape about the plane X=Z
    """
    args = [Shape.wrap(t)]
    return Shape(stdlib.reflect_xz(
        args[0].ptr))

stdlib.symmetric_x.argtypes = [libfive_tree]
stdlib.symmetric_x.restype = libfive_tree
def symmetric_x(t):
    """ Clips the given shape at the x origin, then duplicates the remaining
        shape reflected on the other side of the origin
    """
    args = [Shape.wrap(t)]
    return Shape(stdlib.symmetric_x(
        args[0].ptr))

stdlib.symmetric_y.argtypes = [libfive_tree]
stdlib.symmetric_y.restype = libfive_tree
def symmetric_y(t):
    """ Clips the given shape at the y origin, then duplicates the remaining
        shape reflected on the other side of the origin
    """
    args = [Shape.wrap(t)]
    return Shape(stdlib.symmetric_y(
        args[0].ptr))

stdlib.symmetric_z.argtypes = [libfive_tree]
stdlib.symmetric_z.restype = libfive_tree
def symmetric_z(t):
    """ Clips the given shape at the z origin, then duplicates the remaining
        shape reflected on the other side of the origin
    """
    args = [Shape.wrap(t)]
    return Shape(stdlib.symmetric_z(
        args[0].ptr))

def _kept_a_distance(out, factors):
    """ The field of a shape that the space was scaled by `factors` (x, y, z) -- the library's remap of the point asked at, which divides every distance by the scale -- made a DISTANCE again:
        a surface scaled by s lies s times as far from a point, so the field is multiplied by s.  With the same factor on all three axes that is exact; with different ones no field is the distance to the
        scaled surface in closed form, and the smallest factor is used: the field is never more than the distance (its gradient is at most 1, and exactly 1 along the axis that is scaled least).  A factor that is a
        number or a var() (an expression: the smallest of the three, as the numbers have it) """
    values = list(factors)
    if all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in values):
        factor = min(abs(float(v)) for v in values)
        if factor <= 0.0 or factor == 1.0:
            return out
        return out * factor
    parts = [Shape.wrap(abs(v) if isinstance(v, Shape) else abs(float(v))) for v in values]
    smallest = parts[0]
    for part in parts[1:]:
        smallest = smallest.min(part)
    return out * smallest


stdlib.scale_x.argtypes = [libfive_tree, tfloat, tfloat]
stdlib.scale_x.restype = libfive_tree
def scale_x(t, sx, x0=0):
    """ Scales a shape by sx on the x axis about 0 or an optional offset
    """
    args = [Shape.wrap(t), Shape.wrap(sx), Shape.wrap(x0)]
    return _kept_a_distance(Shape(stdlib.scale_x(
        args[0].ptr,
        args[1].ptr,
        args[2].ptr)), (sx, 1.0, 1.0))

stdlib.scale_y.argtypes = [libfive_tree, tfloat, tfloat]
stdlib.scale_y.restype = libfive_tree
def scale_y(t, sy, y0=0):
    """ Scales a shape by sy on the y axis about 0 or an optional offset
    """
    args = [Shape.wrap(t), Shape.wrap(sy), Shape.wrap(y0)]
    return _kept_a_distance(Shape(stdlib.scale_y(
        args[0].ptr,
        args[1].ptr,
        args[2].ptr)), (1.0, sy, 1.0))

stdlib.scale_z.argtypes = [libfive_tree, tfloat, tfloat]
stdlib.scale_z.restype = libfive_tree
def scale_z(t, sz, z0=0):
    """ Scales a shape by sz on the z axis about 0 or an optional offset
    """
    args = [Shape.wrap(t), Shape.wrap(sz), Shape.wrap(z0)]
    return _kept_a_distance(Shape(stdlib.scale_z(
        args[0].ptr,
        args[1].ptr,
        args[2].ptr)), (1.0, 1.0, sz))

stdlib.scale_xyz.argtypes = [libfive_tree, tvec3, tvec3]
stdlib.scale_xyz.restype = libfive_tree
def scale_xyz(t, s, center=(0, 0, 0)):
    """ Scales a shape on all three axes, about 0 or an optional offset.  The field stays a distance: it is multiplied by the scale (by the smallest of the three where they differ)
    """
    s = tuple(s)
    args = [Shape.wrap(t), list([Shape.wrap(i) for i in s]), list([Shape.wrap(i) for i in center])]
    return _kept_a_distance(Shape(stdlib.scale_xyz(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        tvec3(*[a.ptr for a in args[2]]))), tuple(s))

stdlib.rotate_x.argtypes = [libfive_tree, tfloat, tvec3]
stdlib.rotate_x.restype = libfive_tree
def rotate_x(t, angle, center=(0, 0, 0)):
    """ Rotate the given shape by an angle in radians
        The center of rotation is [0 0 0] or specified by the optional argument
    """
    args = [Shape.wrap(t), Shape.wrap(angle), list([Shape.wrap(i) for i in center])]
    return Shape(stdlib.rotate_x(
        args[0].ptr,
        args[1].ptr,
        tvec3(*[a.ptr for a in args[2]])))

stdlib.rotate_y.argtypes = [libfive_tree, tfloat, tvec3]
stdlib.rotate_y.restype = libfive_tree
def rotate_y(t, angle, center=(0, 0, 0)):
    """ Rotate the given shape by an angle in radians
        The center of rotation is [0 0 0] or specified by the optional argument
    """
    args = [Shape.wrap(t), Shape.wrap(angle), list([Shape.wrap(i) for i in center])]
    return Shape(stdlib.rotate_y(
        args[0].ptr,
        args[1].ptr,
        tvec3(*[a.ptr for a in args[2]])))

stdlib.rotate_z.argtypes = [libfive_tree, tfloat, tvec3]
stdlib.rotate_z.restype = libfive_tree
def rotate_z(t, angle, center=(0, 0, 0)):
    """ Rotate the given shape by an angle in radians
        The center of rotation is [0 0 0] or specified by the optional argument
    """
    args = [Shape.wrap(t), Shape.wrap(angle), list([Shape.wrap(i) for i in center])]
    return Shape(stdlib.rotate_z(
        args[0].ptr,
        args[1].ptr,
        tvec3(*[a.ptr for a in args[2]])))

stdlib.taper_x_y.argtypes = [libfive_tree, tvec2, tfloat, tfloat, tfloat]
stdlib.taper_x_y.restype = libfive_tree
def taper_x_y(shape, base, h, scale, base_scale=1):
    """ Tapers a shape along the x axis as a function of y
        width = base-scale at base
        width = scale at base + [0 h]
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in base]), Shape.wrap(h), Shape.wrap(scale), Shape.wrap(base_scale)]
    return Shape(stdlib.taper_x_y(
        args[0].ptr,
        tvec2(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr,
        args[4].ptr))

stdlib.taper_xy_z.argtypes = [libfive_tree, tvec3, tfloat, tfloat, tfloat]
stdlib.taper_xy_z.restype = libfive_tree
def taper_xy_z(shape, base, height, scale, base_scale=1):
    """ Tapers a shape in the xy plane as a function of z
        width = base-scale at base
        width = scale at base + [0 0 height]
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in base]), Shape.wrap(height), Shape.wrap(scale), Shape.wrap(base_scale)]
    return Shape(stdlib.taper_xy_z(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr,
        args[4].ptr))

stdlib.shear_x_y.argtypes = [libfive_tree, tvec2, tfloat, tfloat, tfloat]
stdlib.shear_x_y.restype = libfive_tree
def shear_x_y(t, base, height, offset, base_offset=0):
    """ Shears a shape on the x axis as a function of y
        offset = base-offset at base.y
        offset = offset = base.y + h
    """
    args = [Shape.wrap(t), list([Shape.wrap(i) for i in base]), Shape.wrap(height), Shape.wrap(offset), Shape.wrap(base_offset)]
    return Shape(stdlib.shear_x_y(
        args[0].ptr,
        tvec2(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr,
        args[4].ptr))

stdlib.repel.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.repel.restype = libfive_tree
def repel(shape, locus, radius, exaggerate=1):
    """ Repels the shape away from a point based upon a radius r,
        with optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.repel(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.repel_x.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.repel_x.restype = libfive_tree
def repel_x(shape, locus, radius, exaggerate=1):
    """ Repels the shape away from a YZ plane based upon a radius r,
        with optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.repel_x(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.repel_y.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.repel_y.restype = libfive_tree
def repel_y(shape, locus, radius, exaggerate=1):
    """ Repels the shape away from a XZ plane based upon a radius r,
        with optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.repel_y(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.repel_z.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.repel_z.restype = libfive_tree
def repel_z(shape, locus, radius, exaggerate=1):
    """ Repels the shape away from a XY plane based upon a radius r,
        with optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.repel_z(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.repel_xy.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.repel_xy.restype = libfive_tree
def repel_xy(shape, locus, radius, exaggerate=1):
    """ Repels the shape away from line parallel to the Z axis,
        with a particular radius and optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.repel_xy(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.repel_yz.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.repel_yz.restype = libfive_tree
def repel_yz(shape, locus, radius, exaggerate=1):
    """ Repels the shape away from line parallel to the X axis,
        with a particular radius and optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.repel_yz(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.repel_xz.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.repel_xz.restype = libfive_tree
def repel_xz(shape, locus, radius, exaggerate=1):
    """ Repels the shape away from line parallel to the Y axis,
        with a particular radius and optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.repel_xz(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.attract.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.attract.restype = libfive_tree
def attract(shape, locus, radius, exaggerate=1):
    """ Attracts the shape away from a point based upon a radius r,
        with optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.attract(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.attract_x.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.attract_x.restype = libfive_tree
def attract_x(shape, locus, radius, exaggerate=1):
    """ Attracts the shape away from a YZ plane based upon a radius r,
        with optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.attract_x(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.attract_y.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.attract_y.restype = libfive_tree
def attract_y(shape, locus, radius, exaggerate=1):
    """ Attracts the shape away from a XZ plane based upon a radius r,
        with optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.attract_y(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.attract_z.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.attract_z.restype = libfive_tree
def attract_z(shape, locus, radius, exaggerate=1):
    """ Attracts the shape away from a XY plane based upon a radius r,
        with optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.attract_z(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.attract_xy.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.attract_xy.restype = libfive_tree
def attract_xy(shape, locus, radius, exaggerate=1):
    """ Attracts the shape away from line parallel to the Z axis,
        with a particular radius and optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.attract_xy(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.attract_yz.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.attract_yz.restype = libfive_tree
def attract_yz(shape, locus, radius, exaggerate=1):
    """ Attracts the shape away from line parallel to the X axis,
        with a particular radius and optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.attract_yz(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.attract_xz.argtypes = [libfive_tree, tvec3, tfloat, tfloat]
stdlib.attract_xz.restype = libfive_tree
def attract_xz(shape, locus, radius, exaggerate=1):
    """ Attracts the shape away from line parallel to the Y axis,
        with a particular radius and optional exaggeration
    """
    args = [Shape.wrap(shape), list([Shape.wrap(i) for i in locus]), Shape.wrap(radius), Shape.wrap(exaggerate)]
    return Shape(stdlib.attract_xz(
        args[0].ptr,
        tvec3(*[a.ptr for a in args[1]]),
        args[2].ptr,
        args[3].ptr))

stdlib.revolve_y.argtypes = [libfive_tree, tfloat]
stdlib.revolve_y.restype = libfive_tree
def revolve_y(shape, x0=0):
    """ Revolves a 2D (XY) shape about a line parallel to the Y axis with the
        given x value
    """
    args = [Shape.wrap(shape), Shape.wrap(x0)]
    return Shape(stdlib.revolve_y(
        args[0].ptr,
        args[1].ptr))

stdlib.twirl_x.argtypes = [libfive_tree, tfloat, tfloat, tvec3]
stdlib.twirl_x.restype = libfive_tree
def twirl_x(shape, amount, radius, center=(0, 0, 0)):
    """ Twirls the shape in the x axis about the (optional) center point
    """
    args = [Shape.wrap(shape), Shape.wrap(amount), Shape.wrap(radius), list([Shape.wrap(i) for i in center])]
    return Shape(stdlib.twirl_x(
        args[0].ptr,
        args[1].ptr,
        args[2].ptr,
        tvec3(*[a.ptr for a in args[3]])))

stdlib.twirl_axis_x.argtypes = [libfive_tree, tfloat, tfloat, tvec3]
stdlib.twirl_axis_x.restype = libfive_tree
def twirl_axis_x(shape, amount, radius, center=(0, 0, 0)):
    """ Twirls the shape in the x axis about the line extending from the
        (optional) center point
    """
    args = [Shape.wrap(shape), Shape.wrap(amount), Shape.wrap(radius), list([Shape.wrap(i) for i in center])]
    return Shape(stdlib.twirl_axis_x(
        args[0].ptr,
        args[1].ptr,
        args[2].ptr,
        tvec3(*[a.ptr for a in args[3]])))

stdlib.twirl_y.argtypes = [libfive_tree, tfloat, tfloat, tvec3]
stdlib.twirl_y.restype = libfive_tree
def twirl_y(shape, amount, radius, center=(0, 0, 0)):
    """ Twirls the shape in the y axis about the (optional) center point
    """
    args = [Shape.wrap(shape), Shape.wrap(amount), Shape.wrap(radius), list([Shape.wrap(i) for i in center])]
    return Shape(stdlib.twirl_y(
        args[0].ptr,
        args[1].ptr,
        args[2].ptr,
        tvec3(*[a.ptr for a in args[3]])))

stdlib.twirl_axis_y.argtypes = [libfive_tree, tfloat, tfloat, tvec3]
stdlib.twirl_axis_y.restype = libfive_tree
def twirl_axis_y(shape, amount, radius, center=(0, 0, 0)):
    """ Twirls the shape in the y axis about the line extending from the
        (optional) center point
    """
    args = [Shape.wrap(shape), Shape.wrap(amount), Shape.wrap(radius), list([Shape.wrap(i) for i in center])]
    return Shape(stdlib.twirl_axis_y(
        args[0].ptr,
        args[1].ptr,
        args[2].ptr,
        tvec3(*[a.ptr for a in args[3]])))

stdlib.twirl_z.argtypes = [libfive_tree, tfloat, tfloat, tvec3]
stdlib.twirl_z.restype = libfive_tree
def twirl_z(shape, amount, radius, center=(0, 0, 0)):
    """ Twirls the shape in the z axis about the (optional) center point
    """
    args = [Shape.wrap(shape), Shape.wrap(amount), Shape.wrap(radius), list([Shape.wrap(i) for i in center])]
    return Shape(stdlib.twirl_z(
        args[0].ptr,
        args[1].ptr,
        args[2].ptr,
        tvec3(*[a.ptr for a in args[3]])))

stdlib.twirl_axis_z.argtypes = [libfive_tree, tfloat, tfloat, tvec3]
stdlib.twirl_axis_z.restype = libfive_tree
def twirl_axis_z(shape, amount, radius, center=(0, 0, 0)):
    """ Twirls the shape in the z axis about the line extending from the
        (optional) center point
    """
    args = [Shape.wrap(shape), Shape.wrap(amount), Shape.wrap(radius), list([Shape.wrap(i) for i in center])]
    return Shape(stdlib.twirl_axis_z(
        args[0].ptr,
        args[1].ptr,
        args[2].ptr,
        tvec3(*[a.ptr for a in args[3]])))

rotate = rotate_z
################################################################################
# Hand-written override to let move work in 2D
_move_prev = move
def move(shape, v):
    v = getattr(v, 'xyz', v)        # (a point is its position -- one that a gizmo moved is a shape with its coordinates in .xyz)
    if len(v) == 2:
        v = [v[0], v[1], 0]
    return _move_prev(shape, v)
move.__doc__ = _move_prev.__doc__

################################################################################
# Hand-written: what a shape carries that the rigid and scaling transforms take along: an imported STEP part's exact
# distance and its STEP source (see fieldes.stdlib.cad_import.exclude's exact surface), and the locked fields and regions
# of an excluded shape (fieldes.stdlib.excluded), which move with it so that it is never torn apart
def _lazy_once(fn):
    ''' A function that works its result out on the first call only '''
    cell = []
    def get():
        if not cell:
            cell.append(fn())
        return cell[0]
    return get


# The transforms as they were made, by name: a STEP part's source replays them on its exact surface
RAW = {}


def _placed_display(display, prev, args, kwargs):
    ''' The triangles a tessellated part is drawn from (see tessellated_import), placed as the transform `prev(shape, *args)`
        -- one of the affine ones: move, rotate, scale, reflect -- places the part.  A transform makes the field `shape`
        composed with its inverse G (_asked_at works G out, a scale's distance factor taken off); the triangles'
        matrix is then G^-1 after the one they had.  Nothing of the triangles is touched: they are the same bytes,
        placed by a matrix. '''
    key, verts, tris, m = display
    found = _asked_at(prev, args, kwargs)
    if found is None:
        return None
    inv, b = found
    old = [[m[4 * r + c] for c in range(3)] for r in range(3)]
    shift = [m[4 * r + 3] - b[r] for r in range(3)]
    new = []
    for r in range(3):
        row = [sum(inv[r][k] * old[k][c] for k in range(3)) for c in range(3)]
        new.extend(row + [sum(inv[r][k] * shift[k] for k in range(3))])
    return (key, verts, tris, tuple(new))


def _asked_at(prev, args, kwargs):
    ''' The map G(p) = a p + b of one of the affine transforms (move, rotate, scale, reflect): the transform makes the
        field of a shape asked at G(p), so applied to the coordinate fields it hands back G itself, worked out from four
        points with the numbers the script has for its var()s.  A scale multiplies the field as well, to keep it a
        distance (_kept_a_distance): that factor, read from a constant field, is taken off.  Gives (the inverse of a, b)
        -- a point q of the shape is put at inverse (q - b) -- or None when G is not one such map (a scale or an angle
        that is a field) or cannot be undone '''
    from fieldes.stdlib.fields import _eval_many
    probes = [(0.0, 0.0, 0.0), (100.0, 0.0, 0.0), (0.0, 100.0, 0.0), (0.0, 0.0, 100.0), (37.0, -53.0, 71.0), (-211.0, 89.0, -17.0)]
    factor = _eval_many(prev(Shape.wrap(1.0), *args, **kwargs), probes[:1])[0]
    if not factor:
        return None
    g = [[v / factor for v in _eval_many(prev(axis, *args, **kwargs), probes)] for axis in (Shape.X(), Shape.Y(), Shape.Z())]
    b = [g[r][0] for r in range(3)]
    a = [[(g[r][c + 1] - g[r][0]) / 100.0 for c in range(3)] for r in range(3)]
    for n in (4, 5):
        for r in range(3):
            want = b[r] + sum(a[r][c] * probes[n][c] for c in range(3))
            if abs(g[r][n] - want) > 1e-3 * (1.0 + abs(want)):
                return None
    (m00, m01, m02), (m10, m11, m12), (m20, m21, m22) = a
    det = m00 * (m11 * m22 - m12 * m21) - m01 * (m10 * m22 - m12 * m20) + m02 * (m10 * m21 - m11 * m20)
    if abs(det) < 1e-12:
        return None
    inv = [[(m11 * m22 - m12 * m21) / det, (m02 * m21 - m01 * m22) / det, (m01 * m12 - m02 * m11) / det],
           [(m12 * m20 - m10 * m22) / det, (m00 * m22 - m02 * m20) / det, (m02 * m10 - m00 * m12) / det],
           [(m10 * m21 - m11 * m20) / det, (m01 * m20 - m00 * m21) / det, (m00 * m11 - m01 * m10) / det]]
    return inv, b


def _box_follows(box, prev, args, kwargs):
    ''' The box that holds a shape, placed as the transform `prev(shape, *args)` places the shape: the box round the
        eight placed corners, or None '''
    found = _asked_at(prev, args, kwargs)
    if found is None:
        return None
    inv, b = found
    corners = [[float(box[(n >> k) & 1][k]) for k in range(3)] for n in range(8)]
    placed = [[sum(inv[r][c] * (q[c] - b[c]) for c in range(3)) for r in range(3)] for q in corners]
    pad = 2e-5 * (1.0 + max(abs(v) for p in placed for v in p))       # (the rounding of the numbers the map was read from)
    return (tuple(min(p[r] for p in placed) - pad for r in range(3)),
            tuple(max(p[r] for p in placed) + pad for r in range(3)))


def _unequal_scale(name, args, kwargs):
    ''' True when a scale stretches the axes by different factors (a var() is read as its number) '''
    if name == 'scale_xyz':
        given = args[0] if args else kwargs.get('s')
        factors = list(given) if given is not None else []
    elif name in ('scale_x', 'scale_y', 'scale_z'):
        factors = [args[0] if args else kwargs.get('s' + name[-1]), 1.0]
    else:
        return False
    numbers = []
    for factor in factors:
        try:
            if isinstance(factor, Shape):
                from fieldes.stdlib.curves import value_of
                factor = value_of(factor)
            numbers.append(abs(float(factor)))
        except Exception:
            return True                              # (a scale that is a field: the axes may differ)
    return bool(numbers) and max(numbers) - min(numbers) > 1e-6 * max(numbers)


def _exact_follows(name):
    transform = name        # (f loops over a `name` of its own, which hides this one inside it)
    prev = globals()[name]
    RAW[name] = prev
    def f(t, *args, **kwargs):
        out = prev(t, *args, **kwargs)
        if not isinstance(t, Shape):
            return out
        # the exact distance of an imported part (fields._dist) is moved, turned and scaled with it, with the
        # same numbers: a part placed with position=/rotation=/scale= (var()s and all) or in the script still has it
        get = getattr(t, '_distance_of', None)
        if get is not None:
            out._distance_of = _lazy_once(lambda: prev(get(), *args, **kwargs))
        solid = getattr(t, '_mesh_solid', None)
        if solid is not None:
            out._mesh_solid = _lazy_once(lambda: None if solid() is None else prev(solid(), *args, **kwargs))
        if getattr(t, '_loose_distance', False) or _unequal_scale(transform, args, kwargs):
            out._loose_distance = True
        if getattr(t, '_combined_distance', False):
            out._combined_distance = True
        if getattr(t, '_reach_limited', False):
            out._reach_limited = True
        box = getattr(t, '_bounds', None) or getattr(t, '_held_box', None)
        if box and not getattr(out, '_bounds', None):
            try:
                placed = _box_follows(box, prev, args, kwargs)
            except Exception:
                placed = None
            if placed is not None:
                out._held_box = placed
        # (a distance field is drawn from its own field, which has the same surface -- see exact_distance: that one is placed the way the distance is)
        shown = getattr(t, '_display_field', None)
        if shown is not None:
            out._display_field = prev(shown, *args, **kwargs)
        # (a finite surface ends where its limit is above 0, and the side it faces: both are placed the way the surface is, or a placed surface (the menu always places one) would be infinite)
        for name in ('limit', 'facing'):
            held = getattr(t, name, None)
            if isinstance(held, Shape):
                setattr(out, name, prev(held, *args, **kwargs))
        # (a tessellated part is drawn from its own triangles: they are placed the way the field is)
        display = getattr(t, '_display_mesh', None)
        if display is not None:
            moved = _placed_display(display, prev, args, kwargs)
            if moved is not None:
                out._display_mesh = moved
        if getattr(t, '_mesh_dots', None) is not None:
            from fieldes.stdlib.mesh_import import _carry_corners
            _carry_corners(t, out, _asked_at(prev, args, kwargs))
        if hasattr(t, '_exact_source') or hasattr(t, '_exact_sources'):
            from fieldes.stdlib import cad_import
            cad_import._carry_exact(out, t, (transform, args, kwargs))
        if getattr(t, '_locks', None):
            from fieldes.stdlib import excluded
            out._locks = excluded.moved(prev, t, args, kwargs)
            if getattr(t, '_free', None) is not None:
                out._free = prev(t._free, *args, **kwargs)
        return out
    f.__doc__ = prev.__doc__
    f.__name__ = name
    try:
        import inspect
        f.__signature__ = inspect.signature(prev)       # (what the function takes: the completion, the hover and the menus read it)
    except (TypeError, ValueError):
        pass
    globals()[name] = f


for _name in ('move', 'rotate_x', 'rotate_y', 'rotate_z', 'scale_x', 'scale_y', 'scale_z', 'scale_xyz',
              'reflect_x', 'reflect_y', 'reflect_z', 'reflect_xy', 'reflect_yz', 'reflect_xz'):
    _exact_follows(_name)
rotate = rotate_z
