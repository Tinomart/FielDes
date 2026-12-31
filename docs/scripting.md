# Scripting

FielDes scripts are ordinary Python. A script begins with

```python
from fieldes import *
```

which brings in the whole library (shapes, CSG, transforms, STEP and mesh import, fields, regressions,
lattices, analysis, caching helpers) and `view`, the viewport settings. The full list of functions with
their documentation is in the [library reference](reference.md); this page is the language around them.

- [A shape is a field](#a-shape-is-a-field)
- [What is displayed](#what-is-displayed)
- [Draggable numbers: var()](#draggable-numbers-var)
- [Viewport settings](#viewport-settings)
- [Primitives](#primitives)
- [Combining shapes](#combining-shapes)
- [Moving, rotating, scaling, deforming](#moving-rotating-scaling-deforming)
- [Arithmetic on fields](#arithmetic-on-fields)
- [Low level: your own shapes from x, y and z](#low-level-your-own-shapes-from-x-y-and-z)
- [Your own functions: custom blocks](#your-own-functions-custom-blocks)
- [Units](#units)
- [Errors, printing, long computations](#errors-printing-long-computations)
- [Using the library outside the application](#using-the-library-outside-the-application)

## A shape is a field

A `Shape` is a function of position: a number for every point `(x, y, z)`, **negative inside** the
solid, zero on its surface and positive outside — usually (not always) the distance to the surface.
`sphere(5)` is `sqrt(x² + y² + z²) − 5`. Because shapes are functions they can be added, scaled, clamped
and composed like numbers; the surface is wherever the value is zero.

```python
x, y, z = Shape.X(), Shape.Y(), Shape.Z()     # the coordinate fields
ball = sphere(5)
ball(1, 2, 3)                                 # evaluate: a number (≈ -1.26)
```

Nothing is computed until something asks: the viewport meshes the shape, an analysis samples it, a
regression reads it. That is why an expression such as `ramp(depth_below(part), (0, 30), (1.6, 0.5))`
costs nothing to write and can be used anywhere a number is wanted.

## What is displayed

After the script runs the viewport shows:

- every **top-level expression statement** that evaluates to a shape (or a list of shapes). The last
  line of most scripts is just the name of the shape, or a call that makes it;
- nothing else: assignments (`ball = sphere(5)`) define a name without displaying it. They appear in the
  **model tree**, where the eye adds a line naming the variable (which displays it) or turns it into a
  `# hidden: ball` comment line (which stops displaying it). The editor and the tree edit each other.

```python
ball = sphere(5)
hole = cylinder(1, 12, position=(0, 0, 0))
# hidden: hole
difference(ball, hole)          # displayed
ball                            # also displayed: a second model
```

A list of shapes is shown as all of them: `[part for part, _ in parts]`.

## Draggable numbers: var()

Wrap a literal number in `var(...)` and it becomes a **handle**: hover the shape it affects and drag,
and the number in the script is rewritten live.

```python
r = var(3)
sphere(r)
```

The argument must be a constant (`var(3)`, `var(-2.5)`). Shapes made from `var()`s are dragged natively:
the viewport finds the `var` numbers that place the surface under the cursor. For everything else —
a part imported from STEP, a shape written with plain numbers — use [handles](handles.md):
the placement arguments of the call (`position=`, `rotation=`, `scale=`: see below) and `handles(part, [var(..), …])`
(the surfaces of the part as draggable numbers), which the model tree writes for you; `lock(part)` makes a shape undraggable again.

## Placement: where an object is, how it is turned, how big and how see-through

Every object that is made by a call -- a shape, the result of an operation, a copy, a lattice -- takes five arguments after its own (the fifth, `origin`, is written only when it is set), named and in this order:

| argument | what it says |
|---|---|
| `position=(x, y, z)` | mm: **where the object is** -- the one position of every object, and it is global, in the world. A shape that is made by its size alone (`box((20, 10, 5))`, `sphere(5)`, `cylinder(4, 20)`) is made at the origin and moved there: not written, it stands at (0, 0, 0) (a cone and a pyramid stand on their base); the result of an operation, a copy, a lattice or an import stands where its parts put it, and `position` says where the middle of its box is (not written: where it is made) |
| `rotation=(x, y, z)` | degrees: how it is turned about its origin (not written: its position), x first, then y, then z |
| `scale=(x, y, z)` or one number | factors: how big it is, about its origin (not written: its position) |
| `alpha=` | 0 to 1: how solid it is drawn (1 is solid, 0 is a ghost, 5 % solid at the least); the object is the same in every other way |
| `origin=(x, y, z)` | mm, in the place the object is made (before its position moves it): **the origin of the object** -- the point it is turned and scaled about and where its gizmo is. Not written: its position. FielDes writes it when you select the object and a point and press **O**: the point becomes the origin and the object stays where it is (`position` is made up for it when the object is turned or scaled) |

```python
part = box((20, 10, 5), position=(40, 0, 0), rotation=(0, 0, 30), alpha=0.5)
```

None of them is needed: an object without them stands where its definition puts it. They are ordinary arguments of the call: **the model tree shows all four inside every object**, written or not (the ones that
are not written are dimmed, with their defaults), a click on one writes it and selects its number in the code, and the **gizmo in the viewport drags** `position`, `rotation` and `scale`: when the object is selected,
FielDes writes them with `var()` numbers (`position=(var(40), var(0), var(0))`) and a drag changes the numbers in the text. There is no separate gizmo statement and no gizmo argument; *when* the gizmo is shown
is the state of the tree's gizmo button (key `E`), which is not in the script.

What is not made by a call that takes them -- a part taken out of an imported model, a sum, a name given to another model -- is placed by `place`, which takes the same arguments and is written under its definition:

```python
part = place(part, position=(40, 0, 0))
```

A function that has an argument of that name of its own (`hole(position=...)`, `lattice(scale=...)`) keeps it and takes no placement arguments: a model it makes is placed with `place`. A profile, a polyline or a spline is
placed through its points, which are what the gizmo drags. Copies: [`instance`](handles.md#copies-shiftd-and-ctrld) takes `position` and `rotation`. Objects that depend on each other -- an operation and the parts it is made of -- are linked in the background: when one is moved, turned or scaled the others go with it as one group, and nothing of it is written in the script or shown in the tree.

## Viewport settings

```python
view.set_bounds([-10, -10, -10], [10, 10, 10], auto_scale=True)    # the region meshed (mm); it follows the models
view.set_resolution(10)                           # samples per mm
view.set_quality(8)                               # mesh accuracy, 1 (coarse) to 10
```

They are statements like any other and appear under *Render settings* in the tree. **The region follows your models**: with
`auto_scale=True` (the default, and written in the call so that it is in plain sight; `auto_scale=False` turns it off, as does the
*Auto scale* row of the tree) FielDes rewrites the numbers of the call, live, when a model reaches out of the region or the models have
become much smaller than it -- type `sphere(30)` where there was `sphere(3)`, or drag a model out of the region, and watch the region
grow. **A model that is moved, stretched or typed out of the region is taken in: the region grows to hold it.**
`auto_scale` also sets how finely each model is meshed: with it on, every model gets the resolution of the scene scaled by its size next to
the region (a small part beside a big one has samples enough across it); with it off, every model is meshed at the scene's resolution and
the region is exactly what you wrote.
For imports,
`view.set_bounds(*roi(parts))` sets the region to enclose them and
`view.set_resolution(roi_resolution(parts))` picks a resolution for the parts (each part is meshed at
its own); see [Region and resolution](step-import.md#region-and-resolution).

## Primitives

3D: `sphere`, `box`, `rounded_box`, `cylinder`, `cone`, `torus`, `pyramid`, `prism`; 2D: `circle`, `ring`, `rectangle`,
`rounded_rectangle`, `triangle`, `polygon`, and `profile` (any number of points: see [Profiles](profiles.md), which also has the 1D
`curve`); `extrude` turns a 2D shape into a solid and `path_extrude` sweeps it along a curve; `text` makes lettering; `emptiness` is the empty
shape. Free-form and analytic surfaces: `ellipsoid`, `elliptic_cylinder`, `hyperboloid`, `paraboloid`,
`quadric`, `extruded_curve`, `revolved_curve`, `helical_curve`, `helical_sweep`, `helical_revolve`,
`coil_spring`, `wave_block`. `half_space(norm, position=point)` is the solid on one side of a plane, with no end: not a shape to look at, and not in the menus, but what `intersection` and `difference` cut a body by
(Operations > Combining > cut_plane does that from the menus) and a region of a mesh zone, a support or a load.

**Every shape has one primitive, with that shape and nothing else.** `box(tuple(q - p for p, q in zip(a, b)), position=tuple((p + q) / 2 for p, q in zip(a, b)))` is the box between two opposite corners (a true distance
outside it, which matters for offsets and analyses); there is no centred box, no cube, no mitered box -- a `box` is a box. The 3D shapes stand
along z (a `cylinder` is centred on its `position`, a `cone` stands on it), the 2D shapes lie in the plane z = 0; one that stands another way is turned with
`rotate_x` / `rotate_y` / `rotate_z`, one that sits somewhere else is moved with `move`.

## Combining shapes

```python
union(a, b, c)            difference(a, b)           intersection(a, b)
blend(a, b, 0.5)          blend_difference(a, b, 0.5)        # smooth versions
offset(a, 1.5)            shell(a, 2.0)              clearance(a, b, 0.3)
loft(a, b, z0, z1)        morph(a, b, t)
```

and the field-based ones in [Fields](fields.md): `smooth_union`, `smooth_difference`,
`smooth_intersection`, `chamfer_union`, `offset_by(part, field)` (an offset that varies in space),
`thicken`, `shell_inside`, `round_edges`, `fillet`, `smooth`, `repeat`, `twist_z`, `bend_z`, `mirror_x/y/z`.

## Moving, rotating, scaling, deforming

`move`, `rotate`, `rotate_x/y/z`, `scale_x/y/z`, `scale_xyz`, `reflect_*`, `symmetric_*`, `shear_x_y`,
`taper_x_y`, `taper_xy_z`, `twirl_*`, `attract_*`, `repel_*`, `revolve_y`; array helpers `array_x`,
`array_xy`, `array_xyz`, `array_polar`, `array_polar_z`. A part imported from STEP can be moved, rotated,
scaled or mirrored with them and remembers where it came from, so `exclude()` (the exact STEP surface)
follows it.

### Snapping a body onto another

A snap puts one body onto another. You give it the faces (`select_surface`), the edges (`edge_at`) and the points (`corner_at`, `edge_point_at`, `circle_center_at`, `face_center`, `point`) that were made on **two
bodies**, in the order you select them, and the **first** body -- the one the first feature is on -- is moved onto the second. FielDes sorts them out itself:

- **the faces:** the body is turned by the least turn that makes its face lie against the other body's face -- the two facing each other, the direction in which the bodies do not go into one another; with a second face on
  each body, the turn about that contact lines them up as well (two flat faces of a box on the table's edge);
- **no face on one of the bodies:** the edges are made parallel (the least turn), and a place is only moved;
- **the points:** the body is moved so that its point is on the other body's point; a face or an edge that has no point of its own is met by its middle, so two faces alone meet middle to middle (a cone's base put on a cylinder's end, on its axis);
- **a feature that is on no body** -- a `point(position=(..., 0, 0))` of the scene -- is a place of the second body.

**A snap is a move, so nothing new is made.** The move is written where the gizmo writes one -- into the body's own `position=` and `rotation=` (see [Placement](#placement-where-an-object-is-how-it-is-turned-how-big-and-how-see-through)),
on top of the placement the body has -- so the mesh that is drawn is simply carried to its new place: no new model, no new calculation, and one undo takes it back. The numbers are `var()` numbers like the gizmo's, so the
gizmo drags them afterwards: a clearance between the faces, or a turn about the line they touch along, is that drag (or typing the numbers).

```python
bracket = box((20, 10, 5), position=(10, 5, 2.5))
plate = box((60, 40, 10), position=(30, 20, 5))
foot = select_surface(bracket, seed=(10, 5, 0), angle=5)       # the bottom of the bracket
foot_corner = corner_at(bracket, (0, 0, 0))                     # and its corner at the origin
top = select_surface(plate, seed=(30, 20, 10), angle=5)        # the top of the plate
plate_corner = corner_at(plate, (0, 0, 10))                     # and the plate's corner under it
```

Select `foot`, `foot_corner`, `top` and `plate_corner` (in this order) and press `S`: the call of the bracket reads

```python
bracket = box((20, 10, 5), position=(var(0), var(0), var(10)), rotation=(var(0), var(0), var(0)), scale=(var(1), var(1), var(1)))
```

and the places of the faces and points that were made on the bracket move with it -- `seed=(10, 5, 10)`, `(0, 0, 10)` -- in the same edit, so they stay on the bracket (a place that is a name and not three numbers is left, and
FielDes says so). A body that has an excluded part (see `exclude`) is moved as a whole, as it is by the gizmo.

**In FielDes: select, then press S.** Make the faces, edges and points you want on the two bodies (right-click a body: *Select surface*, the corners and edges, the centre of a face or a circle, and the rounded corner or
edge a rounding replaced -- see [Selecting surfaces](selecting-surfaces.md#corners-and-edges)), select all of them -- the ones on the body that moves first -- and press `S`. The points can be any points: the **centre of a circular
edge** (`circle_center_at`) or **of a face** (`face_center`) put two round parts on one axis:

```python
rim = circle_center_at(cylinder_part, (10, 0, 0))            # the centre of the bottom rim of a cylinder
base = circle_center_at(cone_part, (55, 0, 0))               # the centre of the base of a cone
cone_face = select_surface(cone_part, (42, 1, 0))
cylinder_face = select_surface(cylinder_part, (3, 2, 0))
# select cone_face, base, cylinder_face and rim, press S: the cone is placed under the cylinder, on its axis
```

## Arithmetic on fields

Shapes support `+ - * / **`, unary minus, `abs`, and the methods `.min(other)`, `.max(other)`,
`.sqrt()`, `.square()`, `.sin()`, `.cos()` and more. Union is `min`, intersection is `max`,
`difference(a, b)` is `a.max(-b)`:

```python
thick = part - 0.02 * result.von_mises      # grow the part where it is highly stressed
```

Numbers and shapes mix freely, and sequences of three numbers are points
(`cylinder(1, 12, position=(0, 0, 0))`, each coordinate may be a `var()` or a field).

**Field × field works like number × number**, pointwise -- a number is only a field with the same value everywhere:

```python
a = distance_to_point((0, 0, 0))
b = x_field() + 10
c = a * b                       # at every point: the distance times (x + 10)
d = 2 ** b                      # 2 to the power of the field
e = (a - 3) / (b + 1)           # NaN only where the divisor is zero
```

Nothing about it is unpredictable: the result at a point is the result of the same operation on the two numbers there. What
can surprise is the maths itself -- a divisor that reaches 0 or a negative value under a fractional power gives NaN at those
points, and a negative factor turns the sign (inside and outside swap where a *body's* values are multiplied by one).

The same is written as functions, which work in the model tree (drag, drop, the right-click menu: **Operation → Field math**) and
always make a **field**, also from bodies: `add_fields(a, b, ...)`, `subtract_fields(a, b, ...)`, `multiply_fields(a, b, ...)`,
`divide_fields(a, b, ...)`, `power_field(a, b, ...)`, `min_fields(...)`, `max_fields(...)`, `abs_field(a)`, `negate_field(a)`,
`sqrt_field(a)`, `square_field(a)`.

**A body keeps its true scale.** The values of a body are a distance to its surface, which a factor would stretch: `2 * sphere(5)`
is not a sphere of any size. To compute with the values of a body, make a field of it: **`field_from_body(part)`** has the same
number at every point as the body, but it is a *field* -- it is not drawn, it is not a part, and it can be multiplied, divided or
powered and still be a valid field to give to a lattice, an offset or an analysis. (Display it, and its icon in the viewport opens
the [field viewer](interface.md#the-field-viewer), which shows its values.)

**A field goes wherever a number goes** — that is the rule of the library, not a feature of a few functions:
`offset(part, 1.0)` and `offset(part, ramp(z_field(), (0, 40), (0.2, 2.0)))` are written alike. See
[Fields everywhere](fields.md#fields-everywhere) for where it holds and for the few numbers that must stay numbers (counts,
tolerances, resolutions). A **point** (`point(position=(x, y, z))`) is a model of its own and is accepted where a coordinate goes:
`distance_to_point(anchor)`.

## Low level: your own shapes from x, y and z

Everything above is built on one thing: a shape is a tree of arithmetic over the three coordinates, and the library is only a
collection of ready-made trees. The kernel's low-level interface (libfive documents it in Scheme: `define-shape`, `remap-shape`)
is there in Python, and you can write a shape from nothing but `x`, `y` and `z`.

**The short way: `low_level_field` and `low_level_body`.** You write a function of the coordinates; it is called once, with
`x`, `y` and `z` as fields, and what it returns is the field or the body:

```python
def ripple(x, y, z):
    distance = (x.square() + y.square()).sqrt()          # the distance from the z axis
    return (distance * 0.6).sin() * 3                    # a ring pattern, up to 3

waves = low_level_field(ripple)                          # a field (not drawn: display it, and its icon opens the field viewer)

def ball(x, y, z):
    return (x.square() + y.square() + z.square()).sqrt() - 20       # negative inside, zero on the surface

part = low_level_body(ball)                              # a body: drawn, a part like any other
rind = body_from_field(waves, 0.5)                       # a body from a field: where the field is below 0.5
```

In FielDes, **right-click → Parametric shapes → New field → low_level_field** (or **Parametric shapes → New 3D shape → low_level_body**) writes the function with a working
first logic -- the distance from the place you clicked -- and the call under it, and selects the model: change the logic in the
text and it runs again. A function of `x` and `y` alone (`lambda x, y: ...`) is a field that does not depend on `z`. `a.max(b)`,
`a.min(b)`, and the library's `maximum(a, b, c ...)` and `minimum(a, b, c ...)` stand for Python's `max` and `min`, which cannot
compare fields. **`body_from_field(field, level=0)`** and **`field_from_body(body)`** convert between the two.

**The long way**, as libfive's Scheme documents it (`define-shape`, `remap-shape`):

```python
from fieldes import *

cube = low_level_body(lambda x, y, z: maximum(x - 6, -6 - x, y - 6, -6 - y, z - 6, -6 - z))      # (define-shape (cube x y z) ...)

x, y, z = Shape.X(), Shape.Y(), Shape.Z()
turn = z * 0.14
twisted = cube.remap(turn.cos() * x + turn.sin() * y,        # (remap-shape (cube x y z) ...): ask the cube about
                     turn.cos() * y - turn.sin() * x,        # other coordinates, here turned about z by an angle
                     z)                                      # that grows with z
twisted
```

- **The coordinates** are `Shape.X()`, `Shape.Y()`, `Shape.Z()` (the same as `x_field()`, `y_field()`, `z_field()`, which the model tree
  lists as fields); numbers go where a tree goes.
- **The operations** are the operators `+ - * / ** %`, unary minus, and the methods `.min`, `.max`, `.abs`, `.sqrt`, `.square`,
  `.pow`, `.sin`, `.cos`, `.tan`, `.asin`, `.acos`, `.atan`, `.atan2`, `.exp`, `.log`, `.nth_root`, `.nanfill` and `.compare`.
- **`s.remap(x', y', z')`** gives the shape that, at `(x, y, z)`, has the value `s` has at `(x'(x, y, z), y'(...), z'(...))`.
  Every transform is a remap: `s.remap(x - 28, y, z)` is `s` moved 28 mm along x.
- **`s(x', y', z')`**, with shapes as the arguments, is the same shape as `s.remap(x', y', z')`, **evaluated in another way**. A remap is
  a substitution: a copy of `s` with the new coordinates is made for every use, which is what you want when `s` is used once (every
  transform). A call keeps `s` where it is, compiled once, and every call asks that one `s` at its point: use it where the same field
  is asked at **many places** (a smoothing, a pattern of copies, probing a part at points along a line) or where `s` is large -- a hundred
  remaps of a field of ten thousand nodes are a million nodes to build, optimise and hold, a hundred calls are one field. The values, the
  derivatives (so dragging), the pruning of the renderer and the picture are the same; measured against the remap, 48 copies of a
  300-sphere field draw 6 % faster and need a quarter of the memory.
- **A shape is a function and a tree you can look at**: `cube(10, 0, 0)` with numbers is a number (4.0), `print(cube)` the tree,
  `.optimized()` a simplified copy, `Shape.var()` a free number (the numbers you can drag are `var(...)`).
- What comes out is an **ordinary body** (or a field, if you use it as one): `union`, `difference`, `move`, a lattice, an analysis take it
  as they take a box. A shape made from a `max` is not an exact distance, so the operations that expect a distance (`offset`,
  `shell_inside`) give a size that is about right, not exact.

`examples/21_low_level.py` does this for a cube, a twist, a ball and a torus joined by a smooth minimum of its own, and a gyroid lattice.

## Your own functions: custom blocks

A function of your own that is there in every script — without importing it — is a **block**: put it in a `.py` file of the blocks
folder (Settings → Blocks folder). See [Custom blocks](blocks.md). (A function you need in one script only is an ordinary
function of that script, or a module next to it: `from bracket import make_bracket`.)

## Units

Everything is millimetres, except where the function says otherwise. A STEP file's own units are
converted on import (`units='mm'` by default); STL/OBJ/PLY/OFF files that do not say what their numbers mean are read in the length unit of **Settings → Units**
(millimetres by default; `file_units=` says another); analyses use N, mm and MPa, and thermal analyses W, mm and °C.

**Settings → Units** chooses the units numbers are *shown* in -- length (mm, cm, m, in, ft, µm), force (N, kN, lbf, kgf), stress and pressure (MPa, GPa, kPa, Pa, bar, psi, ksi), mass (kg, g, t, lb)
and temperature (°C, K, °F) -- on the ruler, the cards and colour bars of results, the value under the cursor, the work plane and the section view, and the length unit **mesh files are written in** (`export_mesh(..., unit='in')`
overrides it). The script itself, and the solvers, always work in mm, N, MPa, kg and °C, so a script means the same on every machine; `fieldes.units` converts between them
(`units.convert(25.4, 'mm')` is `(1.0, 'in')` while inches are chosen).

## Errors, printing, long computations

- `print(...)` goes to the [output pane](interface.md#the-output-pane). So does the value of a last
  expression that is not a shape.
- An error shows its traceback there and underlines the line in the editor; what ran before it is
  still displayed.
- Operations that take time report progress: imports, analyses and optimisations show a bar, and
  `progress(fraction, "text")` does the same for your own loops.
- Most expensive constructions are [cached](caching-and-performance.md), so editing the last line of a
  script does not redo the import or the analysis above it.
- **Breakpoints** (`F9`) stop the run before a statement so you can look at what has been built.

## Using the library outside the application

```python
import os
os.add_dll_directory(r"C:\path\to\FielDes")       # the folder holding fieldes.dll
from fieldes import *

part, (lo, hi) = import_model("bracket.step")[0]
print(mass_properties(part, density=2.7, lower=lo, upper=hi)["mass"], "g")
part.save_stl("bracket.stl", lo, hi, resolution=4)
```

`view.set_*` are remembered in `view.settings` and used by nothing. `python scripts/run_example.py
script.py` runs a whole script this way.
