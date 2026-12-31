'''
A 2D shape from points or from a closed curve: `profile`.

    a = point(position=(0, 0, 0))
    b = point(position=(40, 0, 0))
    c = point(position=(40, 20, 0))
    d = point(position=(0, 20, 0), smooth=True)
    plate = profile([a, b, c, d])                # the face the points enclose; hard edges unless a point says smooth=True
    round = profile([a, b, c, d], smooth=True)   # ...or every point a spline, but where a point says smooth=False
    outline = spline([a, b, c, d], closed=True)
    plate = profile(outline)                     # the same, from a curve
    body = extrude(plate, 0, 5)                 # a solid: the face pulled 5 along its normal

The points are ordinary points (`point(position=(x, y, z))`, dragged with their gizmo): any number of them, joined in the order they are given and closed (the last to
the first).  The shape lies in the PLANE through the first three points (the first that is not on a line with the first two); every other point is
projected onto that plane, so a profile is made whatever the points are.  A tuple of three numbers stands for a point too.

Each point is a corner (a hard edge: straight to its neighbours) or a spline point (the outline is a smooth curve through it) -- see `spline`, which makes the
outline.  `smooth=` of the profile says which a point is that does not say itself (False, a hard edge, by default); `point(..., smooth=True)` says it for
that point -- FielDes toggles it when you double-click the point.  The ROTATION of a spline point -- its gizmo's rotate numbers, which a point has no other use
for -- turns the direction in which the outline leaves it.

A profile is drawn from the numbers its points have, natively, while you drag them.  Its field (for `extrude`, `offset`, analyses ...) is plain math, made
when the script runs: the signed distance to the outline -- the distance to the nearest edge, with the side taken from that nearest edge or corner alone, so
the renderer drops the edges that are far from where it looks.

This Source Code Form is subject to the terms of the Mozilla Public
License, v. 2.0. If a copy of the MPL was not distributed with this file,
You can obtain one at http://mozilla.org/MPL/2.0/.
'''
import ctypes
import functools
import math

from fieldes.ffi import lib
from fieldes.shape import Shape
from fieldes.stdlib import curves as C
from fieldes.stdlib.shapes import with_sizing


def _native(out):
    ''' THE FIELD OF A PATH EXTRUDE AND OF AN EXTRUDE: the same shape, whose tree is the exact distance field of the triangles of the mesh that the viewport draws it from, as
        the field of a body of points is (morph._native_field) -- not the expression of the sweep or of the prism, which took minutes to mesh.  The application makes the mesh from the numbers the script has now (the host function
        native_field, Interpreter::nativeField); outside the application, or when the shape has no description of a sweep or a prism, the shape is returned as it is.  Everything the shape knows about itself goes with it '''
    if not (getattr(out, '_sweep_ppos', None) or getattr(out, '_prism_pos', None)):
        return out
    try:
        import _fieldes_host as host
        make = getattr(host, 'native_field', None)
    except ImportError:
        return out
    if make is None:
        return out
    try:
        handle = make(out)
    except Exception:
        return out
    if not handle:
        return out
    native = Shape(handle)
    for name, value in list(vars(out).items()):
        if name != 'ptr':
            setattr(native, name, value)
    return native

__all__ = ['profile', 'Profile', 'extrude', 'path_extrude']


class Profile(Shape):
    ''' A 2D shape made of points (see `profile`).  .points are the points it was made from, .plane the plane it lies in -- (origin, u, v), three numbers each --
        .smooth the default of its points, .profile2d the same field in the coordinates of its plane (x along u, y along v) '''
    _kind = 'profile'
    _no_gizmo = True                # (no placement arguments of its own: its points have the numbers, and the viewport shares them -- View::groupGizmo -- to move, turn and scale it)
    _outline_gizmo = True           # (the model tree's gizmo button says when that shared gizmo is shown: off until said otherwise)

    def _remake(self, points, improper=False):
        ''' The same outline through other points (the images of its points in a symmetry: see symmetries.symmetry_images) -- the other way round for a mirror image, which turns
            the way round: reversed, it faces as this one does '''
        return profile(points[::-1] if improper else points, smooth=self.smooth, radius=getattr(self, 'radius', 0), sizing=getattr(self, '_sizing', None))

    def _display(self):
        # What the viewport draws is the face of the outline, made natively from the points' numbers: no field is needed for that, so none is made
        out = C.owned(Shape.wrap(1.0))
        for name, v in self.__dict__.items():
            if name != 'ptr':
                out.__dict__[name] = v
        out._kind = 'profile'
        out._profile_face = True
        out._displayed_from = self          # (the face has a tree of its own: the copies of this profile in a symmetry name the profile's, see Shape::offScreen)
        return C.with_image_dots(self, out)


class SurfaceProfile(Shape):
    ''' A 2D shape made from a surface (see `profile`): the outline of the surface in its plane, holes included.  .plane the plane it lies in -- (origin, u, v), three
        numbers each, u x v the way the surface faces --, .profile2d the same field in the coordinates of that plane, .flat whether the surface is flat (it is projected
        onto the plane when it is not), .away how far the surface is from the plane at most, .loops the outline as [(polygon, hole)] with the points as (s, t) '''
    _kind = 'profile'
    _no_gizmo = True                # (it follows the part it was picked on)

    def _display(self):
        # Drawn from its field, as any 2D shape is, in its plane
        out = C.owned(self)
        for name, v in self.__dict__.items():
            if name != 'ptr':
                out.__dict__[name] = v
        out._kind = 'profile'
        out._flat2d = True
        o, u, v = self.plane
        out._flat_frame = tuple(tuple(Shape.wrap(float(c)) for c in axis) for axis in (o, u, v))
        return out


@functools.lru_cache(maxsize=64)
def _polygon_field_of(loop, frame, arcs):
    return C.polygon_field(list(loop), frame, list(arcs))


def _polygon_field(loop, frame, arcs=None):
    ''' The field of an outline of numbers.  The same outline is the same field, so it is made once and the script that runs again -- at every node put down, every point added -- takes it
        from where it was made: the thousands of operations of a profile's distance field were more than half of a run '''
    try:
        key = (tuple((float(q[0]), float(q[1])) for q in loop),
               None if frame is None else tuple(tuple(float(c) for c in axis) for axis in frame),
               tuple((tuple(float(c) for c in a), tuple(float(c) for c in b), tuple(float(c) for c in m), float(r)) for a, b, m, r in (arcs or [])))
    except (TypeError, ValueError):
        return C.owned(C.polygon_field(loop, frame, arcs))
    return C.owned(_polygon_field_of(*key))


def _from_surface(selection):
    ''' The 2D shape a surface picked on a part makes (see `profile`) '''
    from fieldes.stdlib import surface_profile
    plane, loops, flat, away = surface_profile.outline_of(selection)

    def field(frame):
        out = None
        for polygon, hole in loops:
            if hole:
                continue
            part = C.polygon_field(polygon, frame)
            out = part if out is None else out.min(part)
        for polygon, hole in loops:
            if hole:
                out = out.max(C.polygon_field(polygon, frame) * -1.0)          # (what is inside a hole is outside)
        return out

    made = C.owned(field(plane), SurfaceProfile)          # (the field is held for the whole call: see curves.owned)
    made.plane, made.profile2d, made.flat, made.away, made.loops = plane, C.owned(field(None)), flat, away, loops
    made.surface = selection
    o, u, v = plane
    made._outline_box = _box_of_points([tuple(o[k] + s * u[k] + t * v[k] for k in range(3)) for polygon, hole in loops if not hole for s, t in polygon])
    flat = [(s, t) for polygon, hole in loops if not hole for s, t in polygon]
    if flat:
        made._centre2d = (0.5 * (min(s for s, t in flat) + max(s for s, t in flat)), 0.5 * (min(t for s, t in flat) + max(t for s, t in flat)))
    made._no_handles = True                  # (no faces of its own to pull: it is made from the surface)
    if not flat:
        print('profile: the surface is not flat (it is up to %.3g mm from the plane through its middle): its outline is projected onto that plane, along the way it '
              'faces on average' % away)
    return made


