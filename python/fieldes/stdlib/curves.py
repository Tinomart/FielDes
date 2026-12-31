'''
1D shapes: a line or a spline through points.

    a = point(position=(0, 0, 0))
    b = point(position=(20, 10, 0))
    c = point(position=(40, 0, 5))
    lines = polyline([a, b, c])                 # straight pieces between the points: a hard corner at each
    smooth = spline([a, b, c])                  # a smooth curve through the points
    loop = spline([a, b, c], closed=True)       # joined from the last point back to the first

A curve is a model of its own kind (a 1D shape), made of points and drawn as a line.  It stands on its own, and anything that takes a curve takes it as it is:

    face = profile(loop)                         # the 2D shape a closed curve encloses (see profile)
    tube = offset(smooth, 1.5)                  # a 3D shape: the points at most 1.5 from the curve (a tube round it)
    beam = path_extrude(face, smooth)           # a 2D shape swept along it

As a field a curve is the distance to it (zero on it, positive everywhere else), so `offset`, `thicken` and the field functions work on it.

A polyline is made of corners and a spline of spline points -- but each POINT can say otherwise (`point(..., smooth=True)` or `smooth=False`; FielDes toggles
it when you double-click the point), so a spline can have a corner and a polyline a smooth stretch.  The ROTATION of a spline point -- the rotate numbers of
its gizmo, which a point has no other use for -- turns the direction in which the curve leaves it.  With no rotation the direction comes from the
neighbouring points (a Catmull-Rom spline); the rotation turns it about x, then y, then z (degrees), the way a gizmo turns a shape.  The same
numbers twist what `path_extrude` sweeps along the curve.

The line is made by the kernel from the numbers the points have when the script runs (and drawn from the numbers they have while you drag them).  Its field
is plain math: the least of the distances to its straight pieces, so the renderer drops the pieces that are far from where it looks.

This Source Code Form is subject to the terms of the Mozilla Public
License, v. 2.0. If a copy of the MPL was not distributed with this file,
You can obtain one at http://mozilla.org/MPL/2.0/.
'''
import ctypes
import math

from fieldes.ffi import lib, libfive_tree
from fieldes.shape import Shape

__all__ = ['polyline', 'spline', 'Curve']

# How many straight pieces a curved segment is cut into (a segment between two corners is one piece: it is straight)
PIECES = 14


def value_of(c):
    ''' The number a coordinate has now: a number, or a field that is the same everywhere (a var(), an expression of var()s) '''
    if isinstance(c, Shape):
        return float(c(0.0, 0.0, 0.0))
    return float(c)


def values_of(items):
    ''' `value_of` for a list: the fields among them are read together -- every node that they share is worked out once (libfive_tree_eval_many) -- and not with an evaluator for each,
        which cost 4 ms and more a time for the control points of a body of points and ten seconds for a body of twenty: dragging a point out of a face lagged '''
    items = list(items)
    out = [0.0] * len(items)
    at = []
    for i, c in enumerate(items):
        if isinstance(c, Shape):
            at.append(i)
        else:
            out[i] = float(c)
    if not at:
        return out
    if hasattr(lib, 'libfive_tree_eval_many'):
        trees = (libfive_tree * len(at))(*[items[i].ptr for i in at])
        numbers = (ctypes.c_float * len(at))()
        lib.libfive_tree_eval_many(trees, len(at), numbers)
        for k, i in enumerate(at):
            out[i] = float(numbers[k])
    else:
        for i in at:
            out[i] = value_of(items[i])
    return out


def vec(v):
    return tuple(Shape.wrap(c) for c in v)


# ---- small vector helpers over plain numbers (the lines are made of numbers: see the top of this file)
def add(a, b):
    return tuple(x + y for x, y in zip(a, b))


def sub(a, b):
    return tuple(x - y for x, y in zip(a, b))


def mul(a, k):
    return tuple(x * k for x in a)


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def unit(a):
    n = math.sqrt(dot(a, a))
    return tuple(x / n for x in a) if n > 1e-300 else tuple(a)


def rotated(t, rotation):
    ''' The vector t turned the way the gizmo turns a shape: about x, then y, then z (degrees) '''
    x, y, z = t
    for axis, angle in enumerate(rotation):
        if abs(angle) < 1e-12:
            continue
        a = math.radians(angle)
        c, s = math.cos(a), math.sin(a)
        if axis == 0:
            y, z = y * c - z * s, y * s + z * c
        elif axis == 1:
            x, z = x * c + z * s, z * c - x * s
        else:
            x, y = x * c - y * s, x * s + y * c
    return (x, y, z)


_LOW_POLY = [0]


class low_poly_points:
    ''' `with low_poly_points():` makes every point of the curves, profiles and bodies that are built inside an edge point (a sharp corner): the `smooth=` and the `radius=` of a point are not read there '''
    def __init__(self, on=True):
        self.on = bool(on)

    def __enter__(self):
        if self.on:
            _LOW_POLY[0] += 1
        return self

    def __exit__(self, *exc):
        if self.on:
            _LOW_POLY[0] -= 1
        return False


