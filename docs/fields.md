# Fields and regressions

Every shape in FielDes is a **field**: a number at every point in space. A solid is where its field is
negative. But any other field — a distance, a ramp, the stress of an analysis, a regression of measured
data — is a shape too, and can be used anywhere a number or a shape is used. That is the point of the
program: *anything can drive anything*.

```python
part  = sphere(30)
depth = depth_below(part)                      # 0 at the surface, 30 at the centre
t     = ramp(depth, (0, 30), (2.0, 0.6))       # 2 mm walls at the skin -> 0.6 mm inside
lat   = lattice(part, cell_periodic('gyroid'), cell_size=8, thickness=t, skin=1.5)
```

Fields are evaluated lazily and exactly: nothing is sampled onto a grid (except where a function says it
is — `sample_grid`, `mass_properties`, `exact_distance`). Every function here is in the
[library reference](reference.md#fields).

- [Fields everywhere](#fields-everywhere)
- [Points and surfaces](#points-and-surfaces)
- [Coordinates](#coordinates)
- [Distances](#distances)
- [Value maps](#value-maps)
- [Geometry from fields](#geometry-from-fields)
- [Exact distances](#exact-distances)
- [Measuring a part](#measuring-a-part)
- [Data as fields](#data-as-fields)
- [Regressions](#regressions)
- [Colouring by a field](#colouring-by-a-field)
- [Evaluating fields in a script](#evaluating-fields-in-a-script)

## Fields everywhere

**Wherever a number goes, a field goes.** This is the rule of the library: a size, a radius, a thickness, a spacing, a
blend, an offset, a scale — anything that you would write as `2.5` — can be a field instead, and the function evaluates it
where it needs it. `offset(part, 1.0)` grows a part by a millimetre everywhere;
`offset(part, ramp(z_field(), (0, 40), (0.2, 2.0)))` grows it by 0.2 mm at the bottom and 2 mm at the top. The two are
written alike; the second is not sampled onto a grid, not meshed first, and not slower to write.

```python
anchor = point(position=(52, 8, 6))                         # a point: a model, and a value wherever a coordinate goes
swell  = ramp(distance_to_point(anchor), (0, 60), (4.0, 0.3))
grown  = offset(plate, swell)                    # 4 mm near the anchor, 0.3 mm far from it
joined = smooth_union(post, block, ramp(x_field(), (80, 140), (0.5, 8.0)))   # a blend that is sharp here and round there
foam   = lattice(core, cell_periodic('gyroid'), cell_size=ramp(x_field(), (160, 220), (16, 6)), thickness=1.0)
```

(`examples/18_fields_everywhere.py` runs these three.) In the [model tree](interface.md#the-model-tree) you do not have to type it:
**drag a field's row onto an operation** and it takes the place of one of the operation's numbers. Where it works, in short:

| | A field is accepted for |
|---|---|
| **Geometry** | every dimension of every primitive and every transform (`sphere`, `box`, `cylinder`, `move`, `rotate*`, `scale_*`, ...: they are tree arithmetic, a field is a tree); `offset`, `thicken`, `shell_*`, `offset_exact`, `shell_exact`, `round_edges`, `fillet` (the size), `smooth` (the radius), `smooth_union` / `smooth_intersection` / `smooth_difference` and `union_all` / `intersection_all` (the radius or blend), `repeat` (the spacing), `twist_z`, `bend_z` |
| **Fields** | `ramp`, `normalize` (the ranges), `attractor` (the radius, and a point or several points as the centre), `noise_field` (the scale and the amplitude), `distance_to_point`, `distance_to_plane`, `radial_field`, `angle_field`, `polar_field` (the centres, a point works too), `mass_properties` (the density) |
| **Lattices** | `thickness`, `radius`, `density`, `skin`, `blend`, `skin_blend`, and **`cell_size`**: a graded cell size blends lattices a factor of two apart (it may change by a factor of up to 16 over the part), for any periodic cell including `cell_custom` |
| **Analyses** | `Material(E=..., density=..., conductivity=..., expansion=...)` (the property at every point of the part), `force(region, ..., profile=field)` (how the total is spread over the surface), `fixed_temperature(region, field)`, `convection(region, h_field, ambient_field)`, `heat_input` / `heat_generation(..., profile=field)`: tetrahedral elements, see [Analysis](analysis.md#fields-in-analyses) |

**What can never be a field** — a number that is not a *length-like value at a place*: counts (`array_x(shape, 3, ...)`, the
number of modes, iterations, steps), resolutions and element sizes, tolerances, seeds, a Poisson's ratio or a yield
strength, the numbers of a flow (its fluid, inlets, outlets and walls: the flow solver takes numbers). A function says so
when it is given a field there (`TypeError: ... is a number`), never silently.
A **constant field through every numeric slot of the library gives exactly what the number gives** (checked on 98 slots).

The kind of thing a value is — a 3D shape, a 2D shape, a field, a surface, a point — is shown by its colour and icon in
the [model tree](interface.md#the-model-tree). A field is not a body, so **nothing of it is drawn in the viewport**: select it in
the model tree, or click its **icon** in the viewport (a green icon, with the field's name over it, at the place of the object it was made from), and the
[field viewer](interface.md#the-field-viewer) opens: a disc through the field with the field's value at every point -- size it with the radius slider and move it
with its arrows and dot to see the field in 3D. The eye of the field in the tree shows or hides its icon and its viewer.

## Points and surfaces

A **point** is a model: `anchor = point(position=(52, 8, 6))` is drawn as a dot (the middle point of a gizmo: click it and its full gizmo shows), and goes wherever a coordinate
goes — `distance_to_point(anchor)`, `attractor(anchor, 30)`, `radial_field(anchor, 'z')` — so a design can be driven from
a point you drag. `anchor.xyz` is its coordinates (they follow the gizmo). A point reads as its three coordinates **wherever a
position goes** -- `sphere(5, position=anchor)`, `move(part, anchor)`, `distance_to_line(anchor, (0, 0, 1))` -- and in the model tree you
can **drag a point onto an operation** to put it in the place of a position written in the call
(`distance_to_point((5, 5, 5))` → `distance_to_point(anchor)`).

A **surface** is the zero set of a field with no body behind it: `plane(normal, position=point)`, `sphere_surface(radius, position=center)`,
`cylinder_surface(radius, axis, position=center)`, `wave_surface(amplitude, period, axis, position=(0, 0, height))`. It is drawn as the sheet itself (one layer of triangles, no thickness),
and the right-click menu makes them (*Primitives → New surface*). A surface is a field like any other: `distance_to_surface(sheet)`,
or `lattice_surface_conform(sheet, ...)` for a lattice that follows it.

Both are in the right-click menu of the viewport: *Primitives → New point* and *Primitives → New surface* write the call where you clicked.

## Coordinates

| | |
|---|---|
| `x_field()`, `y_field()`, `z_field()` | the coordinates (mm) |
| `radial_field(center, axis)` | distance from the axis through a point (cylindrical radius); right-click a point to make it, as for `distance_to_point`; the influence of the point is its radius -- the distance from the tube of that radius round the axis: negative inside it |
| `angle_field(center, axis)` | angle around an axis, −π..π |
| `polar_field(center, axis)` | angle from an axis, 0..π (spherical coordinates) |

`ramp(z_field(), (0, 50), (2, 0.5))` is 2 at z = 0, falling to 0.5 at z = 50.

## Distances

| | |
|---|---|
| `distance_to_point(p, radius=None)`, `distance_to_points(points)` | Euclidean distance to a point / the nearest of several; with a radius -- or the influence of the point, `point(position=(x, y, z), influence=r)`, which is the radius in mm -- the distance from the **sphere** of that radius round the point: negative inside it (-r at the point), 0 on it, positive outside, a sphere's value as a field |
| `distance_to_line(point, direction)`, `distance_to_segment(a, b)`, `distance_to_polyline(points, closed)` | to lines and curves |
| `distance_to_plane(point, normal)` | signed distance to a plane |
| `distance_to_surface(shape)` | unsigned distance to a shape's surface |
| `depth_below(shape)` | depth below the surface: 0 on it and outside, growing inward |
| `signed_distance(shape)` | the shape's field, by name |
| `attractor(points, radius, falloff='smooth', strength=1)` | `strength` at the points (or at a curve's distance field) falling to 0 at `radius` (`'linear'`, `'smooth'`, `'gauss'`) |

**How good a distance is a shape?** Primitives are exact. Booleans, blends and warps give fields that are
only *roughly* a distance (flat or square-cornered outside a box's edges). `gradient_magnitude(shape)` is
1 for an exact distance and far from 1 where it is not. Where it matters, `exact_distance(shape)` turns it
into a true one (see [below](#exact-distances)). Imported STEP parts are accurate near their faces.

## Value maps

| | |
|---|---|
| `ramp(field, (a, b), (va, vb), clamped=True)` (`remap_field`) | linear map, clamped by default |
| `clamp(field, lo, hi)` | limit |
| `normalize(field, lo, hi)` | [lo, hi] → [0, 1] |
| `lerp(a, b, t)` (`mix`) | interpolate; `t` may be a field |
| `smoothstep(field, e0, e1)`, `step_field(field, edge)` | smooth and sharp steps |
| `wave(axis, period, amplitude, phase)` | a 3D wave: the height above a wavy sheet, `z - amplitude * sin(2 pi s / period + phase)` along `axis` -- zero on the sheet, so the viewer disc changes as it is dragged up and down |
| `noise_field(scale, octaves, seed, gain, lacunarity, amplitude, kind, warp)` | noise, five kinds: `'perlin'` (soft hills, the default), `'billow'` (puffy humps), `'ridged'` (sharp ridges), `'cellular'` (Worley: bubbles and pits) and `'cracks'` (the web between the cells). `scale` can be three sizes, `(40, 4, 4)`, to stretch it into streaks, or a field; `warp` bends the pattern (marble, flowing shapes). `part - 0.3 * noise_field(4)` is an organic texture. Perlin with four octaves stays mostly inside ±0.3: `amplitude` sets how strong it is |
| `sum_fields(*fields)` | sum |
| `add_fields`, `subtract_fields`, `multiply_fields`, `divide_fields`, `power_field`, `min_fields`, `max_fields` | arithmetic on any number of fields (and numbers) at every point: `a + b`, `a - b`, `a * b`, `a / b`, `a ** b` as functions, in the model tree's **Operation → Field math** |
| `abs_field`, `negate_field`, `sqrt_field`, `square_field` | the same on one field |
| `field_from_body(body)` | the values of a body as a **field**: not a body, not drawn, free to be multiplied (a body itself always keeps its true scale) |
| `body_from_field(field, level=0)` | the other way: a **body** where the field is below `level` (its surface where it equals `level`): drawn, a part like any other |
| `low_level_field(logic)`, `low_level_body(logic)` | a field or a body from your own function of the coordinates, `logic(x, y, z)`, called once with x, y and z as fields: see [Low level](scripting.md#low-level-your-own-shapes-from-x-y-and-z). Right-click → Parametric shapes → New field → low_level_field writes the function and the call for you |
| `maximum(a, b, ...)`, `minimum(a, b, ...)` | the largest or smallest of several fields at every point (Python's `max` and `min` cannot compare fields) |

and the arithmetic of [Scripting](scripting.md#arithmetic-on-fields) (`+ - * / **`, `abs`, `min`, `max`, …): field × field and
2 ** field work like number × number, at every point.

## Geometry from fields

| | |
|---|---|
| `offset_by(shape, distance)` | offset by a distance that **may be a field**: `offset_by(part, 0.02 * stress)` |
| `thicken(field, thickness)` | a wall centred on the zero surface of a field (a plane, a TPMS, a skin); thickness may be a field |
| `shell_inside / shell_outside / shell_centered(shape, t)` | hollow shell inward, skin outward, or straddling the surface |
| `smooth_union / smooth_intersection / smooth_difference(a, b, radius)` | rounded booleans |
| `chamfer_union(a, b, size)` | 45° chamfered union |
| `union_all(shapes, blend=0)`, `intersection_all(shapes, blend=0)` | many shapes at once |
| `repeat(shape, spacing, center)`, `repeat_polar(shape, count, center, axis)` | infinite grid / polar repeat |
| `mirror_x / _y / _z(shape, x)` | mirror-symmetric copy |
| `twist_z(shape, degrees_per_mm, center)`, `bend_z(shape, radius, center)` | deformations (the rate may be a field) |

## Surface texture: texture()

`texture(body, pattern, depth, size, region, fade, seed, axis, radius, side)` lays a small-scale pattern of bumps and pits on the surface of a body -- sandpaper, a grip, a leather grain -- on all of it or only where
`region` says. It is the body's field moved by a height, so it needs no mapping onto the face, has no seam and works on any shape; the texture can be as fine as the render is (about four samples to the grain: a 0.8 mm grain on a
40 mm face renders in a few seconds at resolution 8).

```python
top = select_surface(part, seed=(20, 20, 10), angle=5)
gripped = texture(part, 'grit', depth=0.3, size=0.8, region=top, fade=1.5)     # sandpaper on the top face, smooth at its edges
```

| `pattern` | what it is |
|---|---|
| `'grit'` | sandpaper, sandblasting: small sharp grains of every size round `size` |
| `'stipple'` | the orange peel of a moulded part: round pits about `size` across |
| `'leather'` | grooves between cells of about `size`, with a fine grain on them |
| `'ribs'` | grooves of a pitch `size`, across `axis` (`axis='x'` on a face that faces up gives ribs that run along y) |
| `'dimples'` | a three-dimensional egg carton of pitch `size`, the same on any face |
| `'knurl'` | the diamonds of a knurled grip round `axis`; `radius=` is the radius it goes round, which sets a whole number of teeth |
| a field | your own: a height of about -1 .. 1 (`noise_field(2, kind='ridged')`, a `wave` ...) |

`depth` is the height from a pit to a bump (mm). `side='both'` puts the bumps outside and the pits inside the surface, `'in'` only cuts into it -- the part stays inside its size -- and `'out'` only adds. `region` is a
selected surface (`select_surface`, `surface_from_bodies`), or a body or a field that holds the places to texture; the texture fades out over `fade` mm (the size, by default). In FielDes, select the body (and a surface)
and choose *Operations → Texturing → texture*. The `size` is a number; the `depth` can be a field, so a part can be rougher where another field says.

## Excluded regions: exclude()

`exclude(shape, region, ...)` locks the places of a shape that lie inside the regions (any shapes: where their field is
negative). It cuts the shape into **two fields that are always united again**: the *free field*, the shape outside the
region, which every later operation reshapes, and the *locked field*, the shape inside the region, which none of them
touches. It works on **every shape and every field** — a box, a lattice, a result of other operations. For a part
imported from a STEP file the locked field is the part's own exact surface, meshed directly from the file and made a
field, instead of the import's fit; see [STEP import](step-import.md#putting-the-exact-surface-back-exclude).

```python
part = exclude(part, sphere(12, position=(0, 0, 6)))       # inside the sphere the part is locked
light = shell(part, 2)                            # shelled everywhere else; the sphere's part is as it was
final = union(light, bracket)                     # the bracket is not added inside the sphere either
```

What an excluded shape does with the rest of the library:

| Operation | What happens |
|---|---|
| `offset`, `shell`, `thicken`, `shell_*`, `offset_by`, `offset_exact`, `shell_exact`, `round_edges`, `fillet`, `smooth`, `inverse`, `lattice`, `fill`, `topology_optimization` and the other topology optimisations | works on the whole shape, then the locked field is put back: inside the region the shape is as it was |
| `union`, `intersection`, `blend*`, `morph`, `smooth_*`, `chamfer_union`, `union_all`, `intersection_all` | the same, for the locked fields of every excluded shape given |
| `difference(a, b)`, `clearance`, `blend_difference`, `smooth_difference` | the locked fields of `a` (a tool that is excluded is only subtracted) |
| `move`, `rotate*`, `scale_*`, `reflect_*`, `position=` / `rotation=` / `scale=` | the whole thing moves: the locked field and its region go with the shape |
| `array_*`, `symmetric_*`, `repeat*`, `mirror_*`, `loft*`, `extrude`, `twist_z`, `bend_z`, `taper_*`, `shear_x_y`, `attract_*`, `repel_*`, `twirl_*`, `revolve_y`, `handles` | would separate the two fields (copy or deform them differently), so they raise an `ExcludedError` — do them first and `exclude()` the result |
| analyses, `colored`, `render_cache`, `lock`, queries (`volume_of`, `evaluate`, ...) | see the whole shape; `colored` and `lock` keep it excluded |

Raw field arithmetic (`a + b`, `a.min(b)`, `a.max(b)`) is not an operation of the library: it works on the whole field
and gives a plain shape. The table lives in `fieldes/stdlib/excluded.py`, and every
function of the library is in it.

## A body is a distance, a field is anything

What makes a **body** a different type from a **field** is its field. A field is any value at every point of space (a ramp, a stress, noise); the field of a body is always the **true signed distance** to its surface
(mm: negative inside, 0 on the surface, the distance to the surface outside), whatever made the body -- a box, a union, a difference with a blend, a smoothing, an offset, a scale that is not the same in every direction, an
optimized part, an import. Everything the library returns that is a body is a `Body`; nothing can return a body that is not a distance, and a function written tomorrow is covered without a line about it, because
the type is kept at one place, the door of the library (`fieldes/stdlib/body_law.py`), not by each operation.

`body.field` is that distance, and it is what every reading of a body is: `body(x, y, z)`, `evaluate`, `sample_grid`, `field_range`, the field viewers, and every function that makes a field from a body
(`distance_to_surface`, `depth_below`, `normal_field`, `wall_thickness` ...). A function that reads fields says so with `fn._reads_field = True`, as it says what it takes with `fn._takes`. A field read as it
is: a ramp's values are its own, and arithmetic of a body with a field is a field. The arithmetic of a body with a number or another body (`body - 1`, `-body`, `a.min(b)`) is a body.

The distance has no formula for the inside of a union, a difference or a smoothing (the nearest point of the surface may lie on a crease: a search), and the numbers of the body's `var()`s change without a run
of the script. So the field is made from the surface of the body, finely meshed (200 samples across it: a cell of a half percent of its size, edges and corners kept), and the kernel's exact distance to those
triangles -- a closest-point search, nothing sampled onto a grid --, made the first time something reads it, for the numbers the body has then, and kept with the body. A body that carries its distance already (an
optimization result, an imported part, the complement of a body, a placed copy of one of those) gives it as it is. **The tree** a body is made as (`body.ptr`) is what is meshed -- the viewport, the exports, the
analyses -- and what the library builds the next body from: its zero set is the surface, which is all a drawing and a boolean need, and it is the same surface as the zero set of `body.field`, so nothing is slower to
draw. A body with no extent (open on a side) is meshed in the region of the scene.

`tests/internal/body_field_checks.py` checks it: every kind of body is a `Body`, every function of the library is under the law (and one that nothing names is too), and for every kind of body the field has the
sign of the tree, the gradient 1, the formula where there is one, the same surface meshed at half the samples, and is what `body(x, y, z)`, `evaluate` and `sample_grid` read.

## Exact distances

Offsets, shells and fillets of a shape with only a *rough* field (booleans, blends, deformations) come
out stretched at edges. The `_exact` versions read the **true** distance to the surface from the shape's
own field, and nothing is meshed: from each point they walk along the field's gradient to the surface (two Newton steps, each a
handful of calls of the field) and the distance is the length of that walk. The gradient is the field's **symbolic derivative**
(`Shape.partial(axis)`: the kernel derives the field's expression by the rules of calculus, so the renderer's bounds on it are the
derivative's own); a field with a native field in it (a mesh's distance) has none, and its gradient is a difference of calls. It is exact for a
field that is a distance already, for a sphere, a cylinder, a plane, and for the edge and the corner of a box; where faces meet at some
other angle it is a little off (a few tenths of a per cent in the volume of a fillet or of a rounded box). It is made within `reach` of
the surface and the shape's own field stands beyond it, so a mesher skips every cell outside that band. **Where the field is not a distance
at a point it is left as it is** -- the test is that a walk along the gradient by the field's value ends on the surface: above the cut of
`difference(box, cutter)` where the cutter reaches out beyond the box, the field is the distance to the cutter's walls carried up past the
box, walls that are not there, and a ball "too wide for the slot" between them is not a ball too wide for the part's slot:

| | |
|---|---|
| `exact_distance(shape, reach=None, bounds=None)` | the shape with an exact signed distance within `reach` of its surface (default a quarter of its size) |
| `offset_exact(shape, distance)` | uniform offset along true normals, round at edges |
| `shell_exact(shape, thickness, side='inside'\|'outside'\|'center')` | uniform hollow shell |
| `round_edges(shape, radius)` | rounds every convex edge and corner |
| `fillet(edge_1, edge_2, ..., radius=2)` | rounds (a convex edge) or fills (a concave one) ONE edge, the one you selected -- `edge_at(body, (x, y, z))`: a line along a straight edge, a closed curve for a circular one or any other edge, followed along the surface -- exactly that edge, with the rolling ball of the radius (a number, a `var()` or a field); the edge knows its body (`fillet(body, edge, radius)` names it too, in any order). Where the two faces are flat across the round (a box edge, a rim, a hole's mouth, a stadium, a slot) the rounded corner is exact, turned about a circle or run along straight runs, arcs or any other line; where a face curves across it, it is made from the body's field. Made from the edge as the script last ran, so a handle of the body moves it when the script runs again at the end of the drag |
| `fillet(shape, radius)` | fills every concave edge and corner (no edge given) |
| `chamfer(edge_1, edge_2, ..., size=2)` | a flat cut `size` along each of the two faces from ONE selected edge (a convex edge is cut off, a concave one filled): a plane along a straight edge, a cone round a circular one; made from the edge as the script last ran, so a handle of the body moves it when the script runs again at the end of the drag |
| `smooth(shape, radius, steps=1)` | smooths the surface without taking material off the body: features smaller than about `radius` go, flat and gently curved faces stay where they are (the average of the body's distance over the six points a radius away: of the distance of the body, which is what it is taken of, it keeps the material -- the optimized part lost 4.5 % of its volume when the average was taken of its density); more `steps` smooth further. A field like any other (the average of six copies of the body's exact distance moved by the radius; more steps are one smoothing at a larger radius, so six copies whatever the steps), so nothing is measured or meshed in it; the optimized part of a topology optimization is smoothed as the surface it is (Taubin's filter, which does not shrink it, and the exact distance of the result), which keeps its volume and its pieces |

`round_edges` (and `fillet` where a face curves across the round) roll a ball of the radius in the material and in the air: the centres of the ball are where the field is
`-radius` (or `radius`), and the surface of the result is a radius from them -- also read from the field, by the same walk. `reach` (mm)
is how far from the surface the distance is made; an offset, a shell and a rounding ask for as much as they need. The old arguments
`resolution` and `margin`, which belonged to the mesh, are gone.

## Measuring a part

| | |
|---|---|
| `mass_properties(shape, density, lower, upper, resolution)` | a dict: `volume` (mm³), `mass` (density in g/cm³ → g), `centroid`, `fill_fraction`, `samples` |
| `volume_of(shape, lower, upper, resolution)` | volume in mm³ by grid sampling |
| `wall_thickness(shape, max_thickness=20)` | local wall thickness: the chord through the material along the normal |
| `overhang_angle(shape, build_direction)` | angle (degrees) between each downward-facing surface and the build plate: 0 = worst overhang, 90 = vertical or up |
| `overhang_mask(shape, limit=45, build_direction)` | 1 where a surface overhangs more than `limit`, else 0 |
| `curvature_field(shape, step)` | mean curvature (1/mm; positive where convex) |
| `normal_field(shape)`, `gradient_field(shape)`, `gradient_magnitude(shape)` | the unit normal and gradient as three fields / the gradient's length |
| `field_range(field, body, lower, upper, n=24)` | (min, max) of a field over a box (only inside `body` if given) |
| `evaluate(field, point_or_points)`, `sample_grid(field, lower, upper, n)` | numbers |

Colour a part by `wall_thickness` or `overhang_angle` and read values with the mouse
([Legends and probing](interface.md#legends-and-probing)); `examples/02_inspect_a_part.py` does exactly
that.

## Data as fields

Measured or simulated data become fields so they can drive geometry:

| | |
|---|---|
| `field_from_points(points, values, neighbours=8, power=2)` | inverse-distance-weighted average of the nearest `neighbours` samples; handles hundreds of thousands of samples; stays within the samples' range |
| `field_from_csv(path, x, y, z, value, neighbours, power, delimiter, scale)` | the same from a CSV (columns by name or index; `scale=1000` for metres → mm) |
| `interpolate_field(points, values, smoothing=0, method='rbf'\|'idw')` | passes through the samples (radial basis functions, up to a few hundred points, or IDW) |
| `fit_field(points, values, degree=2)` | least-squares polynomial in x, y, z → `FieldFit` with `.field`, `.r2`, `.rmse` |

Exported stresses or temperatures from another simulator, a pressure map, a CT scan's density: all are a
CSV away from being a field.

## Regressions

A regression is fitted to (x, y) data and then applied to numbers **or to fields** — typically a distance
field — giving a field that drives an operation.

```python
t_of_depth = fit([(0, 2.0), (5, 1.4), (15, 0.9), (30, 0.6)], model='pchip')
print(t_of_depth)                          # equation and goodness of fit
thickness = t_of_depth(depth_below(part))  # a field
```

`fit(x, y=None, model='poly', degree=2, clamp=True)` accepts `[(x, y), …]`, `(xs, ys)` or `{x: y}`;
`fit_csv(path, x_column, y_column, …)` reads a CSV. Models:

| `model` | |
|---|---|
| `'linear'`, `'poly'` (with `degree`) | a + bx, polynomial |
| `'exp'`, `'exp_offset'`, `'power'`, `'log'`, `'logistic'` | parametric models |
| `'interp'`, `'spline'`, `'pchip'` | straight lines, natural cubic spline, shape-preserving cubic (no overshoot between points — good for thicknesses) |
| `'auto'` | the best of the parametric models by corrected AIC |

A regression **holds its end values** outside the data range (`clamp=True`), so a field never runs off
to unphysical values. The result has `model`, `params`, `r2`, `rmse`, `equation`, `domain`, and `.table(n)`,
`.residuals()`.

## Colouring by a field

```python
colored(part, wall_thickness(part), range=(0.8, 3.0), label="wall thickness, mm")
```

`colored(shape, field, range=None, label=None, colormap='turbo')` makes the viewport paint the shape by the
field — geometry is unchanged. The colour bar appears as a legend bottom right; hover the model to read
the field's value. Analysis results and the STEP fit deviation use it.

## Evaluating fields in a script

A shape is callable: `part(x, y, z)` returns its field at a point. `evaluate(field, points)` does many at
once, and `sample_grid` gives a grid. See [Scripting](scripting.md#a-shape-is-a-field).