def profile(source, smooth=False, radius=0, sizing=None):
    ''' The 2D shape the points of `source` enclose -- a list of points, or a curve -- as a closed outline through them in the order given, in the plane
        through the first three of them (the others are projected onto it).  `smooth` is what a point is that does not say (point(..., smooth=True) or
        smooth=False): False, a corner (a hard edge: the default), or True, a spline point.  A spline point leaves in the direction the rotation of its gizmo
        says (no rotation: from its neighbours).  A point can also be a ROUND corner, `point(..., radius=r)`: an exact arc of radius r, tangent to both edges, takes the place
        of the corner (the point stays where the two edges would meet; the scale of its gizmo multiplies the radius; where the arc would run into the next one or past the next
        point the radius is made smaller, and a square whose four corners ask for half its side is a circle).  `radius` is what a corner is that does not say, 0 (a hard
        corner) by default.  With fewer than three points, or all on a line, it is empty.

        `source` can also be a SURFACE picked on a part (`select_surface`): the 2D shape of its outline -- the outline of the face, holes included, in the plane
        of the face (exact for a flat face), or, for a surface that is not flat, of its projection onto the plane through its middle, along the way it faces on
        average.  It is made from the surface and moves with it: it has no points of its own to drag.

        `sizing` ('scale' or 'offset'; None: scale) is how a sweep along a path (`path_extrude`) sizes this shape where the points of the path are thicker or thinner:
        'scale' multiplies the whole of it, so a U stays a U at every size; 'offset' moves its outline in or out, so that a thinner section lies inside a thicker one, and a notch
        narrows as the size grows.  The shape alone says it: a sweep has no argument for it (see `with_sizing`) '''
    from fieldes.stdlib.selection import SurfaceSelection
    if isinstance(source, SurfaceSelection):
        return with_sizing(_from_surface(source), sizing)
    if isinstance(source, C.Curve):
        items = list(source.points)
        smooth = bool(smooth) or source.smooth          # (a curve that is a spline is a spline as the outline too)
    else:
        items = C.expand_points(source)
    smooth = bool(smooth)
    if C.value_of(radius) < 0:
        raise ValueError('profile(..., radius=%g): a radius is not negative (0 is a hard corner)' % C.value_of(radius))
    ctrls = C.controls(items, rounds=True, radius_default=radius, smooth_default=smooth)
    C.mark(ctrls, smooth, 'profile')
    plane = C.plane_of(ctrls)
    if plane is None:
        out = C.owned(Shape.wrap(1e9), Profile)
        out.vertices, out._owners, out.plane, out.profile2d = [], [], None, out
    else:
        o, u, v = plane
        normal = C.cross(u, v)
        # (the rotation of a point of a profile is one angle, about the normal of its plane.)  The outline as it is drawn has every arc cut into pieces; the field is made on the
        # outline with every arc as its chord and the arcs themselves, which are exact
        verts, owners = C.trace(ctrls, smooth, True, normal=normal)
        loop = [(C.dot(C.sub(p, o), u), C.dot(C.sub(p, o), v)) for p in verts]

        # The field is made in coordinates measured from the origin of space along u and v, not from the first point of the profile: the same shape, but a wall that stands at x = 12 is
        # `x - 12 = 0` there and `x = 12` here -- and the first one, turned by a gizmo or a symmetry, was meshed with teeth along its walls (a quarter turn of a solid made of it, the
        # kernel's mesher: +11 % of surface), the second is meshed exactly, as a box is
        def placed(p):
            return (C.dot(p, u), C.dot(p, v))

        if any(c.smooth(smooth) for c in ctrls):
            # (a spline is not measured to on the straight pieces it is drawn with, they would be flat faces of the field: see curves.smooth_outline)
            from_origin, arcs_origin = C.smooth_outline(ctrls, smooth, True, normal, placed)
        else:
            rounded = [c for c in ctrls if c.rounded]
            chord = C.trace(ctrls, smooth, True, normal=normal, arc_pieces=0)[0] if rounded else verts
            arcs3 = C.fillets(ctrls, smooth, True, normal=normal) if rounded else []
            from_origin = [placed(p) for p in chord]
            arcs_origin = [tuple(placed(p) for p in (a, b, c)) + (r,) for _i, a, b, c, r in arcs3]
        shift = placed(o)
        loop_chord = [(s - shift[0], t - shift[1]) for s, t in from_origin]
        arcs_loop = [tuple((q[0] - shift[0], q[1] - shift[1]) for q in arc[:3]) + (arc[3],) for arc in arcs_origin]
        field = _polygon_field(from_origin, ((0.0, 0.0, 0.0), u, v), arcs_origin)
        out = Profile(lib.libfive_tree_copy(field.ptr))
        out.plane = plane
        out.profile2d = _polygon_field(loop_chord, None, arcs_loop)
        out.vertices, out._owners = verts, owners
        out._outline_box = _box_of_points(verts)
        # (the middle of the box of the outline, in the plane's own coordinates: where a sweep puts the path -- through the middle of the profile, not through its first point)
        out._centre2d = (0.5 * (min(x for x, y in loop) + max(x for x, y in loop)), 0.5 * (min(y for x, y in loop) + max(y for x, y in loop)))
    out.points, out.smooth, out.radius = items, smooth, radius
    out._ctrls = ctrls
    C.viewport_data(out, ctrls, smooth, True)
    return with_sizing(out, sizing)


profile._makes_no_gizmo = True
profile._makes_outline_gizmo = True


def _box_of_points(points):
    ''' The box that holds these points (3D numbers), or None when there are none '''
    pts = [tuple(float(c) for c in p) for p in points]
    if not pts:
        return None
    return tuple(min(p[k] for p in pts) for k in range(3)), tuple(max(p[k] for p in pts) for k in range(3))


def _linear(n, off):
    ''' The field n . (x, y, z) + off: a plane's distance, made of as few operations as it can be (no subtraction of a bare number: FielDes would offer that
        number as a handle) '''
    terms = None
    for axis, c in zip((Shape.X(), Shape.Y(), Shape.Z()), n):
        if abs(c) < 1e-15:
            continue
        t = axis * c
        terms = t if terms is None else terms + t
    if terms is None:
        return Shape.wrap(off)
    return terms + off if abs(off) > 1e-15 else terms


def _dome_scale(past, depth):
    ''' How much of its size the profile keeps at a distance `past` (a field: 0 or less before the plane of the end of a path) beyond that plane, in a dome of the given depth: sqrt(1 - (s / D)^2), a quarter of
        an ellipse, 1 up to the plane and 0 at the depth '''
    t = past.max(0.0) / depth
    return (t * t * -1.0 + 1.0).max(0.0).sqrt()


def _dome_erosion(past, depth):
    ''' How far the outline of the section is moved in at a distance `past` (a field: 0 or less before the plane of the end of a path) beyond that plane, in a dome of the given depth: a quarter of a
        circle, depth - sqrt(depth^2 - s^2): 0 up to the plane, and the whole depth at the tip, where the widest circle the section holds is gone (the depth is that circle's radius at the node) '''
    t = past.max(0.0)
    return (t * t * -1.0 + depth * depth).max(1e-9).sqrt() * -1.0 + depth


def extrude(shape, a, b):
    ''' A 2D shape pulled into a solid: the part of space between the distances `a` and `b` from its plane, along the plane's normal (the plane is
        z = 0 for the shapes that lie there -- a circle, a rectangle -- so that is zmin and zmax; the plane of a profile is the plane of its points,
        and the normal is the direction u x v of that plane).  `extrude(circle(5), 0, 10)` is a cylinder 10 tall '''
    shape = Shape.wrap(shape)
    plane = getattr(shape, 'plane', None)
    # (a circle, a rectangle ... that its gizmo turned or lifted is extruded from its own face, along the way it faces: it was extruded along z from z = 0, wherever the face was)
    held = getattr(shape, '_flat_frame', None) if plane is None else None
    if held is not None:
        o, u, v = (tuple(float(C.value_of(c)) for c in axis) for axis in held)
        across = C.cross(u, v)
        length = sum(c * c for c in across) ** 0.5
        across = tuple(c / length for c in across)
        w = _linear(across, -C.dot(across, o))
    elif plane is None:
        w = Shape.Z()
    else:
        o, u, v = plane
        n = C.cross(u, v)
        k = 2
        if abs(n[1]) > abs(n[k]) + 1e-9:
            k = 1
        if abs(n[0]) > abs(n[k]) + 1e-9:
            k = 0
        if n[k] < 0:
            n = tuple(-c for c in n)
        w = _linear(n, -C.dot(n, o))
    body = shape.max(Shape.wrap(a) - w).max(w - Shape.wrap(b))
    out = Shape(lib.libfive_tree_copy(body.ptr))
    # The box of the solid is known: the box of the outline of the face (what it is made from), carried along the normal from a to b.  It is not
    # searched for -- a search does not come to an end for a face with a curved outline -- so that the render region can hold the solid
    box = getattr(shape, '_outline_box', None)
    if box is not None and plane is not None:
        try:
            from fieldes.stdlib.handles import _var_numbers
            nums = _var_numbers([a, b])
        except Exception:
            nums = None
        if nums is not None:
            da, db = nums
            out._bounds = (tuple(box[0][k] + min(da * n[k], db * n[k]) for k in range(3)),
                           tuple(box[1][k] + max(da * n[k], db * n[k]) for k in range(3)))
    # A 2D shape that lies in the plane z = 0 (`plane` is None: a circle, a rectangle ...) has the box of its own outline (`_bounds`: its sides, the numbers of its handles, and of its gizmo when it
    # is placed); the box of its extrusion is that box carried along z from a to b.  Without it the box is searched for, and the search for a shape that a gizmo has placed does not come to an
    # end (the box touches the region it looks in): the render region did not grow for the extrusion and cut it off at its top -- a square of 5 extruded to 5 stood 1 high in the viewport
    if held is not None:
        # (the box of the face as it was made, carried by its frame, from a to b along the way it faces)
        source = shape
        while getattr(source, '_flat_frame', None) is not None and getattr(source, '_placed_parts', None):
            source = source._placed_parts[0]
        flat = getattr(source, '_bounds', None)
        try:
            from fieldes.stdlib.handles import _var_numbers
            nums = _var_numbers([a, b])
        except Exception:
            nums = None
        if flat and nums is not None:
            corners = [[o[k] + x * u[k] + y * v[k] + d * across[k] for k in range(3)] for x in (float(flat[0][0]), float(flat[1][0])) for y in (float(flat[0][1]), float(flat[1][1])) for d in nums]
            out._bounds = (tuple(min(c[k] for c in corners) for k in range(3)), tuple(max(c[k] for c in corners) for k in range(3)))
    if plane is None and held is None and getattr(out, '_bounds', None) is None:
        flat = getattr(shape, '_bounds', None)
        if flat and abs(float(flat[0][2])) < 1e-9 and abs(float(flat[1][2])) < 1e-9:
            try:
                from fieldes.stdlib.handles import _var_numbers
                nums = _var_numbers([a, b])
            except Exception:
                nums = None
            if nums is not None:
                out._bounds = ((float(flat[0][0]), float(flat[0][1]), min(nums)), (float(flat[1][0]), float(flat[1][1]), max(nums)))
                if getattr(shape, '_bounds_loose', False):
                    out._bounds_loose = True
    # A straight extrusion of a profile of points is a PRISM: the viewport draws it from the numbers of the points and of a and b at every render -- as it draws the face of
    # the profile -- so that it follows a point while the point is dragged, with no script run and no field meshed.  `_prism_guard` are the numbers (var()s) that must still
    # be what they were for the shape to be nothing but that prism: handles() and the placement add theirs (a pulled face, a placed shape make it something else)
    if getattr(shape, '_ctrl_pos', None) and plane is not None and getattr(shape, '_profile_face', None) is None and isinstance(shape, Profile):
        out._prism_pos = shape._ctrl_pos
        out._prism_rot = shape._ctrl_rot
        out._prism_flag = shape._ctrl_flag
        out._prism_scale = shape._ctrl_scale
        out._prism_influence = shape._ctrl_influence
        out._prism_radius = shape._ctrl_radius
        out._prism_default = shape._ctrl_default
        out._prism_a = Shape.wrap(a)
        out._prism_b = Shape.wrap(b)
        out._prism_guard = []
    # The handles of the extrusion of a shape that lies in a plane of its own (a profile of points) are its two ENDS -- a and b, the faces parallel to the shape: pulled, they are how long the
    # extrusion is -- and nothing else: what the tree of constants of such a field happens to hold (the numbers of its polygon, a plane through the origin) are not numbers anyone pulls.  Its
    # walls are the sides of the profile: pulled, they move the two points they are between (the viewport does that, from the points' own numbers), and the extrusion is made again of the
    # profile it was made of -- still the profile's, so it follows the points, and stays a prism that is drawn from their numbers while a or b is dragged
    if plane is not None and getattr(shape, '_ctrl_pos', None):
        try:
            from fieldes.stdlib.handles import _var_numbers
            ends = _var_numbers([a, b])
        except Exception:
            ends = None
        if ends is not None:
            out._handle_params = [float(x) for x in ends]
            out._handle_rebuild = lambda v: extrude(shape, v[0], v[1])
            out._handles_ends_only = True
    # A 2D shape that is made of numbers of its own (a rectangle's four sides, a circle's centre and radius, a polygon's sides) hands them on: the handles of its extrusion are those numbers, and then a and
    # b -- the sides of the 2D shape pulled as they are on the shape itself, and the two end faces for the length --, whatever the shape is, and the extrusion is made again of the shape made again of them
    # (what the kernel found to expose in the extrusion's tree was most of them for most shapes and none of them for a rectangle)
    params = getattr(shape, '_handle_params', None)
    rebuild = getattr(shape, '_handle_rebuild', None)
    if plane is None and params is not None and rebuild is not None and getattr(out, '_handle_params', None) is None:
        try:
            from fieldes.stdlib.handles import _var_numbers
            ends = _var_numbers([a, b])
        except Exception:
            ends = None
        if ends is not None:
            count = len(params)
            out._handle_params = [float(x) for x in params] + [float(x) for x in ends]
            out._handle_rebuild = lambda v: extrude(rebuild(list(v[:count])), v[count], v[count + 1])
    # A 2D shape that has numbers of its own already -- a handles() line and the placement arguments, written when it was selected -- is placed by them: they are in the field of its extrusion, and the sides of the
    # extrusion are pulled by the handles (a pull never changes a gizmo's numbers).  What they do not reach are the two ENDS, a and b: those are the numbers of the extrusion, handles(extrusion, [a, b]),
    # made again of the shape as it is (the same 2D shape, with its numbers)
    if plane is None and getattr(out, '_handle_params', None) is None and _has_handles_of_its_own(shape):
        try:
            from fieldes.stdlib.handles import _var_numbers
            ends = _var_numbers([a, b])
        except Exception:
            ends = None
        if ends is not None:
            out._handle_params = [float(x) for x in ends]
            out._handle_rebuild = lambda v: extrude(shape, v[0], v[1])
            out._handles_ends_only = True
    return _native(out)