class Control:
    ''' One point of a curve or profile: where it is (three numbers; the expressions the script gave are kept for the viewport, which draws the line from them
        while the point is dragged), what it says of itself (-1: what the shape says, 0: a corner, 1: a spline point) and its rotation '''
    def __init__(self, item, rounds=False, radius_default=0.0, smooth_default=False):
        xyz = getattr(item, 'xyz', None)
        flag = getattr(item, '_smooth', None)
        rotation = None
        if xyz is None:
            if not isinstance(item, (tuple, list)) or len(item) not in (2, 3):
                raise TypeError('a point is point(position=(x, y, z)) or a tuple of two or three numbers, not %r' % (item,))
            xyz = tuple(item) + (0.0,) * (3 - len(item))
            flag = None
        else:
            gizmo = getattr(item, '_gizmo', None)
            if gizmo is not None:
                rotation = tuple(gizmo[3])
            image_rotation = getattr(item, '_image_rotation', None)
            if image_rotation is not None:
                rotation = tuple(image_rotation)
        self.item = item
        self.expr = vec(xyz)
        self.pos = tuple(value_of(c) for c in self.expr)
        self.flag = -1 if flag is None else (1 if flag else 0)
        if _LOW_POLY[0]:
            self.flag = 0
            try:
                item._type_fixed = True          # (the viewport does not change the type of such a point on a double click: see Shape::typeFixed)
            except AttributeError:
                pass
        self.rot_expr = vec(rotation) if rotation is not None else None
        self.rot = tuple(value_of(c) for c in self.rot_expr) if rotation is not None else (0.0, 0.0, 0.0)
        self.turned = any(abs(a) > 1e-12 for a in self.rot)
        # the scale of a point is ONE number: the mean of the three of its gizmo (they are kept equal by the gizmo of a point).  It is how thick `path_extrude` makes what it sweeps there; the line
        # itself does not look at it
        scale = getattr(item, '_gizmo', None)
        self.scale_expr = None
        self.scale = 1.0
        if scale is not None and len(scale) > 4:
            parts = vec(scale[4])
            self.scale_expr = (parts[0] + parts[1] + parts[2]) * (1.0 / 3.0)
            self.scale = max(0.0, sum(value_of(c) for c in parts) / 3.0)
        # the influence of a point is ONE number too, `point(..., influence=r)` -- a number or a var(), and the number the ring of a point's gizmo drags: how strongly a spline leaves the point
        # (1: Catmull-Rom; more: rounder; less: tighter) and what multiplies the radius of a round corner at it.  It used to be the scale, so that a spline that is the path of a sweep had one
        # number for the shape of its curve and for how thick the sweep is.  A point that says none has 1
        given_influence = getattr(item, '_influence', None)
        # (a point whose radius is a var() and that says no influence has that var as its influence too -- see Point.__init__: the number the wheel and the ring change is the radius in mm, and the radius is that
        # number as it stands, not multiplied by the influence once more)
        radius_is_influence = given_influence is not None and given_influence is getattr(item, '_radius', None)
        self.influence_expr = None
        self.influence = 1.0
        if given_influence is not None:
            self.influence_expr = Shape.wrap(given_influence)
            self.influence = max(0.0, value_of(given_influence))
        elif not self.smooth(smooth_default):
            # (a point that is no spline point and says no influence of its own: the ring of its gizmo -- its scale numbers -- is its influence, as it was while the scale was the one number for it)
            self.influence_expr = self.scale_expr
            self.influence = self.scale
        # A ROUND corner (a point of a profile -- `rounds` -- that says `point(..., radius=r)`, or the profile's own `radius` for the points that do not say): an exact arc of that
        # radius, tangent to both edges, takes the place of the corner.  The point's scale multiplies the radius -- the gold ring of its gizmo -- as the scale of a sphere multiplies
        # its radius.  A spline point has no radius (it says so itself, or the profile says it); radius=0 is a hard corner whatever the profile says
        self.radius_expr = None
        self.radius_own = None                  # (the radius the POINT says -- the number the viewport drags by the arc of the corner -- as an expression; None: the sketch's)
        self.radius = 0.0
        if rounds and not _LOW_POLY[0]:
            given = getattr(item, '_radius', None)
            if given is not None:
                self.radius_own = Shape.wrap(given)
            if given is None:
                given = radius_default
            spline = self.flag == 1 or (self.flag < 0 and bool(smooth_default))
            if not spline and value_of(given) > 0.0:
                self.flag = 0
                if radius_is_influence:
                    self.radius_expr = Shape.wrap(given)
                    self.radius = value_of(given)
                else:
                    self.radius_expr = Shape.wrap(given) * (self.influence_expr if self.influence_expr is not None else 1.0)
                    self.radius = value_of(given) * self.influence

    def smooth(self, default):
        return bool(default) if self.flag < 0 else self.flag == 1

    @property
    def rounded(self):
        return self.radius > 0.0


def expand_points(points):
    ''' The points of a curve, a profile or a body as a list: the mirrored points of a point (`p_images = symmetry_images(p, symmetry)`, the set that FielDes writes when a point is mirrored) stand in it for
        the images they are -- each one a point that follows its original -- so that a mirrored point can be used by any operation, like any other point '''
    out = []
    for p in points:
        images = None if hasattr(p, 'xyz') else getattr(p, '_image_points', None)
        if images:
            out.extend(images)
        else:
            out.append(p)
    return out


