"""The first section of a path extrude is the profile turned the LEAST that puts its plane across the way the path leaves it, and the path is never moved: the profile goes to the path's first node.

A FielDes file, run in the window: it prints one line for each check, `ok` or `FAILED`, and shows a path extrude of a square drawn flat at the origin along a path that starts elsewhere and leaves up and
sideways.  The path stays on its own points, the window moves the square's points onto the first one and turns them across the path, and the first section in the viewport is that whole square.
"""
import math

from fieldes import *
from fieldes.stdlib.profile import _across_frame          # ('from fieldes.stdlib import profile' is the function profile(), not the module)
from fieldes.stdlib import curves as C


def check(name, ok, note=''):
    print('%s: %s %s' % ('ok' if ok else 'FAILED', name, note))


u, v = (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)
t = C.unit((0.6, 0.0, 0.8))
turned = _across_frame(u, v, t)
nu, nv = turned
n = C.unit(C.cross(nu, nv))
check('the turned plane is across the path', abs(abs(C.dot(n, t)) - 1.0) < 1e-9, 'n.t = %.9f' % C.dot(n, t))
check('the turn is the least one: the axis along the way the plane lies across the path does not move', abs(C.dot(nv, v) - 1.0) < 1e-9, 'v.nv = %.9f' % C.dot(nv, v))
check('the axes stay unit and orthogonal', abs(C.dot(nu, nu) - 1) < 1e-9 and abs(C.dot(nv, nv) - 1) < 1e-9 and abs(C.dot(nu, nv)) < 1e-9)
same = _across_frame(u, v, (0.0, 0.0, 1.0))
check('a profile that is across the path is not moved', same[0] == u and same[1] == v)
check('a plane that holds the path is left to the sweep', _across_frame(u, v, (1.0, 0.0, 0.0)) is None)
back = _across_frame(u, v, (0.0, 0.0, -1.0))
check('a path that leaves on the other side turns the plane the same least way', abs(abs(C.dot(C.unit(C.cross(back[0], back[1])), (0.0, 0.0, -1.0))) - 1.0) < 1e-9)

square = profile([point(position=(var(-2.5), var(-2.5), var(0))), point(position=(var(2.5), var(-2.5), var(0))),
                  point(position=(var(2.5), var(2.5), var(0))), point(position=(var(-2.5), var(2.5), var(0)))])
way = spline([point(position=(var(1), var(2), var(3))), point(position=(var(7), var(2), var(11))), point(position=(var(7), var(5), var(19)))])
drawn = [tuple(p) for p in way.vertices]
tube = path_extrude(square, way)
check('the path is neither moved nor drawn elsewhere', [tuple(p) for p in way.vertices] == drawn and getattr(way, '_weld_shift', None) is None
      and all(getattr(p, '_weld_shift', None) is None for p in way.points))
tube

# A first node that is turned (the rotation of its gizmo) only aims the path: the first section of the second tube is still its whole square, not rolled against it.  Look at both end faces from behind.
square_2 = profile([point(position=(var(17.5), var(-2.5), var(0))), point(position=(var(22.5), var(-2.5), var(0))),
                    point(position=(var(22.5), var(2.5), var(0))), point(position=(var(17.5), var(2.5), var(0)))])
way_2 = spline([point(position=(var(21), var(2), var(3)), rotation=(0, 45, 0)), point(position=(var(27), var(2), var(11))), point(position=(var(27), var(5), var(19)))])
turned_tube = path_extrude(square_2, way_2)
turned_tube