def _has_handles_of_its_own(shape):
    ''' Whether a 2D shape was given numbers to pull its sides by (handles()): the shape that handles() made, or the one that its placement arguments placed after that '''
    for _ in range(8):
        if shape is None:
            return False
        if getattr(shape, '_pivot_shape', None) is not None:
            return True
        shape = getattr(shape, '_placed_from', None)
    return False


def _profile_at(profile, a, b, size=None, centre=None, grow=None):
    ''' The 2D shape as a field of two coordinates a and b (fields): where its own plane's origin is the point of the path and a, b run along its own two axes
        -- x and y for a shape in the plane z = 0, u and v for a profile.  `size` (a field, or None): how many times as big it is there -- the shape
        is looked at from 1 / size as far, and the distance it says is made as many times as long, so that it is still a distance.  `grow` (a number, with `size`): the outline is moved out by
        (size - 1) times it instead -- in where size is below 1 --, the section grown or thinned by an offset, not scaled (see `path_extrude(sizing='offset')`) '''
    profile = Shape.wrap(profile)
    inner = getattr(profile, 'profile2d', None)
    base = inner if inner is not None else profile
    # A profile is carried by the MIDDLE of its outline (the box of it), so that the path runs through the middle of what is swept, not along its first point; the
    # thickness of a point scales the profile about that middle too
    # (`centre`: the middle of the box of a shape in the plane z = 0 that is not a profile -- see path_extrude)
    cx, cy = centre if centre is not None else getattr(profile, '_centre2d', (0.0, 0.0))
    if size is None:
        return base.remap(a + cx if cx else a, b + cy if cy else b, Shape.wrap(0))
    if grow is not None:
        return base.remap(a + cx if cx else a, b + cy if cy else b, Shape.wrap(0)) - (size - 1.0) * grow
    return base.remap(a / size + cx if cx else a / size, b / size + cy if cy else b / size, Shape.wrap(0)) * size


def _transported(p0, p1, t0, t1, n0):
    ''' The normal at the next vertex, carried along from this one without turning about the path (the double reflection of Wang et al.): the places of
        the two vertices, their tangents, and the normal here '''
    v1 = C.sub(p1, p0)
    c1 = C.dot(v1, v1) + 1e-300
    rl = C.sub(n0, C.mul(v1, C.dot(v1, n0) * 2 / c1))
    tl = C.sub(t0, C.mul(v1, C.dot(v1, t0) * 2 / c1))
    v2 = C.sub(t1, tl)
    c2 = C.dot(v2, v2) + 1e-300
    return C.sub(rl, C.mul(v2, C.dot(v2, rl) * 2 / c2))


def _turned(v, t, cs, sn):
    ''' The vector `v` turned about the unit vector `t` by the angle whose cosine and sine are given (Rodrigues) '''
    return C.add(C.add(C.mul(v, cs), C.mul(C.cross(t, v), sn)), C.mul(t, C.dot(t, v) * (1.0 - cs)))


def _across_frame(bu, bv, t):
    ''' The two axes of a profile (`bu`, `bv`) turned the least that puts its plane across the direction `t`: (u, v) -- the same two when it is across already --, or None when the plane holds
        the direction (|n . t| below 0.1: nothing could be swept, the caller turns it another way).  The first section of a path extrude is this: the whole profile across the path, never
        its slanted shadow along it '''
    n = C.unit(C.cross(bu, bv))
    d = C.dot(n, t)
    if abs(d) < 0.1:
        return None
    if abs(d) >= 1.0 - 1e-9:
        return bu, bv
    target = t if d > 0 else C.mul(t, -1.0)
    axis = C.cross(n, target)
    s = math.sqrt(C.dot(axis, axis))
    axis = C.mul(axis, 1.0 / s)
    c = abs(d)

    def turn(v):
        return C.add(C.add(C.mul(v, c), C.mul(C.cross(axis, v), s)), C.mul(axis, C.dot(axis, v) * (1.0 - c)))
    return turn(bu), turn(bv)


@functools.lru_cache(maxsize=64)
def _inscribed_of(pts):
    n = len(pts)
    if n < 3:
        return 0.0, (0.0, 0.0)
    lox, hix = min(p[0] for p in pts), max(p[0] for p in pts)
    loy, hiy = min(p[1] for p in pts), max(p[1] for p in pts)

    def depth(x, y):
        inside = False
        best = 1e300
        for i in range(n):
            ax, ay = pts[i]
            bx, by = pts[(i + 1) % n]
            if (ay > y) != (by > y) and x < ax + (y - ay) * (bx - ax) / (by - ay):
                inside = not inside
            dx, dy = bx - ax, by - ay
            l2 = dx * dx + dy * dy
            t = max(0.0, min(1.0, ((x - ax) * dx + (y - ay) * dy) / l2)) if l2 > 0 else 0.0
            px, py = ax + t * dx - x, ay + t * dy - y
            d2 = px * px + py * py
            if d2 < best:
                best = d2
        d = math.sqrt(best)
        return d if inside else -d
    bx, by = 0.5 * (lox + hix), 0.5 * (loy + hiy)
    bd = depth(bx, by)
    cells = 24
    sx, sy = (hix - lox) / cells, (hiy - loy) / cells
    for i in range(cells):
        for j in range(cells):
            x, y = lox + (i + 0.5) * sx, loy + (j + 0.5) * sy
            d = depth(x, y)
            if d > bd:
                bd, bx, by = d, x, y
    wx, wy = sx, sy
    for _ in range(6):
        cx, cy = bx, by
        for i in range(-2, 3):
            for j in range(-2, 3):
                x, y = cx + i * wx * 0.5, cy + j * wy * 0.5
                d = depth(x, y)
                if d > bd:
                    bd, bx, by = d, x, y
        wx *= 0.5
        wy *= 0.5
    return (bd, (bx, by)) if bd > 0 else (0.0, (0.0, 0.0))


def _origin_inside(ring):
    ''' Is the middle of the box of an outline (the origin of `ring`, whose points are measured from it) inside the outline: false for a U, an L, a C.  Even-odd rule on the polygon '''
    pts = [(float(x), float(y)) for x, y in ring]
    inside = False
    for k in range(len(pts)):
        (x0, y0), (x1, y1) = pts[k], pts[(k + 1) % len(pts)]
        if (y0 > 0.0) != (y1 > 0.0) and 0.0 < x0 + (0.0 - y0) * (x1 - x0) / (y1 - y0):
            inside = not inside
    return inside