def controls(points, rounds=False, radius_default=0.0, smooth_default=False):
    ''' The controls of a curve (`rounds` False: a point that says it is round is a corner there) or of a profile (`rounds` True) '''
    return [Control(p, rounds, radius_default, smooth_default) for p in points]


def _array(ctype, values):
    return (ctype * len(values))(*values)


def owned(shape, cls=Shape):
    ''' A new `cls` that owns a copy of the tree of `shape`.  (`shape` is held for the whole call: a copy of `X(...).ptr` made inline would be made from a tree that
        is already freed, the temporary having died as soon as its pointer was read) '''
    return cls(lib.libfive_tree_copy(shape.ptr))


def trace(ctrls, default, closed, pieces=PIECES, normal=None, arc_pieces=32):
    ''' (the vertices of the line through the controls, as (x, y, z); for each the number of the control it is after and how far along towards the next it is)
        -- made by the kernel.  `normal`: the normal of the plane of a face the points belong to -- the rotation of a point is then one angle about it, in
        the plane (the z number of its rotation) -- or None for a line in space.  A round corner is its arc, `arc_pieces` to a quarter turn (0: only the two ends of
        the arc: the chord, which is what the exact field of a face is made on, see `fillets`) '''
    n = len(ctrls)
    if n == 0:
        return [], []
    pos = _array(ctypes.c_double, [c for ctl in ctrls for c in ctl.pos])
    flags = _array(ctypes.c_int, [ctl.flag for ctl in ctrls])
    turned = _array(ctypes.c_int, [1 if ctl.turned else 0 for ctl in ctrls])
    rot = _array(ctypes.c_double, [a for ctl in ctrls for a in ctl.rot])
    scales = _array(ctypes.c_double, [ctl.scale for ctl in ctrls])
    influences = _array(ctypes.c_double, [ctl.influence for ctl in ctrls])
    radii = _array(ctypes.c_double, [ctl.radius for ctl in ctrls])
    axis = _array(ctypes.c_double, list(normal)) if normal is not None else None
    cap = n * (pieces + 4 * max(arc_pieces, 1) + 2) + 2
    while True:
        verts = (ctypes.c_double * (3 * cap))()
        owner = (ctypes.c_int * cap)()
        along = (ctypes.c_double * cap)()
        got = lib.libfive_pointshape_polyline(pos, flags, turned, rot, scales, influences, radii, axis, n, 1 if default else 0, 1 if closed else 0, pieces, arc_pieces, verts, owner, along, cap)
        if got <= cap:
            break
        cap = got
    return ([(verts[3 * i], verts[3 * i + 1], verts[3 * i + 2]) for i in range(got)],
            [(owner[i], along[i]) for i in range(got)])


def fillets(ctrls, default, closed, normal=None):
    ''' The round corners of the line or face through the controls, made by the kernel: a list of (control, a, b, centre, radius) -- the arc runs from `a` to `b` (the short
        way round) about `centre`, in the plane of the face; the radius is what the arc has been made with (smaller than the one asked for where it would run into the next
        arc or past the next point) '''
    n = len(ctrls)
    if n < 3 or not any(c.rounded for c in ctrls):
        return []
    pos = _array(ctypes.c_double, [c for ctl in ctrls for c in ctl.pos])
    flags = _array(ctypes.c_int, [ctl.flag for ctl in ctrls])
    radii = _array(ctypes.c_double, [ctl.radius for ctl in ctrls])
    axis = _array(ctypes.c_double, list(normal)) if normal is not None else None
    cap = n
    while True:
        out = (ctypes.c_double * (11 * cap))()
        got = lib.libfive_pointshape_fillets(pos, flags, radii, axis, n, 1 if default else 0, 1 if closed else 0, out, cap)
        if got <= cap:
            break
        cap = got
    return [(int(out[11 * i]), tuple(out[11 * i + 1:11 * i + 4]), tuple(out[11 * i + 4:11 * i + 7]), tuple(out[11 * i + 7:11 * i + 10]), out[11 * i + 10]) for i in range(got)]


def plane_of(ctrls):
    ''' (origin, u, v) of the plane through the first three points that are not on a line (numbers), or None '''
    n = len(ctrls)
    if n < 3:
        return None
    pos = _array(ctypes.c_double, [c for ctl in ctrls for c in ctl.pos])
    frame = (ctypes.c_double * 9)()
    if not lib.libfive_pointshape_plane(pos, n, frame):
        return None
    return (tuple(frame[0:3]), tuple(frame[3:6]), tuple(frame[6:9]))


def mark(ctrls, default, kind):
    ''' Tell each point what the curve or profile made of it: a corner or a spline point (the viewport draws the two differently, and the double click
        changes it), and the default it follows '''
    n = len(ctrls)
    for i, c in enumerate(ctrls):
        try:
            c.item._curve_smooth = c.smooth(default)
            c.item._curve_default = bool(default)
            c.item._curve_kind = kind
            c.item._curve_round = c.rounded
            # (how long the shorter of its two edges is: where a double click that makes the corner round starts its radius)
            if kind == 'profile' and n >= 3:
                c.item._curve_edge = min(math.dist(c.pos, ctrls[i - 1].pos), math.dist(c.pos, ctrls[(i + 1) % n].pos))
        except AttributeError:
            pass