def _middle_outside(shape, middle):
    ''' Whether the point `middle` (x, y) of the plane z = 0 lies outside the 2D shape, asked of its own field: the hole of a ring.  False where the field cannot be read '''
    try:
        from fieldes.stdlib.fields import evaluate
        return float(evaluate(shape, [(float(middle[0]), float(middle[1]), 0.0)])[0]) > 0.0
    except Exception:
        return False


def _inscribed(points):
    ''' The widest circle that fits inside the closed outline `points` [(x, y)]: (its radius, its middle) -- found on a grid over the box of the outline, then narrowed in on (the viewport's
        Shape::sweepMesh does the same on the same outline, so that the field and the picture offset by the same amount); (0, ...) for an outline that holds none '''
    return _inscribed_of(tuple((round(float(x), 9), round(float(y), 9)) for x, y in points))


def _edt_squared(f):
    ''' The squared distance of every cell of a row to the nearest cell where `f` is 0 (`f` is a huge number at the others): the pass along one axis of the exact distance transform of
        Felzenszwalb and Huttenlocher '''
    n = len(f)
    inf = 1e30
    d = [0.0] * n
    v = [0] * n
    z = [0.0] * (n + 1)
    k = 0
    z[0], z[1] = -inf, inf
    for q in range(1, n):
        p = v[k]
        s = ((f[q] + q * q) - (f[p] + p * p)) / (2.0 * q - 2.0 * p)
        while s <= z[k]:
            k -= 1
            p = v[k]
            s = ((f[q] + q * q) - (f[p] + p * p)) / (2.0 * q - 2.0 * p)
        k += 1
        v[k] = q
        z[k] = s
        z[k + 1] = inf
    k = 0
    for q in range(n):
        while z[k + 1] < q:
            k += 1
        d[q] = (q - v[k]) ** 2 + f[v[k]]
    return d


def _widest_circle(shape, cells=160):
    ''' The radius of the widest circle a 2D shape holds, found from its own field: for a shape that has no outline of numbers to give (a ring, a difference of shapes), which an
        offset is measured by.  The field is sampled in the plane z = 0 on a grid over its box, and the distance of every cell inside it to the nearest cell outside it is worked out
        exactly: the radius is right to about a cell (a fiftieth of the box).  None where it cannot be found '''
    try:
        from fieldes.stdlib.fields import evaluate
        (x0, y0, _z0), (x1, y1, _z1) = shape._bounds
        side = max(x1 - x0, y1 - y0)
        if not (side > 0.0 and math.isfinite(side)):
            return None
        pad = 0.04 * side
        lo_x, lo_y = 0.5 * (x0 + x1) - 0.5 * side - pad, 0.5 * (y0 + y1) - 0.5 * side - pad
        h = (side + 2.0 * pad) / (cells - 1)
        values = evaluate(shape, [(lo_x + i * h, lo_y + j * h, 0.0) for j in range(cells) for i in range(cells)])
    except Exception:
        return None
    big = 1e12
    columns = [_edt_squared([big if values[j * cells + i] <= 0.0 else 0.0 for j in range(cells)]) for i in range(cells)]
    best = 0.0
    for j in range(cells):
        best = max(best, max(_edt_squared([columns[i][j] for i in range(cells)])))
    if not best > 0.0 or best >= big:
        return None
    return (math.sqrt(best) - 0.5) * h


def _size_slopes(sizes, reach, closed):
    ''' How fast the size changes AT each point of a path, per unit of length: for a size that runs through the sizes of the points as a smooth curve that never goes past them
        (a monotone cubic, Fritsch and Butland): the slope of a stretch where the sizes before and after the point change the same way, zero where the point is the top or the bottom of
        a bulge, and -- at the ends of an open path -- the slope of the stretch there.  Two points: the straight line between them '''
    m = len(sizes)
    stretches = [(sizes[(i + 1) % m] - sizes[i]) / reach[i] for i in range(len(reach))]
    out = []
    for i in range(m):
        if not closed and i == 0:
            out.append(stretches[0] if stretches else 0.0)
        elif not closed and i == m - 1:
            out.append(stretches[-1] if stretches else 0.0)
        else:
            before, after = (i - 1) % len(reach), i % len(reach)
            a, b = stretches[before], stretches[after]
            if a * b <= 0.0:
                out.append(0.0)
            else:
                h0, h1 = reach[before], reach[after]
                w0, w1 = 2.0 * h1 + h0, h1 + 2.0 * h0
                out.append((w0 + w1) / (w0 / a + w1 / b))
    return out


def _smooth_sizes(V, owners, sizes, closed):
    ''' The size of the section at every vertex of a path (a list).  The size at a point (`sizes`) is how thick the profile is there; between two points it runs along a smooth curve through the sizes -- a
        monotone cubic (Fritsch and Butland: it never goes past the sizes, a point thicker than both its neighbours is the top of a bulge, and the thickness changes direction at no point) -- in the
        LENGTH of the path between the points, not in the parameter of the spline, which runs fast where a point is big and left a step in the thickness where the sizes differ.  Two points, or sizes
        that are all alike: the straight line.  The viewport does the same (`Shape::sweepMesh`) '''
    n, m = len(V), len(sizes)
    arc = [0.0]
    for k in range(n if closed else n - 1):
        arc.append(arc[-1] + math.dist(V[k], V[(k + 1) % n]))
    at = {}
    for j, (i, t) in enumerate(owners):
        if t == 0.0 and i not in at:
            at[i] = j
    start, reach, by_arc = [], [], []
    for i in range(m if closed else m - 1):
        a = at.get(i)
        b = at.get(i + 1) if i + 1 < m else (n if closed else None)
        if a is None or b is None or b <= a:
            start.append(0.0)
            reach.append(1.0)
            by_arc.append(False)            # (a point that is no vertex of the path: the parameter of the spline stands for the length)
        else:
            start.append(arc[a])
            reach.append(max(arc[b] - arc[a], 1e-9))
            by_arc.append(True)
    slopes = _size_slopes(sizes, reach, closed)
    out = []
    for j, (i, t) in enumerate(owners):
        if not (closed or i + 1 < m):
            out.append(sizes[i])
            continue
        i1 = (i + 1) % m
        u = min(max((arc[j] - start[i]) / reach[i], 0.0), 1.0) if by_arc[i] else t
        h = reach[i]
        u2 = u * u
        u3 = u2 * u
        out.append((2 * u3 - 3 * u2 + 1) * sizes[i] + (u3 - 2 * u2 + u) * h * slopes[i] + (3 * u2 - 2 * u3) * sizes[i1] + (u3 - u2) * h * slopes[i1])
    return out


def _section_sizes(sizes, count, who):
    ''' The size of the section at each of `count` points of a path: `sizes` -- one number (or var()) for each point, not negative -- or 1 for each where none are given.  The list as it is
        given (numbers or expressions of var()s: what the viewport follows while a size is dragged) and as numbers now '''
    if sizes is None:
        return [Shape.wrap(1.0) for _ in range(count)], [1.0] * count
    if not isinstance(sizes, (list, tuple)) or len(sizes) != count:
        raise ValueError('%s: sizes is a list of %d numbers, one for each point of the path (1: the section as it is), not %r' % (who, count, sizes))
    exprs, values = [], []
    for k, v in enumerate(sizes):
        if isinstance(v, bool) or not isinstance(v, (int, float, Shape)):
            raise ValueError('%s: sizes[%d] is a number (or a var()), not %r' % (who, k, v))
        value = float(C.value_of(v)) if isinstance(v, Shape) else float(v)
        if not math.isfinite(value) or value < 0:
            raise ValueError('%s: sizes[%d] is a number that is not negative, not %r' % (who, k, v))
        exprs.append(Shape.wrap(v))
        values.append(value)
    return exprs, values


_IN_BLOCK = [0]         # (how many functions of a custom block or of a primitive of the user's own are running: see blocks._load -- a sweep they make is not linked to points of the script)

_RUNS_BACK = []         # (see run_back)


class run_back:
    ''' While this stands, a `path_extrude` makes a sweep whose ends at a node shared with other sweeps take NO part in its field: for each of its two ends, None (as usual) or the directions in which the other
        sweeps leave that node.  Such an end is no cap and no dome at the node: the side of the sweep is run straight back past the node to where it meets theirs, at the planes halfway between the directions.
        The drawing from the numbers of the points is not changed by this (the ends are as `ends` says); what makes the mesh that stays from that drawing does the same there '''

    def __init__(self, start=None, end=None):
        self.ends = (start, end)

    def __enter__(self):
        _RUNS_BACK.append(self.ends)
        return self

    def __exit__(self, *exc):
        _RUNS_BACK.pop()
        return False


def _in_its_own_plane(shape):
    ''' A 2D shape that was placed out of the plane z = 0: the same shape told in the coordinates (a, b) of the plane it lies in -- a flat shape,
        which is what a path extrude takes -- and the two unit axes of that plane '''
    o, u, v = (tuple(float(C.value_of(c)) for c in axis) for axis in shape._flat_frame)
    su, sv = math.sqrt(C.dot(u, u)) or 1.0, math.sqrt(C.dot(v, v)) or 1.0
    u, v = C.mul(u, 1.0 / su), C.mul(v, 1.0 / sv)
    x, y = Shape.X(), Shape.Y()
    flat = shape.remap(*[x * u[k] + y * v[k] + o[k] for k in range(3)])
    source = shape
    while getattr(source, '_flat_frame', None) is not None and getattr(source, '_placed_parts', None):
        source = source._placed_parts[0]                # (the shape as it was made, flat: the frame says where its x and y went)
    make = getattr(source, '_ring_points', None)
    if make is not None:
        flat._ring_points = lambda: [(Shape.wrap(p) * su, Shape.wrap(q) * sv) for p, q in make()]
    try:
        (x0, y0, _z0), (x1, y1, _z1) = source._bounds
        flat._bounds = ((x0 * su, y0 * sv, 0.0), (x1 * su, y1 * sv, 0.0))
    except Exception:
        pass
    return flat, (u, v)


def path_extrude(profile, path, twist=0, ends=None, across=False, sizes=None, cheap=False):
    ''' A 2D shape swept along a curve: the `profile` -- its own axes across the curve (x and y for a shape in the plane z = 0, the two axes of the plane of a profile) -- carried
        along `path`, turning with it, without twisting about it unless the points of the curve say so.
        THE PROFILE IS CARRIED ALONG THE PATH: the path is where it is drawn and is neither moved nor turned, the middle of the box of the shape's outline runs along it, and its
        first ring is the shape itself TURNED ACROSS the curve: the least turn that puts its plane across the way the curve leaves it
       , so that every section of the sweep is the whole shape across the curve and
        none is its slanted shadow along it.  A profile made of points is written across the curve by the window as well, at the middle of its box and turned about it (fieldes.profile_edit, op
        path_extrude_profile_align), and moved onto the first point of the curve, so the shape you edit IS the first section.  A circle,
        a rectangle or another primitive is locked in the same way: the window writes its position= and rotation=, so that it stands on the first point across the curve (a shape that was placed by a
        place() line, or made of shapes, stays where you drew it and is swept along the curve all the same).
        The ROTATION of a point (its gizmo's rotate numbers) aims the curve there and, at every point after the first, twists the profile about the curve, and the twist runs between
        the points as a smooth change (the first section is the profile as it is).  `twist` (degrees) turns the whole profile about the curve besides.  The ends are cut square -- unless the end point of the curve is a spline point: then the end is rounded off, in a dome as deep as half the thinner side of the
         profile (times the size and the influence of that point; a corner or a round corner at the end stays the flat cutoff).  A curve with corners is swept
        with mitered joints.  `path_extrude(circle(2), spline([a, b, c]))` is a bent tube; `extrude` is the straight case.  `path` may be a list of points:
        the spline through them.
        ends     (round at the start, round at the end): an end that is True is a DOME instead of the flat face of the profile -- past the end of the path the profile shrinks along a
                 quarter of a circle (its size at a distance d from the end is the size there times sqrt(1 - (d / reach)^2), `reach` as long as the profile is wide), so that the end is the
                 profile's own shape closing.  A section whose box middle lies OUTSIDE it (a U, an L, a C, a ring) cannot shrink about that middle -- its arms would be drawn across the notch -- so its end is
                 ERODED: the outline moved in along a quarter of a circle until the widest circle the section holds is gone (the end is as deep as that circle is wide).  The viewport builds the same
                 dome from rings (Shape::sweepMesh, Shape::sweepChain).
        sizing   (not an argument: the SECTION says it, `profile(..., sizing=)`, `ring(..., sizing=)`, `with_sizing`; 'scale' where it says nothing) what the thickness of a point (its scale) does to the
                 section: 'scale' multiplies the whole section about the middle of its box; 'offset' moves its outline in or out by (scale - 1) times the radius of the widest circle the section
                 holds -- so a thinner section of ANY shape (a U, an L) stays inside a thicker one, and the radius of that circle is exactly the scale -- and the round ends close along the same
                 offset (the section eroded along a quarter of a circle).  Where an offset folds (a notch narrower than the push, an arm thinner than the pull) the field fills it in or lets it
                 vanish, and the viewport holds the outline on the middle line of it.  A section that has no outline of numbers (a ring, a difference of shapes) is measured from its field: the
                 widest circle is found on a grid, right to about a fiftieth of its box.  What each does with a notch or a hole: 'scale' keeps the shape at every size, but a thinner section is not
                 inside a thicker one; 'offset' keeps the thinner inside the thicker, and so narrows a notch or a hole as the size grows -- a U with a notch 1 wide has one 0.35 wide at size 2 and none
                 at about 2.5; a ring of outer radius 2 and hole radius 1.2 has a hole of radius 0.8 at size 2, 0.4 at size 3, and none at about 4
        sizes    how big the section is at each point of the path: one number (or var()) for each point, 1 (the default: every point) the section as it is, 2 twice as thick -- a number of its own,
                 not the scale of the point, which is how strongly the curve leaves it (the influence of the point: its gizmo, a point of the path that is selected)
        across   accepted, and changes nothing: the first section of a path extrude is always the profile turned the least that puts it across the path
        cheap    True: the field is made of far fewer terms.  The profile is evaluated ONCE, at the coordinates and the size of the piece of the path that the point lies in -- they run smoothly
                 from one piece to the next, so there is no step where two pieces meet -- and not once for every piece, so that the sweep can be meshed in a moment and blended with other
                 sweeps.  It is not drawn natively from the numbers of its points: it is meshed from its field '''
    ends_given = ends is not None
    ends = (False, False) if ends is None else (bool(ends[0]), bool(ends[1]))
    sizing = getattr(profile, '_sizing', None) or 'scale'          # (the section says how it is sized: `profile(..., sizing=)`, `with_sizing` ...; 'scale' where it says nothing)
    if isinstance(path, (list, tuple)):
        from fieldes.stdlib.curves import spline
        path = spline(path)
    if not isinstance(path, C.Curve):
        raise TypeError('path_extrude(profile, path): the path is a curve (polyline([points]), spline([points])), or a list of points')
    for ctrl in getattr(path, '_ctrls', None) or []:
        try:
            if ctrl.smooth(bool(getattr(path, 'smooth', False))):
                ctrl.item._spline_point = True
        except AttributeError:
            pass
    V = list(path.vertices)
    owners = list(path._owners)
    n = len(V)
    if n < 2:
        return C.owned(Shape.wrap(1e9))
    # A sweep is a field of one piece for each piece of the path, each carrying the whole profile: a path of hundreds of pieces is a field that takes the renderer
    # minutes.  A path that long is thinned -- every point that was made stays (the corners and the places the twist and the thickness are given), the pieces of the
    # curves between them are made fewer -- so that the sweep can be drawn
    limit = 160
    if cheap or n > limit + 1:
        import os as _os
        every = max(-(-n // limit), 2 if (cheap and not _os.environ.get('FIELDES_CHEAP_FULL')) else 1)
        keep = [j for j in range(n) if j % every == 0 or owners[j][1] == 0.0 or j == n - 1]
        V = [V[j] for j in keep]
        owners = [owners[j] for j in keep]
        n = len(V)
    base_plane = None
    centre2d = (0.0, 0.0)
    ring = None                 # (the outline in numbers, from the middle of the box of it: the box of the sweep, and what the viewport draws a sweep of points from)
    primitive_ring = None       # (the same, as expressions of the numbers of a primitive: what the viewport draws a sweep of a primitive from)
    box_ring = None             # (the four corners of the box of a shape that has no outline to give, from the middle of it)
    own_axes = ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0))       # (the two axes the outline of a flat shape is told in)
    if not isinstance(profile, (Profile, SurfaceProfile)) and getattr(profile, '_flat_frame', None) is not None:
        profile, own_axes = _in_its_own_plane(profile)
    if isinstance(profile, (Profile, SurfaceProfile)) and getattr(profile, 'plane', None) is not None:
        base_plane = profile.plane
        centre2d = getattr(profile, '_centre2d', (0.0, 0.0))
    elif not isinstance(profile, (Profile, SurfaceProfile)):
        outline = None
        make = getattr(profile, '_ring_points', None) if getattr(path, '_ctrl_pos', None) else None
        if make is not None:
            try:
                points = make()
                if points:
                    expressions = [(Shape.wrap(x), Shape.wrap(y)) for x, y in points]
                    numbers = [(C.value_of(x), C.value_of(y)) for x, y in expressions]
                    if all(math.isfinite(v) for xy in numbers for v in xy):
                        primitive_ring, outline = expressions, numbers
            except Exception:
                primitive_ring = outline = None
        if outline is None:
            try:
                (bx0, by0, bz0), (bx1, by1, bz1) = profile._bounds
                if all(math.isfinite(v) for v in (bx0, by0, bz0, bx1, by1, bz1)) and abs(bz0) < 1e-9 and abs(bz1) < 1e-9:
                    outline = [(bx0, by0), (bx1, by0), (bx1, by1), (bx0, by1)]
            except Exception:
                outline = None
        if outline:
            centre2d = (0.5 * (min(x for x, y in outline) + max(x for x, y in outline)), 0.5 * (min(y for x, y in outline) + max(y for x, y in outline)))
            base_plane = ((0.0, 0.0, 0.0),) + own_axes
            relative = [(x - centre2d[0], y - centre2d[1]) for x, y in outline]
            if primitive_ring is not None:
                ring = relative
            else:
                box_ring = relative
    closed = path.closed
    pieces = n if closed else n - 1
    T = [C.unit(C.sub(V[(k + 1) % n], V[k])) for k in range(pieces)]

    def tangent_at(k):
        # the vertex's own direction: along the one piece at the end of an open path, between the two pieces elsewhere (a closed path wraps)
        if closed:
            return C.unit(C.add(T[k - 1], T[k]))
        if k == 0:
            return T[0]
        if k == n - 1:
            return T[pieces - 1]
        return C.unit(C.add(T[k - 1], T[k]))

    U = [None] * pieces
    W = [None] * pieces
    if base_plane is not None:
        first_frame = _across_frame(base_plane[1], base_plane[2], T[0])
        if first_frame is not None:
            U[0], W[0] = first_frame
    if U[0] is None:
        first = None
        if base_plane is not None:
            # (the profile's own axis u, across the path -- v when the path leaves along u)
            for across in (base_plane[1], base_plane[2]):
                candidate = C.sub(across, C.mul(T[0], C.dot(across, T[0])))
                if C.dot(candidate, candidate) > 1e-12:
                    first = C.unit(candidate)
                    break
        if first is None:
            axis = min(range(3), key=lambda i: abs(T[0][i]))
            ref = tuple(1.0 if i == axis else 0.0 for i in range(3))
            first = C.unit(C.add(C.mul(T[0], -C.dot(ref, T[0])), ref))
        U[0], W[0] = first, C.cross(T[0], first)
    for k in range(pieces - 1):
        U[k + 1] = C.unit(_transported(V[k], V[k + 1], T[k], T[k + 1], U[k]))
        W[k + 1] = C.unit(_transported(V[k], V[k + 1], T[k], T[k + 1], W[k]))
    # the frame the twist is measured in, across the path: u across it (v when u lies along it) -- u itself when the profile is across the path
    N, B = [], []
    for k in range(pieces):
        across = C.sub(U[k], C.mul(T[k], C.dot(U[k], T[k])))
        if C.dot(across, across) < 1e-12:
            across = C.sub(W[k], C.mul(T[k], C.dot(W[k], T[k])))
        N.append(C.unit(across))
        B.append(C.cross(T[k], N[k]))
    # the twist: a point's rotation turns its normal about the path; between the points the angle runs along the line
    ctrls = path._ctrls
    angle_of = {}
    for i, c in enumerate(ctrls):
        if not c.turned or i == 0:
            continue
        vertex = next((j for j, o in enumerate(owners) if o[0] == i and o[1] == 0.0), None)
        if vertex is None:
            continue
        k = min(vertex, pieces - 1)
        nr = C.rotated(N[k], c.rot)
        angle_of[i] = math.atan2(C.dot(nr, B[k]), C.dot(nr, N[k]))

    def roll_at(j):
        i, t = owners[j]
        a0 = angle_of.get(i, 0.0)
        i1 = (i + 1) % len(ctrls)
        a1 = angle_of.get(i1, 0.0) if (closed or i + 1 < len(ctrls)) else a0
        return a0 * (1 - t) + a1 * t

    total = math.radians(C.value_of(twist))
    # the size of a point is how thick the profile is there (`sizes`: not the scale of the point, which is how strongly the curve leaves it); between the points it runs along a smooth curve through the sizes in the length of the path (`_smooth_sizes`): a straight line
    # between the sizes turned at every point, a ring on the surface round a body of points of different sizes.  The viewport does the same (Shape::sweepMesh)
    if sizes is None:
        # (no `sizes` given: the scale of each point of the path -- the ring of its gizmo -- is how thick the sweep is there, as it always was in FielDes)
        size_exprs = [c.scale_expr if c.scale_expr is not None else Shape.wrap(1.0) for c in ctrls]
        size_values = [c.scale for c in ctrls]
    else:
        size_exprs, size_values = _section_sizes(sizes, len(ctrls), 'path_extrude')
    vertex_size = _smooth_sizes(V, owners, size_values, closed)

    def size_at(j):
        return max(vertex_size[j], 1e-3)

    # The profile as the rings of the sweep have it: the outline of a profile, from the middle of it (the extent of the rings is the box of the sweep)
    if isinstance(profile, Profile) and getattr(profile, '_ctrl_pos', None) and getattr(path, '_ctrl_pos', None) and getattr(profile, 'plane', None) is not None:
        po, pu, pv = profile.plane
        cx, cy = centre2d
        ring = [(C.dot(C.sub(p, po), pu) - cx, C.dot(C.sub(p, po), pv) - cy) for p in profile.vertices]
    # The box of the sweep.  A profile that is not drawn from numbers (an offset of a circle, a profile of a path that is not made of points ...) is meshed from its field, and the
    # field of a sweep has no box that can be found in the time there is: the box the profile was told (its `_bounds`) carried along the path is one that holds the sweep, so
    # that the render region grows to hold it -- the region of the scene is not a place the sweep is cut off at
    if box_ring is None:
        box_ring = ring
    if box_ring is None:
        try:
            (bx0, by0, _bz0), (bx1, by1, _bz1) = profile._bounds
            if all(math.isfinite(v) for v in (bx0, by0, bx1, by1)):
                box_ring = [(bx0, by0), (bx1, by0), (bx1, by1), (bx0, by1)]
        except Exception:
            box_ring = None
    dome = [None, None]
    eroded_end, inner_end = False, 0.0
    if ring and not closed and sizing != 'offset' and not _origin_inside(ring):
        inner_end = _inscribed(ring)[0]
        eroded_end = inner_end > 1e-9
    elif not ring and box_ring and not closed and sizing != 'offset' and not isinstance(profile, (Profile, SurfaceProfile)) and _middle_outside(profile, centre2d):
        inner_end = _widest_circle(profile) or 0.0
        eroded_end = inner_end > 1e-9
    if base_plane is not None and not closed and box_ring and len(ctrls) >= 2 and not cheap and sizing != 'offset':   # (a cheap sweep and an offset one are rounded by `ends`, below; `grow` is made after this: it is None unless sizing is 'offset')
        half_thin = inner_end if eroded_end else 0.5 * min(max(x for x, y in box_ring) - min(x for x, y in box_ring), max(y for x, y in box_ring) - min(y for x, y in box_ring))
        default_smooth = bool(getattr(path, 'smooth', False))
        for e, (index, vertex) in enumerate(((0, 0), (len(ctrls) - 1, n - 1))):
            if ctrls[index].smooth(default_smooth):
                depth = half_thin * size_at(vertex) * max(0.0, ctrls[index].influence)
                if depth > 1e-9:
                    dome[e] = depth
    back = _RUNS_BACK[-1] if _RUNS_BACK and not closed else (None, None)
    for e in range(2):
        if back[e] is not None:
            dome[e] = None          # (see run_back)
    # The radius of the widest circle the section holds: what an offset is measured by (`sizing='offset'`), and how far a round end reaches in
    inner_ring = ring or box_ring
    inner_given = None
    if sizing == 'offset' and not ring and not isinstance(profile, (Profile, SurfaceProfile)):
        # (an offset is measured by the widest circle the outline of the section holds: a shape with no outline of numbers of its own -- a ring, a difference of shapes, a shape of a field --
        # is measured from its field (`_widest_circle`): the circle of its box is not in it, and a ring came out as a disc.  A primitive that has points of its own is measured by those)
        measured = None
        make_ring = getattr(profile, '_ring_points', None)
        if make_ring is not None:
            try:
                measured = [(C.value_of(Shape.wrap(x)), C.value_of(Shape.wrap(y))) for x, y in make_ring()]
            except Exception:
                measured = None
        if measured and all(math.isfinite(v) for xy in measured for v in xy):
            inner_ring = measured
        else:
            inner_given = _widest_circle(profile)
            if inner_given is None:
                raise ValueError("path_extrude: sizing='offset' could not measure the widest circle of this section (it has no outline of numbers and no box to sample its field in): "
                                 "use sizing='scale', which needs no measure")
    inner = inner_given if inner_given is not None else (_inscribed(inner_ring)[0] if inner_ring else 0.0)
    grow = inner if (sizing == 'offset' and inner > 1e-9) else None
    lo = [1e300] * 3
    hi = [-1e300] * 3
    best = None
    chosen = []                 # (cheap: what each piece says -- see _selected_field)
    first_start = None
    for k in range(pieces):
        j = (k + 1) % n
        phi = (roll_at(k) + roll_at(j)) * 0.5 + total
        cs, sn = math.cos(phi), math.sin(phi)
        nk, bk = _turned(U[k], T[k], cs, sn), _turned(W[k], T[k], cs, sn)
        det = C.dot(nk, C.cross(bk, T[k]))
        ra, rb = C.mul(C.cross(bk, T[k]), 1.0 / det), C.mul(C.cross(T[k], nk), 1.0 / det)
        a = _linear(ra, -C.dot(ra, V[k]))
        b = _linear(rb, -C.dot(rb, V[k]))
        s0, s1 = size_at(k), size_at(j)
        if box_ring:
            for end, sz in ((k, s0), (j, s1)):
                # (an offset section is the outline as it is, pushed out by at most (scale - 1) * the radius of the widest circle it holds)
                push = 0.0 if grow is None else max(sz - 1.0, 0.0) * grow
                for px, py in box_ring:
                    for axis in range(3):
                        x = V[end][axis] + (sz if grow is None else 1.0) * (px * nk[axis] + py * bk[axis])
                        lo[axis] = min(lo[axis], x - push)
                        hi[axis] = max(hi[axis], x + push)
        size = None
        if abs(s0 - 1) > 1e-9 or abs(s1 - 1) > 1e-9:
            # (thicker or thinner here: the size runs along the piece from one end to the other)
            span = math.sqrt(C.dot(C.sub(V[j], V[k]), C.sub(V[j], V[k]))) + 1e-300
            slope = (s1 - s0) / span
            size = _linear(C.mul(T[k], slope), s0 - C.dot(T[k], V[k]) * slope).max(1e-3)
        start_dome = dome[0] if k == 0 else None
        end_dome = dome[1] if k == pieces - 1 else None
        # the piece ends at the planes that bisect the corners (square at the ends of an open path), a hair past them, so that two pieces overlap there and
        # the joint is inside, not a plane where the field is zero
        mk, mj = tangent_at(k), tangent_at(j)
        if base_plane is not None and not closed and (k == 0 or k == pieces - 1):
            # (the ends of the sweep of a profile are the profile -- the one that was drawn at the start, its copy at the end -- not cut square across the path)
            flat = C.cross(nk, bk)
            side = 1.0 if C.dot(flat, T[k]) >= 0 else -1.0
            if k == 0:
                mk = C.mul(flat, side)
            if k == pieces - 1:
                mj = C.mul(flat, side)
        start = _linear(C.mul(mk, -1.0), C.dot(mk, V[k]) - 1e-3)
        stop = _linear(mj, -C.dot(mj, V[j]) - 1e-3)
        squeeze = None
        erosion = None
        if start_dome:
            # (the distance past the plane of the start, along its normal: the profile keeps sqrt(1 - (s / D)^2) of its size in it, and the sweep ends D past the plane)
            behind = _linear(C.mul(mk, -1.0), C.dot(mk, V[k]))
            if eroded_end:
                erosion = _dome_erosion(behind, start_dome)
            else:
                squeeze = _dome_scale(behind, start_dome)
            start = behind - start_dome
            for axis in range(3):
                tip = V[k][axis] - mk[axis] * start_dome
                lo[axis], hi[axis] = min(lo[axis], tip), max(hi[axis], tip)
        if end_dome:
            ahead = _linear(mj, -C.dot(mj, V[j]))
            if eroded_end:
                end_erosion = _dome_erosion(ahead, end_dome)
                erosion = end_erosion if erosion is None else erosion + end_erosion
            else:
                end_squeeze = _dome_scale(ahead, end_dome)
                squeeze = end_squeeze if squeeze is None else squeeze * end_squeeze
            stop = ahead - end_dome
            for axis in range(3):
                tip = V[j][axis] + mj[axis] * end_dome
                lo[axis], hi[axis] = min(lo[axis], tip), max(hi[axis], tip)
        if squeeze is not None:
            size = squeeze if size is None else size * squeeze
            size = size.max(1e-3)
        f = None if cheap else _profile_at(profile, a, b, size, centre2d, grow)
        if f is not None and erosion is not None:
            f = f + erosion
        if k == 0:
            first_start = start
        # (how far the frame of the next piece is blended in along this one -- see `_selected_field`: all of it where the path bends gently, none where it turns sharply: a corner is a mitre, and blending
        # the two frames over the whole piece made the outside of a sharp bend swell)
        fade = 1.0
        if k + 1 < len(T):
            na = math.sqrt(C.dot(T[k], T[k])) * math.sqrt(C.dot(T[k + 1], T[k + 1]))
            if na > 0:
                turn = math.acos(max(-1.0, min(1.0, C.dot(T[k], T[k + 1]) / na)))
                fade = max(0.0, min(1.0, (math.radians(40.0) - turn) / math.radians(20.0)))
        if cheap:
            chosen.append((a, b, s0, s1, start, stop, fade))
        else:
            body = f.max(start).max(stop)
            best = body if best is None else best.min(body)
    if cheap and chosen:
        # (how far from the path the sweep can be: the widest point of the section -- or the push of an offset -- at the thickest the path gets, with room to spare: what the small field's
        # tube is made of, so that a cell far from the sweep is told empty at once)
        reach_guard = None
        if box_ring:
            widest = max(math.hypot(px, py) for px, py in box_ring)
            thickest = max(max(vertex_size), 1e-3)
            # (the outer corner of a mitre reaches 1 / cos of half the turn times the reach of the section: the tube must hold it, or the tip of a sharp corner is cut off)
            mitre = 1.3
            for k in range(len(T) - 1):
                na = math.sqrt(C.dot(T[k], T[k])) * math.sqrt(C.dot(T[k + 1], T[k + 1]))
                if na > 0:
                    turn = math.acos(max(-1.0, min(1.0, C.dot(T[k], T[k + 1]) / na)))
                    mitre = max(mitre, 1.05 / math.cos(min(turn, math.radians(150.0)) * 0.5))
            reach_guard = (widest * mitre * thickest if grow is None else widest * mitre + max(thickest - 1.0, 0.0) * grow) + 1e-2
        best = _selected_field(profile, chosen, centre2d, grow, 28, V if reach_guard is not None else None, reach_guard)
    # Round ends: past the end of an open path the cross-section shrinks along a quarter of a circle, so that the end is a dome of the cross-section itself and not a ball that its shape
    # clashes with.  It is one more piece of the sweep: the profile in the frame of the end piece (the ring's own plane, which is across the path unless the path leaves the profile at an
    # angle), at the size that runs down to nothing at the tip, between the plane of the end and the tip
    dome_ring = ring or box_ring
    if not closed and dome_ring and best is not None and (any(ends) or any(others is not None for others in back)):
        reach0 = sum(math.hypot(x, y) for x, y in dome_ring) / len(dome_ring)
        for at_start in (True, False):
            others = back[0 if at_start else 1]
            if others is not None:          # (the side run straight back past the node, see run_back)
                k = 0 if at_start else pieces - 1
                j = (k + 1) % n
                phi = (roll_at(k) + roll_at(j)) * 0.5 + total
                cs, sn = math.cos(phi), math.sin(phi)
                nk, bk = _turned(U[k], T[k], cs, sn), _turned(W[k], T[k], cs, sn)
                end_at = V[0] if at_start else V[n - 1]
                size0 = size_at(0 if at_start else n - 1)
                into = C.unit(T[0]) if at_start else C.mul(C.unit(T[pieces - 1]), -1.0)          # (from the node into this sweep)
                widest = max(math.hypot(x, y) for x, y in dome_ring) * max(size0, 1.0 if grow is not None else 0.0)
                # (the slice kept whole past the node only makes the sweeps cross: at 0.02 of the section it stuck out of a joint of square limbs as a thin blade)
                slab, most = 0.0005 * widest, 2.0 * widest
                past = _linear(C.mul(into, -1.0), C.dot(into, end_at))          # (how far past the node)
                a = _linear(nk, -C.dot(nk, end_at))
                b = _linear(bk, -C.dot(bk, end_at))
                if grow is None:
                    f = _profile_at(profile, a, b, size0 if abs(size0 - 1.0) > 1e-9 else None, centre2d)
                else:
                    f = _profile_at(profile, a, b, None, centre2d) - (size0 - 1.0) * grow
                f = f.max(past * -1.0 - 1e-3).max(past - most)
                nearer = None          # (not positive where this sweep's direction is the nearest one)
                for other in others:
                    apart = C.sub(other, into)
                    length = math.sqrt(C.dot(apart, apart))
                    if length < 1e-6:
                        continue
                    plane = C.mul(apart, 1.0 / length)
                    side = _linear(plane, -C.dot(plane, end_at))
                    nearer = side if nearer is None else nearer.max(side)
                if nearer is not None:
                    f = f.max(nearer.min(past - slab))          # (a thin slice at the node is kept whole, so that the sweeps overlap there)
                best = best.min(f)
                for axis_i in range(3):
                    tip = end_at[axis_i] - into[axis_i] * most
                    lo[axis_i], hi[axis_i] = min(lo[axis_i], tip), max(hi[axis_i], tip)
                continue
            if not ends[0 if at_start else 1] or dome[0 if at_start else 1]:           # (an end that FielDes's rounding made a dome of -- see `dome` above -- is not made one again)
                continue
            k = 0 if at_start else pieces - 1
            j = (k + 1) % n
            phi = (roll_at(k) + roll_at(j)) * 0.5 + total
            cs, sn = math.cos(phi), math.sin(phi)
            nk, bk = _turned(U[k], T[k], cs, sn), _turned(W[k], T[k], cs, sn)
            flat = C.cross(nk, bk)
            side = 1.0 if C.dot(flat, T[k]) >= 0 else -1.0
            axis = C.mul(flat, -side if at_start else side)             # (out of the sweep)
            end_at = V[0] if at_start else V[n - 1]
            size0 = size_at(0 if at_start else n - 1)
            d = _linear(axis, -C.dot(axis, end_at))                     # (how far past the plane of the end)
            a = _linear(nk, -C.dot(nk, end_at))
            b = _linear(bk, -C.dot(bk, end_at))
            start = _linear(C.mul(axis, -1.0), C.dot(axis, end_at) - 1e-3)
            if grow is None and eroded_end:
                # (the section of the node, at its size, eroded along a quarter of a circle: every section of the dome lies inside the one below it)
                reach = max(inner_end * size0, 1e-6)
                closing = (d.square() * -1.0 + reach * reach).max(1e-9).sqrt()
                f = _profile_at(profile, a, b, size0 if abs(size0 - 1.0) > 1e-9 else None, centre2d) + (closing * -1.0 + reach)
            elif grow is None:
                # (the section shrinking along a quarter of a circle, about the middle of its box)
                reach = max(reach0 * size0, 1e-6)
                size = ((1.0 - (d * (1.0 / reach)).square()).max(1e-6).sqrt() * size0).max(1e-3)
                f = _profile_at(profile, a, b, size, centre2d)
            else:
                # (the section of the node, eroded: its outline moved in along a quarter of a circle until the widest circle it holds is gone -- every section of the dome lies inside the one below it)
                reach = max(inner * size0, 1e-6)
                closing = (d.square() * -1.0 + reach * reach).max(1e-9).sqrt()
                f = _profile_at(profile, a, b, None, centre2d) - (size0 - 1.0) * grow + (closing * -1.0 + reach)
            best = best.min(f.max(start).max(d - reach))
            for axis_i in range(3):
                lo[axis_i] = min(lo[axis_i], end_at[axis_i] + axis[axis_i] * reach)
                hi[axis_i] = max(hi[axis_i], end_at[axis_i] + axis[axis_i] * reach)
    out = Shape(lib.libfive_tree_copy(best.ptr))
    if box_ring:
        # (the box of the rings: one that holds the sweep, not its exact extent)
        pad = 0.02 * max(hi[a] - lo[a] for a in range(3)) + 1e-3
        out._bounds = (tuple(lo[a] - pad for a in range(3)), tuple(hi[a] + pad for a in range(3)))
        out._bounds_loose = True
    if ring:
        # A sweep of a profile is drawn natively from the numbers of the points of the profile and of the path (as a straight extrusion is: see `extrude`), so it
        # follows a point while the point is dragged and nothing is meshed.  Its field (above) is for what is made *of* it -- and it is not searched for or counted
        # for handles: it is a field of thousands of terms
        out._kind = 'solid'
        out._no_handles = True
        if primitive_ring is not None:
            # (the outline of a primitive: corners in the plane z = 0, its axes x and y -- the sweep starts at it, as at a profile)
            zero = Shape.wrap(0.0)
            out._sweep_ppos = [(x, y, zero) for x, y in primitive_ring]
            out._sweep_prot = [None] * len(primitive_ring)
            out._sweep_pflag = [0] * len(primitive_ring)
            out._sweep_pscale = [None] * len(primitive_ring)
            out._sweep_pinfluence = [None] * len(primitive_ring)
            out._sweep_pradius = [None] * len(primitive_ring)
            out._sweep_pdefault = False
            out._sweep_free = True
            # (numbers that must stay what they are for the outline to be the shape's: a gizmo's turn about x or y, its move along z -- see handles.gizmo)
            out._sweep_guard = list(getattr(profile, '_ring_guard', []))
        else:
            out._sweep_ppos, out._sweep_prot = profile._ctrl_pos, profile._ctrl_rot
            out._sweep_pflag, out._sweep_pscale, out._sweep_pdefault = profile._ctrl_flag, profile._ctrl_scale, profile._ctrl_default
            out._sweep_pinfluence = profile._ctrl_influence
            out._sweep_pradius = profile._ctrl_radius
        out._sweep_qpos, out._sweep_qrot = path._ctrl_pos, path._ctrl_rot
        out._sweep_qflag, out._sweep_qscale, out._sweep_qdefault = path._ctrl_flag, path._ctrl_scale, path._ctrl_default
        out._sweep_qinfluence = path._ctrl_influence
        out._sweep_qsize = size_exprs                  # (how thick the section is at each point of the path: see `sizes`)
        out._sweep_qclosed = bool(path.closed)
        out._sweep_linked_points = bool(not _IN_BLOCK[0] and not getattr(out, '_sweep_free', False) and getattr(path, '_ctrls', None) and getattr(profile, '_ctrls', None) and
                                        all(getattr(c.item, '_gizmo', None) is not None for c in list(path._ctrls) + list(profile._ctrls)))
        out._sweep_twist = Shape.wrap(twist)
        out._sweep_round = ends if ends_given else (dome[0] is not None, dome[1] is not None)
        out._sweep_offset = grow is not None
        out._sweep_across = True
        out._drawn_key = _sweep_key          # (what tells whether two sweeps are the same shape without meshing either: see symmetries.symmetry_images, distinct=True)
    return _native(out)