def viewport_data(out, ctrls, default, closed):
    ''' What the viewport draws the line or the face from while a point is dragged: the expressions of each point's place and rotation (their numbers move with
        the script's var()s), and what each says of itself.  The line is made again from them at every frame, natively: no script is run '''
    out._ctrl_pos = [c.expr for c in ctrls]
    out._ctrl_rot = [c.rot_expr for c in ctrls]
    out._ctrl_flag = [c.flag for c in ctrls]
    out._ctrl_scale = [c.scale_expr for c in ctrls]
    out._ctrl_influence = [c.influence_expr for c in ctrls]
    out._ctrl_radius = [c.radius_expr for c in ctrls]          # (the radius of a round corner, as an expression -- the influence of the point is in it -- or None)
    out._ctrl_radius_own = [c.radius_own if c.rounded else None for c in ctrls]       # (the number the point itself gives: what an arc dragged in the viewport changes)
    out._ctrl_default = bool(default)
    out.closed = bool(closed)
    out._editable = True


class Curve(Shape):
    ''' A 1D shape (see `polyline`, `spline`).  .points are the points it was made from, .smooth the default of its points, .closed whether it is joined at its
        ends, .vertices the line it is drawn as (x, y, z) '''
    _kind = 'curve'
    _no_gizmo = True                # (no placement arguments of its own: its points have the numbers, and the viewport shares them -- View::groupGizmo -- to move, turn and scale it)
    _outline_gizmo = True           # (the model tree's gizmo button says when that shared gizmo is shown: off until said otherwise)

    def _remake(self, points, improper=False):
        ''' The same line through other points (the images of its points in a symmetry: see symmetries.symmetry_images) '''
        return _make(points, self.smooth, self.closed)

    def _display(self):
        out = Curve(lib.libfive_tree_copy(self.ptr))
        for name, v in self.__dict__.items():
            if name != 'ptr':
                out.__dict__[name] = v
        return with_image_dots(self, out)


def with_image_dots(model, shown):
    ''' What is drawn for a profile or a line: `shown`, and -- when it is a placed copy of another (see handles.gizmo) -- the dots of its points, which are images of the original's
        points: each is pressed, dragged and double clicked, and it is the original's point that changes (see points.image_dot) '''
    dots = getattr(model, '_image_dots', None)
    if not dots:
        return shown
    # (each of what is returned is asked for its own display in turn: what is drawn of the outline is not asked for the dots again, or it would answer with them once more)
    shown.__dict__.pop('_image_dots', None)
    return [shown] + list(dots)


# ---- the fields: direct math (expressions of x, y, z), the way a vector renderer measures a polygon: no black boxes, so the renderer can drop what is far away
def smooth_outline(ctrls, default, closed, normal, flat):
    ''' The outline the FIELD of a face with spline points is made on: (corners (s, t), arcs (a, b, centre, radius)), as `polygon_field` takes them.  A spline span of the line is
        one cubic; here it is circular arcs that leave and arrive in the direction of the cubic and meet each other without a corner, so that the field made of them turns as
        smoothly as the line does.  (A field made on straight pieces has a flat face for every piece and a crease between two, which every normal read from it shows: a normal
        map baked from such a field drew them as stripes.)  A round corner is its exact arc, a straight span its two ends.  `flat`: a point (x, y, z) of the plane as (s, t) '''
    # (two points within a span, at a third and two thirds: with its ends they are the whole cubic)
    verts, owners = trace(ctrls, default, closed, pieces=3, normal=normal, arc_pieces=0)
    points = [flat(p) for p in verts]
    count = len(points)
    arcs = [(flat(a), flat(b), flat(c), r) for _i, a, b, c, r in fillets(ctrls, default, closed, normal=normal)]
    if count < 2:
        return points, arcs
    size = max(max(p[0] for p in points) - min(p[0] for p in points), max(p[1] for p in points) - min(p[1] for p in points), 1e-12)
    loop = []
    i = 0
    while i < count:
        if owners[i][1] == 0.0:
            loop.append(points[i])
            i += 1
            continue
        j = i
        while j < count and owners[j][1] != 0.0 and owners[j][0] == owners[i][0]:
            j += 1
        if j - i == 2 and i > 0:
            _arcs_of_cubic(points[i - 1], points[i], points[i + 1], points[j % count], size, loop, arcs)
        else:
            loop.extend(points[i:j])
        i = j
    return loop, arcs