def _selected_field(profile, pieces, centre2d, grow, group=28, axis=None, reach=None):
    ''' The field of a sweep made of far fewer terms.  A sweep of the usual kind is one piece of field for every piece of the path, each carrying the whole profile: for a path of a few
        nodes tens of thousands of terms, which no renderer meshes in a moment.  Here the profile is evaluated ONCE for a group of `group` pieces, at the coordinates (a, b) and the size of the
        piece of the path that the point lies in.  `pieces`: for each (a, b, s0, s1, start, stop, fade) -- the two coordinates of a point in the plane of the profile (fields), the sizes at its two
        ends, and the two planes it lies between (fields, not positive inside).  A point is in the piece whose two planes it lies between.  Between its two planes the coordinates and the size
        run from the ones of this piece to the ones of the next -- the coordinates along a smooth step --, so that the section turns and grows smoothly and there is no step, and no crease, at the plane where two pieces meet.  Where no piece of a
        group holds a point the group is positive; past the two ends the planes of the ends are the field.  The groups are the least of each other (`min`), each one limited to the two
        planes it lies between and to a tube of radius `reach` round its part of the path `axis` (`max`: the vertices of the path, one more than the pieces): a renderer that looks at a cell
        far from the sweep must be able to tell that nothing is there from the few terms of the tube, and not look at every plane that crosses the cell '''
    from fieldes.stdlib.curves import polyline_field
    m = len(pieces)
    sized = any(abs(s0 - 1.0) > 1e-9 or abs(s1 - 1.0) > 1e-9 for _a, _b, s0, s1, _start, _stop, _fade in pieces)
    best = None
    for g0 in range(0, m, group):
        g1 = min(g0 + group, m)
        count = a_sum = b_sum = size_sum = None
        for k in range(g0, g1):
            a, b, s0, s1, start, stop, fade = pieces[k]
            inside = (1.0 - start.compare(0.0).max(0.0)) * (1.0 - stop.compare(0.0).max(0.0))          # (1 between the two planes, 0 elsewhere)
            if axis is not None and reach is not None:
                # (the planes are infinite: on a path that bends, the planes of a piece far along it cut the space where another stretch of the path is, and the coordinates of that far piece were averaged into the
                # point's -- the middle of a bent main chain read as outside.  A piece holds a point only within reach of its own stretch of the path, the tube round it: `reach` holds the outer corner of a mitre)
                inside = inside * (1.0 - (polyline_field([tuple(axis[k]), tuple(axis[k + 1])], False) + (-reach)).compare(0.0).max(0.0))
            s = ((-start) / ((-start) + (-stop)).max(1e-6)).max(0.0).min(1.0)                          # (how far along between them: 0 at the first plane, 1 at the second)
            a_to, b_to = (pieces[k + 1][0], pieces[k + 1][1]) if k + 1 < m else (a, b)
            # (along a smooth step -- 0 and 1 at the two planes, no slope at either --: the coordinates of this piece leave it in the plane of the next, so that the slope of the surface does not jump at the
            # plane where two pieces meet, which a straight line between them did on a bend: a crease round the body at every piece)
            # (only where the path bends gently -- `fade` is 1 below 20 degrees from one piece to the next and 0 from 40: at a corner the frames are not blended, it is a mitre)
            weight = s * s * (3.0 - 2.0 * s) * fade
            here_a = a + (a_to - a) * weight if fade > 0 else a
            here_b = b + (b_to - b) * weight if fade > 0 else b
            count = inside if count is None else count + inside
            term_a, term_b = inside * here_a, inside * here_b
            a_sum = term_a if a_sum is None else a_sum + term_a
            b_sum = term_b if b_sum is None else b_sum + term_b
            if sized:
                term_s = inside * (s * (s1 - s0) + s0)
                size_sum = term_s if size_sum is None else size_sum + term_s
        divisor = count.max(1.0)                                # (where two pieces overlap, a hair, the two are averaged)
        size = (size_sum / divisor).max(1e-3) if sized else None
        f = _profile_at(profile, a_sum / divisor, b_sum / divisor, size, centre2d, grow)
        f = f.max(pieces[g0][4]).max(pieces[g1 - 1][5]) + (1.0 - count).max(0.0) * 1000.0
        if axis is not None and reach is not None and g1 - g0 >= 1:
            f = f.max(polyline_field(list(axis[g0:g1 + 1]), False) + (-reach))
        best = f if best is None else best.min(f)
    return best