def _arcs_of_cubic(p0, third, two_thirds, p3, size, loop, arcs):
    ''' The cubic from p0 to p3 that passes through `third` and `two_thirds` at those parameters, as arcs (and straight pieces) that meet without a corner: the points where
        they join are put on `loop` (not p0 and not p3), the arcs on `arcs` '''
    r1 = [27.0 * third[k] - 8.0 * p0[k] - p3[k] for k in range(2)]
    r2 = [27.0 * two_thirds[k] - p0[k] - 8.0 * p3[k] for k in range(2)]
    h1 = [(2.0 * r1[k] - r2[k]) / 18.0 for k in range(2)]
    h2 = [(2.0 * r2[k] - r1[k]) / 18.0 for k in range(2)]

    def at(t):
        m = 1.0 - t
        return tuple(m * m * m * p0[k] + 3.0 * m * m * t * h1[k] + 3.0 * m * t * t * h2[k] + t * t * t * p3[k] for k in range(2))

    def way(t):
        m = 1.0 - t
        d = [3.0 * (m * m * (h1[k] - p0[k]) + 2.0 * m * t * (h2[k] - h1[k]) + t * t * (p3[k] - h2[k])) for k in range(2)]
        length = math.hypot(d[0], d[1])
        if length < 1e-9 * size:          # (a handle of no length: the direction a little further along)
            a, b = at(max(t - 1e-3, 0.0)), at(min(t + 1e-3, 1.0))
            d = [b[0] - a[0], b[1] - a[1]]
            length = math.hypot(d[0], d[1])
        return (d[0] / length, d[1] / length) if length > 0.0 else (1.0, 0.0)

    close = 5e-4 * size                   # (how far an arc may run from the cubic)

    def fit(t0, t1, depth):
        a, b, u, v = at(t0), at(t1), way(t0), way(t1)
        pieces = _biarc(a, u, b, v, size)
        good = False
        if pieces is not None:
            chord = (b[0] - a[0], b[1] - a[1])
            length = math.hypot(chord[0], chord[1])
            good = length > 0.0 and u[0] * v[0] + u[1] * v[1] > 0.0 and min(chord[0] * u[0] + chord[1] * u[1], chord[0] * v[0] + chord[1] * v[1]) > 0.5 * length
            if good:
                for k in range(1, 8):
                    q = at(t0 + (t1 - t0) * k / 8.0)
                    if min(_off_piece(q, piece) for piece in pieces) > close:
                        good = False
                        break
        if good or depth >= 7:
            for piece in (pieces or [(a, b, None, 0.0)]):
                if piece[2] is not None:
                    arcs.append(piece)
                if piece[1] != p3:
                    loop.append(piece[1])
            return
        mid = 0.5 * (t0 + t1)
        fit(t0, mid, depth + 1)
        if loop and loop[-1] != at(mid):
            loop.append(at(mid))
        fit(mid, t1, depth + 1)

    fit(0.0, 1.0, 0)


def _biarc(p0, u, p1, v, size):
    ''' Two arcs from p0, leaving along u, to p1, arriving along v, that meet with one direction: [(a, b, centre, radius), ...], a straight piece with centre None.  None
        when there is no such pair '''
    c = (p1[0] - p0[0], p1[1] - p0[1])
    cc = c[0] * c[0] + c[1] * c[1]
    if cc <= 0.0:
        return None
    along = c[0] * (u[0] + v[0]) + c[1] * (u[1] + v[1])
    bend = 2.0 * (1.0 - (u[0] * v[0] + u[1] * v[1]))
    if bend > 1e-12:
        d = (-along + math.sqrt(along * along + bend * cc)) / bend
    else:
        ahead = c[0] * u[0] + c[1] * u[1]
        if ahead <= 1e-12 * size:
            return None
        d = cc / (4.0 * ahead)
    if not d > 0.0:
        return None
    join = (0.5 * (p0[0] + d * u[0] + p1[0] - d * v[0]), 0.5 * (p0[1] + d * u[1] + p1[1] - d * v[1]))

    def arc(start, direction, a, b, other):
        e = (other[0] - start[0], other[1] - start[1])
        k = e[1] * direction[0] - e[0] * direction[1]
        if abs(k) <= 4e-7 * size:          # (it leaves its chord by less than anything drawn: straight)
            return (a, b, None, 0.0)
        radius = (e[0] * e[0] + e[1] * e[1]) / (2.0 * k)
        centre = (start[0] - direction[1] * radius, start[1] + direction[0] * radius)
        return (a, b, centre, abs(radius))

    return [arc(p0, u, p0, join, join), arc(p1, v, join, p1, join)]


def _off_piece(q, piece):
    ''' How far the point q is from the arc or straight piece (numbers) '''
    a, b, c, r = piece
    if c is None:
        e = (b[0] - a[0], b[1] - a[1])
        ee = e[0] * e[0] + e[1] * e[1]
        h = max(0.0, min(1.0, ((q[0] - a[0]) * e[0] + (q[1] - a[1]) * e[1]) / ee)) if ee > 0.0 else 0.0
        return math.hypot(q[0] - a[0] - h * e[0], q[1] - a[1] - h * e[1])
    e1, e2, w = (a[0] - c[0], a[1] - c[1]), (b[0] - c[0], b[1] - c[1]), (q[0] - c[0], q[1] - c[1])
    turn = 1.0 if e1[0] * e2[1] - e1[1] * e2[0] >= 0.0 else -1.0
    if turn * (e1[0] * w[1] - e1[1] * w[0]) >= 0.0 and turn * (w[0] * e2[1] - w[1] * e2[0]) >= 0.0:
        return abs(math.hypot(w[0], w[1]) - r)
    return min(math.hypot(q[0] - a[0], q[1] - a[1]), math.hypot(q[0] - b[0], q[1] - b[1]))


def _segment(coords, a, b):
    ''' The distance, squared, from the point (the expressions `coords`) to the segment from `a` to `b` (numbers), with what the sign of a polygon needs: the
        vector from `a` to the point and its dot product with the segment.  None for a segment that is a point '''
    e = [bj - aj for aj, bj in zip(a, b)]
    ee = sum(c * c for c in e)
    if ee < 1e-18:
        return None
    p = [c + (-aj) for c, aj in zip(coords, a)]
    dot = None
    for pj, ej in zip(p, e):
        if abs(ej) > 1e-15:
            term = pj * ej
            dot = term if dot is None else dot + term
    h = (dot * (1.0 / ee)).max(0.0).min(1.0)
    d2 = None
    for pj, ej in zip(p, e):
        q = pj + h * (-ej) if abs(ej) > 1e-15 else pj
        term = q.square()
        d2 = term if d2 is None else d2 + term
    return d2, p, dot, e


def polyline_field(vertices, closed):
    ''' The distance to the straight pieces between the vertices (x, y, z): the least of the distances to the pieces, then one square root '''
    n = len(vertices)
    coords = (Shape.X(), Shape.Y(), Shape.Z())
    best = None
    for i in range(n if closed and n > 2 else n - 1):
        got = _segment(coords, vertices[i], vertices[(i + 1) % n])
        if got is not None:
            best = got[0] if best is None else best.min(got[0])
    if best is None:
        return Shape.wrap(1e9) if n == 0 else (Shape.X() + (-vertices[0][0])).square().__add__((Shape.Y() + (-vertices[0][1])).square()).__add__((Shape.Z() + (-vertices[0][2])).square()).sqrt()
    return best.sqrt()


def _triangulate(pts):
    ''' The polygon `pts` (a list of (s, t), no repeated point) cut into triangles, as triples of indices in counter-clockwise order, by cutting off ears; None when
        it cannot be (an outline that crosses itself) '''
    n = len(pts)
    area = sum(pts[i][0] * pts[(i + 1) % n][1] - pts[(i + 1) % n][0] * pts[i][1] for i in range(n))
    if abs(area) < 1e-18:
        return None
    ring = list(range(n)) if area > 0 else list(range(n - 1, -1, -1))
    scale = max(max(p[0] for p in pts) - min(p[0] for p in pts), max(p[1] for p in pts) - min(p[1] for p in pts), 1e-12)
    tiny = 1e-12 * scale * scale

    def turn(a, b, c):
        return (pts[b][0] - pts[a][0]) * (pts[c][1] - pts[b][1]) - (pts[b][1] - pts[a][1]) * (pts[c][0] - pts[b][0])

    def inside(q, a, b, c):
        # (on the boundary counts as inside: an ear must not have another corner on it)
        return turn(a, b, q) >= -tiny and turn(b, c, q) >= -tiny and turn(c, a, q) >= -tiny

    triangles = []
    k = 0
    stuck = 0
    while len(ring) > 3:
        m = len(ring)
        k %= m
        a, b, c = ring[k - 1], ring[k], ring[(k + 1) % m]
        ear = turn(a, b, c) > tiny
        if ear:
            for q in ring:
                if q not in (a, b, c) and inside(q, a, b, c) and pts[q] not in (pts[a], pts[b], pts[c]):
                    ear = False
                    break
        if ear:
            triangles.append((a, b, c))
            ring.pop(k)
            stuck = 0
        else:
            k += 1
            stuck += 1
            if stuck > m:
                return None
    if turn(*ring) <= tiny:
        return None
    triangles.append(tuple(ring))
    return triangles


def _arc_squared(s, t, arc):
    ''' The distance, squared, from the point (s, t) -- expressions -- to a circular arc: (a, b, centre, radius), the short way round from a to b, in the same coordinates.
        Exact: within the wedge between the two radii it is the distance to the circle, outside it the distance to the nearer end.  (Outside the wedge the circle's distance is
        made large, so that the least of the three is the right one: it is not a distance there, and it is never the least.) '''
    a, b, c, r = arc
    wx, wy = s + (-c[0]), t + (-c[1])
    e1 = (a[0] - c[0], a[1] - c[1])
    e2 = (b[0] - c[0], b[1] - c[1])
    turn = 1.0 if e1[0] * e2[1] - e1[1] * e2[0] >= 0.0 else -1.0
    across1 = (wy * e1[0] + wx * (-e1[1])) * turn                 # (e1 x w, turned the way the arc turns: not negative on the arc's side of the first radius)
    across2 = (wx * e2[1] + wy * (-e2[0])) * turn                 # (w x e2)
    outside = (across1.min(across2) * -1.0).max(0.0)               # (how far it is outside the wedge: 0 inside it)
    body = ((wx.square() + wy.square()).sqrt() + (-r)).square() + outside * 1000.0
    end_a = (s + (-a[0])).square() + (t + (-a[1])).square()
    end_b = (s + (-b[0])).square() + (t + (-b[1])).square()
    return end_a.min(end_b).min(body)