def _sweep_key(s):
    ''' What a sweep is drawn from, as a key: two sweeps with the same key are the same shape -- the same outline carried along the same path, the same thickness and twist --
        so that the images of a sweep that are the sweep itself (a tube along a path that lies in a plane of the symmetry is its own image in it) are told without sampling its
        field, which is thousands of terms.  None for a sweep that is not drawn from such numbers (its gizmo turns or scales it).  The outline is the same from whichever of its points
        it starts and whichever way round it goes '''
    def num(v):
        return C.value_of(v) if isinstance(v, Shape) else float(v)

    def q(v):
        return int(round(num(v) * 1e5))                 # (a hundredth of a micrometre: numbers that agree to that are the same)
    try:
        move = (0.0, 0.0, 0.0)
        place = getattr(s, '_sweep_place', None)
        if place is not None:
            _about, mv, rot, scale = place
            if any(abs(num(v)) > 1e-9 for v in rot) or any(abs(num(v) - 1.0) > 1e-9 for v in scale):
                return None
            move = tuple(num(v) for v in mv)

        def points(ppos, prot, pflag, pscale, pinfluence):
            return [(tuple(q(num(p[i]) + move[i]) for i in range(3)), () if r is None else tuple(q(c) for c in r), int(f), () if sc is None else (q(sc),), () if inf is None else (q(inf),))
                    for p, r, f, sc, inf in zip(ppos, prot, pflag, pscale, pinfluence)]
        ring = points(s._sweep_ppos, s._sweep_prot, s._sweep_pflag, s._sweep_pscale, s._sweep_pinfluence)
        path = points(s._sweep_qpos, s._sweep_qrot, s._sweep_qflag, s._sweep_qscale, s._sweep_qinfluence)
        thick = tuple(q(num(v)) for v in s._sweep_qsize)
        n = len(ring)
        outline = min(tuple(run[i:] + run[:i]) for run in (ring, ring[::-1]) for i in range(max(n, 1)))
        return ('sweep', outline, tuple(path), thick, bool(s._sweep_qclosed), q(s._sweep_twist), bool(getattr(s, '_sweep_free', False)),
                bool(s._sweep_pdefault), bool(s._sweep_qdefault), tuple(bool(v) for v in getattr(s, '_sweep_round', ())),
                bool(getattr(s, '_sweep_offset', False)), bool(getattr(s, '_sweep_across', False)))
    except (AttributeError, TypeError, ValueError):
        return None

# What these take (see fieldes.kinds.takes): a 2D shape pulled into a solid; a 2D shape, and the curve it is swept along or the points of one
from fieldes.kinds import takes as _declare
extrude._takes = _declare({'profile'}, [{'profile'}])
path_extrude._takes = _declare({'profile', 'curve', 'point'}, [{'profile'}, {'curve', 'point'}])