def _arc_sign(s, t, arc):
    ''' -1 inside the circular segment between the chord of the arc and the arc, +1 outside it (0 on its edge): the side of the outline flips there '''
    a, b, c, r = arc
    mx, my = 0.5 * (a[0] + b[0]), 0.5 * (a[1] + b[1])
    nx, ny = c[0] - mx, c[1] - my
    length = math.hypot(nx, ny)
    if length < 1e-300:
        return None
    nx, ny = nx / length, ny / length
    side = s * nx + t * ny + (-(mx * nx + my * ny))                # (negative on the far side of the chord from the centre: where the arc bulges)
    disc = (s + (-c[0])).square() + (t + (-c[1])).square()
    return (disc.sqrt() + (-r)).max(side).compare(0.0)


def polygon_field(loop, frame, arcs=None):
    ''' The signed distance to the polygon whose corners are `loop` (s, t) -- negative inside, in the plane of `frame` (origin, u, v: s and t are the
        coordinates along u and v), or in x and y when there is none.  An exact distance, concave outlines too.

        `arcs`: round corners, (a, b, centre, radius) in the same coordinates, each the short way round from a to b; `loop` then has the chord from a to b as an edge
        in place of each of them (see `fillets`).  The distance is to the arc, exact (the chord is not an edge of the outline), and the side of the outline is that of the
        polygon of the chords turned over inside every circular segment between a chord and its arc: a segment that bulges out of the polygon is added to it, one that bulges
        into it is cut out.

        Made the way a vector renderer measures a polygon, of two parts, both a plain `min` over small pieces so that the renderer drops the pieces that are far
        from where it looks (a polygon of a hundred edges costs what the few pieces near the point cost):
        - how far: the least of the distances to the edges;
        - which side: the polygon is cut into triangles when the script runs, and a point is inside when it is inside one of them (a `min` over triangles of
          the `max` of three straight lines).  Across a cut a triangle goes a hair over, so that the cut itself is inside; the edges of the polygon are exact.
        An outline that crosses itself cannot be cut: its side is then the winding of the outline round the point (the sum of the angles each edge is seen
        under: a full turn inside, none outside) '''
    pts = []
    for q in loop:
        if not pts or abs(q[0] - pts[-1][0]) + abs(q[1] - pts[-1][1]) > 1e-12:
            pts.append((float(q[0]), float(q[1])))
    while len(pts) > 1 and abs(pts[0][0] - pts[-1][0]) + abs(pts[0][1] - pts[-1][1]) <= 1e-12:
        pts.pop()
    n = len(pts)
    if n == 0:
        return Shape.wrap(1e9)
    if frame is None:
        s, t = Shape.X(), Shape.Y()
    else:
        o, u, v = frame
        s = _linear_in(u, -sum(a * b for a, b in zip(o, u)))
        t = _linear_in(v, -sum(a * b for a, b in zip(o, v)))
    arcs = list(arcs or [])
    span0 = max(max(q[0] for q in pts) - min(q[0] for q in pts), max(q[1] for q in pts) - min(q[1] for q in pts), 1e-12)
    near = 1e-9 * span0

    def same(p, q):
        return abs(p[0] - q[0]) <= near and abs(p[1] - q[1]) <= near

    best = None
    for i in range(n if n > 2 else max(1, n - 1)):
        p, q = pts[i], pts[(i + 1) % n]
        # (the chord of an arc is no edge of the outline: the arc is)
        if any((same(p, arc[0]) and same(q, arc[1])) or (same(p, arc[1]) and same(q, arc[0])) for arc in arcs):
            continue
        got = _segment((s, t), p, q)
        if got is not None:
            best = got[0] if best is None else best.min(got[0])
    for arc in arcs:
        term = _arc_squared(s, t, arc)
        best = term if best is None else best.min(term)
    if best is None:
        best = (s + (-pts[0][0])).square() + (t + (-pts[0][1])).square()
    distance = best.sqrt()
    if n < 3:
        return distance
    triangles = _triangulate(pts)
    if triangles is None:
        flips = None
        for arc in arcs:
            sign = _arc_sign(s, t, arc)
            if sign is not None:
                flips = sign if flips is None else flips * sign
        turn = None
        for i in range(n):
            got = _segment((s, t), pts[i], pts[(i + 1) % n])
            if got is not None:
                d2, p, dot, e = got
                angle = (p[1] * e[0] + p[0] * (-e[1])).atan2((p[0].square() + p[1].square()) + (-1.0) * dot)
                turn = angle if turn is None else turn + angle
        out = distance * (turn.abs() * (-1.0 / math.pi) + 1.0)
        return out if flips is None else out * flips
    span = max(max(q[0] for q in pts) - min(q[0] for q in pts), max(q[1] for q in pts) - min(q[1] for q in pts))
    over = 1e-4 * span                  # (how far a triangle goes over a cut: far more than the rounding of a float, far less than anything that is drawn)
    inside = None
    for tri in triangles:
        lines = None
        for k in range(3):
            a, b = tri[k], tri[(k + 1) % 3]
            ex, ey = pts[b][0] - pts[a][0], pts[b][1] - pts[a][1]
            length = math.hypot(ex, ey)
            nx, ny = ey / length, -ex / length
            cut = (a - b) % n not in (1, n - 1)         # (the two corners are not neighbours in the polygon: the edge is a cut)
            line = s * nx + t * ny + (-(pts[a][0] * nx + pts[a][1] * ny) - (over if cut else 0.0))
            lines = line if lines is None else lines.max(line)
        # (a thin triangle whose cuts are moved out meets again far past its own tip: it ends where its longest edge does, and `over` beyond)
        (x0, y0), (x1, y1) = max(((pts[tri[k]], pts[tri[(k + 1) % 3]]) for k in range(3)), key=lambda edge: math.dist(edge[0], edge[1]))
        length = math.dist((x0, y0), (x1, y1))
        ux, uy = (x1 - x0) / length, (y1 - y0) / length
        lines = lines.max((s * ux + t * uy + (-0.5 * ((x0 + x1) * ux + (y0 + y1) * uy))).abs() + (-(0.5 * length + over)))
        inside = lines if inside is None else inside.min(lines)
    # (the circular segments: those that bulge out of the polygon of the chords are added to it, then those that bulge into it are cut out.  As a least and a greatest, not as signs
    # multiplied: two segments may lie over each other -- the two sides of a thin curved wall -- and a point on a chord is not on the outline)
    segments = [got for got in (_arc_segment(s, t, arc, pts, 1e-5 * span) for arc in arcs) if got is not None]
    for term, outwards in segments:
        if outwards:
            inside = inside.min(term)
    for term, outwards in segments:
        if not outwards:
            inside = inside.max(term * -1.0)
    return distance * inside.compare(0.0)


def _arc_segment(s, t, arc, pts, over):
    ''' The circular segment between an arc and its chord: (an expression that is negative inside it -- it goes `over` past the chord, so that the chord itself is inside -- and
        whether it bulges out of the polygon `pts`), or None for an arc that is its chord '''
    a, b, c, r = arc
    mx, my = 0.5 * (a[0] + b[0]), 0.5 * (a[1] + b[1])
    nx, ny = c[0] - mx, c[1] - my
    length = math.hypot(nx, ny)
    if length < 1e-300:
        return None
    nx, ny = nx / length, ny / length
    side = s * nx + t * ny + (-(mx * nx + my * ny))                # (negative on the far side of the chord from the centre: where the arc bulges)
    disc = (s + (-c[0])).square() + (t + (-c[1])).square()
    term = (disc.sqrt() + (-r)).max(side + (-over))
    qx, qy = mx - nx * over * 0.01, my - ny * over * 0.01          # (just past the chord, where the arc is: inside the polygon means the segment bulges into it)
    within = False
    for i in range(len(pts)):
        (x0, y0), (x1, y1) = pts[i], pts[(i + 1) % len(pts)]
        if (y0 > qy) != (y1 > qy) and qx < x0 + (qy - y0) * (x1 - x0) / (y1 - y0):
            within = not within
    return term, not within


def _linear_in(n, off):
    ''' n . (x, y, z) + off, of as few operations as it can be '''
    terms = None
    for axis, c in zip((Shape.X(), Shape.Y(), Shape.Z()), n):
        if abs(c) < 1e-15:
            continue
        term = axis * c
        terms = term if terms is None else terms + term
    if terms is None:
        return Shape.wrap(off)
    return terms + off if abs(off) > 1e-15 else terms


def _make(points, default, closed):
    items = expand_points(points)
    ctrls = controls(items, smooth_default=default)         # (the line's default: whether a point that says nothing is a spline point -- its gizmo ring is then its scale, and its influence is its own number)
    mark(ctrls, default, 'curve')
    if len(ctrls) < 2:
        out = owned(Shape.wrap(1e9), Curve)
        out.vertices, out._owners = [], []
    else:
        verts, owners = trace(ctrls, default, closed)
        out = owned(polyline_field(verts, closed), Curve)
        out.vertices, out._owners = verts, owners
    out.points, out.smooth = items, bool(default)
    out._ctrls = ctrls
    viewport_data(out, ctrls, default, closed)
    return out


def polyline(points, closed=False):
    ''' A set of lines: straight pieces through the points, in the order given, a corner at each (a point can say it is a spline point: `point(..., smooth=True)`),
        joined from the last point back to the first when `closed`.  As a field it is the distance to the lines '''
    return _make(points, False, closed)


def spline(points, closed=False):
    ''' A smooth curve through the points, in the order given (a point can say it is a corner: `point(..., smooth=False)`), joined from the last point back to the first
        when `closed`.  It leaves each point in the direction the rotation of its gizmo says (no rotation: from the neighbouring points).  As a field it is the
        distance to the curve '''
    return _make(points, True, closed)


polyline._makes_no_gizmo = True
spline._makes_no_gizmo = True
polyline._makes_outline_gizmo = True
spline._makes_outline_gizmo = True
polyline._list_params = {'points': ['point']}
spline._list_params = {'points': ['point']}
