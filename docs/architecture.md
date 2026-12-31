# Architecture

FielDes has three layers, in three folders. Each can be used without the ones above it.

```
   app/        Qt application  (FielDes.exe)        GPL-2.0-or-later
     │  embeds Python, draws the viewport, edits the script
   python/     Python library  (import fieldes)     MPL-2.0
     │  Shape, the standard library, STEP/mesh import, fields, analysis front ends
   kernel/     C++ kernel      (fieldes.dll)        MPL-2.0
        expression trees, evaluators, meshing, STEP reconstruction, FEM solvers
```

- [The kernel](#the-kernel)
- [The Python library](#the-python-library)
- [The application](#the-application)
- [How a script becomes a picture](#how-a-script-becomes-a-picture)
- [How the STEP importer works](#how-the-step-importer-works)
- [The exact tessellator](#the-exact-tessellator)
- [Files FielDes writes](#files-fieldes-writes)
- [Environment variables](#environment-variables)
- [Origins and licences](#origins-and-licences)

## The kernel

`kernel/` is C++17, built as the shared library `fieldes.dll` (and a small `fieldes-stdlib.dll` of
C++-defined shapes). It descends from **libfive**, Matt Keeter's kernel for implicit modelling.

| Folder | Holds |
|---|---|
| `src/tree`, `include/libfive/tree` | The expression **tree**: immutable, hash-consed expressions of `x, y, z` and constants/variables; serialisation; the structural **content key** used by every cache; `expose` (the kernel call behind `handles()`: turns the numbers that place surfaces into variables) |
| `src/eval` | Evaluators for trees: point, array (SIMD), interval, derivative, and feature-aware evaluation; a **call** runs the field it calls on evaluators of that field's own (`Callee`, one per distinct called field, shared by every call site of a deck) |
| `src/render/brep` | The meshers: dual contouring, simplex and hybrid, with an octree/xtree that splits regions until a cell is 1/resolution. Where an oracle is on the tape (a mesh's distance costs about a microsecond a point) the dual contouring finds the surface along an edge by bisection (10 points) instead of 4 stages of 16 |
| `src/render/discrete` | Heightmaps and voxels |
| `src/oracle` | *Oracles*: nodes of a tree that are evaluated by code instead of by arithmetic (fitted surfaces, meshes, FEA results, data fields), with per-point memoisation |
| `src/solve` | The small solver that turns a drag in the viewport into changes of `var()` numbers |
| `src/step` | STEP: parser, assembly structure, geometry, per-face reconstruction, B-spline fitting, **reconstruction to CSG**, units, and the exact **tessellator** (see below) |
| `src/mesh_import` | STL/OBJ/PLY/3MF/glTF/FBX/OFF/DXF → cleaned triangles → exact signed-distance oracle (spatial search structure, generalised winding numbers) |
| `src/fields` | Field oracles: distance to curves, wall thickness, curvature, scattered data, noise |
| `src/lattice` | Graph lattices (beams along a graph) |
| `src/fea` | The finite-element solvers: voxel hexahedra, body-fitted **tetrahedral meshing** (isosurface stuffing), static, modal and thermal analysis, topology optimisation, multigrid and PCG |
| `stdlib` | Shapes defined in C++ |

### The call node: a field asked at a computed point

`CALL` (opcode 33, `Tree::call`, `libfive_tree_call`, and `f(x', y', z')` in Python) is the value a field `f` has at the point `(x', y', z')`
computed from `x, y, z`. It is what `remap` means, evaluated in another way. A **remap** is a substitution: `flatten` expands it into a copy
of `f` for every place it is used, which is right when `f` is used once (every transform) and wrong for a field asked at a hundred places
(a smoothing, the images of a symmetry, an assembly's repeated parts, a probe along a line: a hundred copies of a big field are a hundred
times the nodes to build, optimise and hold). A **call** keeps `f` as it is: its `Deck` is compiled once into a `Callee` (shared through the
`CalleeRegistry` of the top-level deck, so a field called from many sites, or from inside another called field, is one), and the evaluators of
the caller run it on the arguments' values. `Tree::flatten(share, Calls::Inline)` expands calls like remaps (what the classic consumers get);
`Calls::Keep`, which `walk()`, `optimized()` and the `Deck` use, keeps them and flattens the called field once on its own.

Every evaluator knows it. The array evaluator runs the callee on the points; the derivative evaluator seeds the callee's x, y, z derivatives with
the arguments' (the chain rule), also when the derivatives are those with respect to the `var()`s (so dragging a handle works through a call);
the feature evaluator combines the callee's feature lists (sharp edges); the interval evaluator runs the callee over the box the arguments
reach and **shortens the callee's tape for that box** (`Tape::calls`, one per call site), so the renderer's pruning goes into a called field.
An oracle that is substituted (`flatten` of a remap over an oracle) is called, not rebuilt: there is no transformed oracle. `Tree::optimized()`
counts the ways to reach a node, including through the arguments of a call, before it decides to optimise a graph.

The C API is `kernel/include/libfive.h`; the Python library calls it through `ctypes`.

## The Python library

`python/fieldes/` — `from fieldes import *`.

| File | Holds |
|---|---|
| `ffi.py` | Loads `fieldes.dll` (found through `FIELDES_DIR`, next to the package, or on the path) and declares the C API |
| `shape.py` | `Shape`: the wrapper of a tree, operators, evaluation, `save_stl`, `get_mesh` |
| `view.py` | `view.set_bounds / set_resolution / set_quality` |
| `stdlib/shapes.py`, `csg.py`, `transforms.py`, `text.py`, `surfaces.py` | Primitives, booleans, transforms, lettering, closed-form surfaces |
| `stdlib/cad_import.py` | STEP import, `roi`, `roi_resolution`, `poor_fit_region`, the exact surface of a part as a field, `auto_exclude`, the import cache |
| `stdlib/excluded.py` | `exclude()` and the lock mechanism: what every function of the library does with an excluded shape |
| `stdlib/mesh_import.py` | Mesh import |
| `stdlib/fields.py`, `regression.py` | Fields, regressions |
| `stdlib/fieldargs.py` | The helpers that let a function take a number *or a field* (`number_or_field`, `positive`, `present`, ...), and the decorators that mark what a function returns (`returns_field`, `returns_body`) |
| `stdlib/points.py` | `Point` and `Surface` (models of their own), `point()`, `plane()`, `sphere_surface()` ..., and `displayed()`: how a profile, a surface, a point and a field are drawn |
| `kinds.py` | What a model *is* (`kind_of`: solid, profile, field, surface, point, simulation, conditions, cell, selection, import) and the colour of each; the kernel's `libfive_tree_axes` tells a 2D shape from a 3D one |
| `blocks.py` | The custom blocks: the files of the blocks folder, hot reload by modification time, what the editor and the menus are told about them |
| `pyenv.py` | The Python environment from the console: `pip install / uninstall / list / show / freeze` into the user's folder of packages (through the pip wheel that ensurepip carries) or into the environment in use, `env use / new / list`; puts those folders on `sys.path` when a script runs (`runner._prepare_imports`) and when the console takes a line (`app_support.terminal_exec`) |
| `stdlib/lattices.py` | Lattices |
| `stdlib/fea.py`, `thermal.py` | Analysis front ends |
| `stdlib/handles.py` | `handles()`, `lock()` (and `_place`, what the placement arguments of a call apply) |
| `app.py`, `app_package.py`, `__main__.py` | FielDes apps: the `app.` inputs a script declares; reading the form out of the text of a script, bundling a `.fieldesapp`, opening one, checking the values, the command line (`run`, `export`, `info`, `--watch`); see [Apps](apps.md) |
| `stdlib/content_cache.py` | Content-keyed caches |
| `app_support.py`, `run_progress.py`, `runner.py` | What the application needs from Python: running a script statement by statement (with the blocks injected into its namespace), evaluating displays, the model tree's description (`scene_json`: items with their `type`, `inputs`, `owner`, ...), reporting progress |
| `menu_catalog.py` | The one list of what the right-click menus offer (primitives by kind, operations, custom blocks) and the call each entry writes |

## The application

`app/` — Qt 5 (Fusion style with a custom stylesheet, `theme.cpp`), OpenGL for the viewport.

| File | Holds |
|---|---|
| `main.cpp`, `app.cpp`, `args.cpp` | Start-up, command line (`FielDes run|export|info ...` runs the apps' command line with no window: Python starts and `app_support.app_cli` does the work; a `.fieldesapp` as the first argument opens the app window) |
| `appwindow.cpp`, `fileassoc.cpp` | The app window (a form built from the manifest's inputs, Run / Stop, progress, log, outputs, watch; its own `Python::Interpreter` thread) and the `.fieldesapp` file type (HKCU registry keys on Windows, a MIME type and a desktop entry on Linux) |
| `window.cpp` | The main window: the top dock and its menus, import code generation, guide and dialogs, autosave, file watching |
| `editor.cpp`, `script.cpp`, `syntax.cpp`, `findbar.cpp`, `documentation.cpp` | The code editor and its helpers |
| `python/interpreter.cpp` | The embedded Python interpreter (host module `_fieldes_host`: `var()`, `view.set_*`, display callbacks) |
| `view.cpp`, `shape.cpp`, `camera.cpp`, `shader.cpp`, `gl/` | The viewport: meshes, picking, dragging, drawing |
| `scenetree.cpp` | The model tree: rows, nesting by the scene's `owner`, selection, every action as a script edit, drag and drop (`SceneTree`, `moveGroups`, `dropOnModel`) |
| `typeicons.cpp` | The icon and colour of each kind of model, shared by the tree and the menus |
| `section.cpp` | The section card: the plane evaluated exactly on all cores |
| `result_panel.cpp` | The result card |
| `theme.cpp`, `icons.cpp` | Colours and the drawn icons |
| `automation.cpp` | A scripted-GUI facility for testing (see below) |

The application finds its Python runtime in `runtime/python3` (the portable folder) or in a vcpkg
checkout, and the `fieldes` package by walking up from its own folder for `python/fieldes`.

## How a script becomes a picture

1. The editor's text is run **statement by statement** in the embedded interpreter. The interpreter records
   every top-level expression that evaluates to a shape (or a list of shapes), every assignment (for the model
   tree), the `view.set_*` calls, and the `var()` numbers with their positions in the text.
2. For each displayed shape the application builds a render job: the region, the resolution, the quality,
   the colouring field, the analysis display.
3. The viewport compares the new shapes with the ones it already has by **structural identity** of their
   expressions. Unchanged shapes keep their mesh; new ones are meshed on worker threads (progress is shown),
   each import part in its own cube at its own resolution.
4. An excluded shape (`exclude()`) needs nothing more at render time: its expression is already the united field
   `min(max(free, -region), locked)`. For a STEP part the locked field was made when the script ran, from the
   B-rep's own tessellation and the mesh importer's distance structure (`libfive_step_exact_surface`, then
   `libfive_mesh_from_arrays`), and is kept for the session.
5. Hover, drag and probing evaluate the **field itself** (not a mesh) at the point under the cursor; a drag
   is turned into changes of `var()` numbers by the solver and written back into the text.

## How the STEP importer works

1. **Parse** the file (`step_parser`), resolve the product/assembly structure and units (`step_assembly`),
   and collect every solid with its placement.
2. **Per face**: turn each face into a surface description and a boundary (`step_geometry`, `step_face`):
   planes, cylinders, cones, spheres, tori, and B-splines.
3. **Fit** each B-spline face with a closed-form surface (`step_fit`), measuring its deviation from the true
   face.
4. **Reconstruct** each solid as CSG (`step_reconstruct`): the faces' surfaces are combined by half-space
   logic — intersection over convex regions, union and difference over concave ones — following the edges,
   so that the result has the faces' exact boundaries. Symmetric or repeated solids are detected and shared.
   The cells the surfaces cut space into that lie inside the part are united (`min`) as cubes of the cell
   code; where two cubes meet inside the material their wall would be 0 in both, an internal wall that an
   offset, a shell or a lattice skin would keep, so the **consensus** of those two cubes (their surfaces but the one
   between them) is added: it lies inside their union whatever the surfaces do, so a dragged surface (`handles()`)
   keeps the part one continuous solid. It also leaves the field **outside** the part untouched (where the
   field is positive the consensus is never below the lower of the two cubes), which a section's field view, an
   outward shell or an offset read. A cube grown further than the consensus has fewer surfaces and lower values,
   and would lower the outside. Only the bridges a wall needs are added.
   Outside the part the value of a cube is a lower bound of the distance to the part: the distance to the
   INFINITE surfaces its faces lie on (a plane's face may end well before the plane does), and the largest of two
   distances is a mitre at a convex edge. An offset, a shell or a thickening of the part can therefore grow fins
   where a face ends early, and its plane-to-plane edges are sharp. Every term tried to tighten that (a box around
   each plane's faces, the exact distance to a cube's box, the distance to the faces, a box around each cube's
   material, a hole's wall as a piece of its own) made the render several times slower or did not remove the
   fins, so the field is the plain union of cubes. Offsets, shells and thickening do not read it: see below.
5. **Emit** a tree (an expression of `x, y, z`) per solid. The import cache stores these trees.

### Offsets, shells and thickening of an imported part

The part's field (above) is not a distance, so `thicken`, `shell_inside`, `shell_outside`, `offset_by` and
`offset` do not read it: `fields._dist()` replaces an imported part by its **exact distance**, read from the part's own
field (`exact_distance()`: from each point a few Newton steps along the field's gradient to the surface, in
`distance_field.py`; nothing is meshed). What it knows about the part is the attribute `_distance_of`, a function that makes the
distance on the first call:

- `reconstruct` (and `import_model`, for the parts it reconstructs) gives it to every part (`cad_import._distance_getter`; fresh or from the cache).
- The transforms (`move`, `rotate_*`, `scale_*`, `reflect_*`: `transforms._exact_follows`) give a copy the same
  transform of that distance with the same numbers, so the placement arguments (a gizmo and its `var()`s) and placement in a
  script keep it. (A transformed oracle holds its coordinate expressions itself: the evaluators hand it the
  `var()` values with `Oracle::setVar`, and `Shape::buildDeps` in the application looks inside oracles for the
  variables a shape depends on.) Other operations (union, difference, lattices, ...) give a shape without it: its
  own field is used.
- `handles()` (`handles._handle_distance`): the exact distance of the part with the numbers the script has *plus*
  `the shape with handles - the part with those numbers as constants`. With the part's own numbers the second term is
  zero, so it is the exact distance. When a face is dragged the variable changes only the second term (the change of the
  part's own field, which is right at the face that moved and zero where it did not), so the thickened part follows
  the drag; the script is not run again for a drag, so it is exact again at the next run (with other numbers in the
  script: the part with them as plain numbers is meshed). This is what keeps `thicken(part, ...)` draggable: its
  tree still holds the part's `var()`s.

Measured on the bracket of the examples (`thicken(part, 5)`, resolution 1): the part's own field gave 11.8 %
of the vertices more than half a millimetre from where the skin belongs (worst 10 mm), the exact distance 0.00 %;
0.4 s against 0.9 to 1.1 s to mesh. `FIELDES_NO_EXACT_OFFSETS=1` turns it off.

## Selecting a surface and lattices that follow it

`select_surface()` (`stdlib/selection.py`) calls the kernel's `libfive_surface_select` (`selectSurfacePatch` in
`kernel/src/lattice/surface_cells.cpp`), which works from the field alone — its value and gradient, through the same
`Field` evaluator and `projectToSurface` the conformal lattice uses; no mesh of the shape is made. The seed is carried
onto the surface (Newton along the gradient); from every sample the walk takes eight steps of one spacing in the tangent
plane, each carried back onto the surface, and keeps a step whose normal passes the angle test of mode `flat` (against the
seed's normal) or `smooth` (against the sample about 10 mm back along the walk, the angle allowed per 10 mm), that stays inside the radius, that was not carried more than
0.6 of a step to reach the surface (it is past an edge or a gap otherwise), and that is not within 0.7 of a step of a
sample already taken (a hash of cubes). A step is a front: all the candidates of a front are carried onto the surface in one
batch, on all the threads. The samples are the patch; `libfive_points_distance` makes them a field, the distance to the
nearest, with a kd-tree (`PointCloudOracle`: a point and a box of space are answered by the few samples near them, the
interval bound is the box-to-nearest-sample distance). The selection is that field less half of the thinnest layer the samples cover (no setting); `.patch` is it
less the cover of the samples (0.85 of a step), `.whole` is `|f|`, the shape's own value, and `patch - whole` is below 0
where the nearest point of the surface is in the patch, which is how a ribbing gets sides that run straight along the
normal.

`lattice_surface_conform()` (`stdlib/conformal.py`, `kernel/src/lattice/surface_cells.cpp` with `surface_quads.inl` and `quad_layout.inl`,
`libfive_surface_cells`) lays a strut lattice on the surface of a body **from its field alone** — a rule of the project: the mesh is the
final output only, and nothing is computed on a mesh. `Field` wraps a `DerivArrayEvaluator` (value and gradient at many points at once,
the script's `var()`s bound). Everything is a Newton step on that: a point is moved onto the surface along the gradient (`Surf::project`,
batched; the gradient is taken by central differences of the value, so that a point exactly on an edge of a box gives the same answer in
every run).

The cells are first laid out as ONE MESH OF QUADS, one quad to a cell, and everything else (thickness, beams, the periodic surface) is
carried on those cells. There are two layouts, and they have little in common but the field. `surfaceContinuesBeyond` chooses: the cubes
the surface may pass through are found in a box 1.5 cells larger than the region asked for, their centres are put onto the surface, and
if one of the points that get there lies more than half a cell beyond the region, the surface goes on past it and is a **sheet**;
otherwise it ends inside the region and is a **body**. (The centres have to be put onto the surface first: a field that is not a
distance lets cubes well away from the surface through the cube test, and only the projection says where the surface is.)

**The body layout** (`surface_quads.inl`, `body::growQuads`): a CLOSED mesh that covers ALL of the surface, made from a graph of points of it.

- *Points* (`nearCubes`, `fineSamples`): a coarse grid is refined towards the surface (a cube is kept when `|f| ≤ 1.08·size·|∇f|` at its
  centre), the centres of the finest cubes are projected onto the surface and thinned to one point per 0.45 of a spacing
  (`delta = cell·2/7.5`). The grid's offset has four fixed placements (`shift`), chosen by the user with `grid_offset`; the layout is made
  once, from that one grid.
- *Cost* (`Field`, `Surf`): the layout is nearly all field evaluations (the gradient is taken by central differences, 7 evaluations a
  point; the evaluator's own derivative is not used because it takes one branch where a min or a max has a tie). They are made by
  several threads (`Field::evalRaw`): each has an evaluator of its own (a `Deck` holds its oracles), a batch is cut into runs of 256
  points as one evaluator would take it, and the threads take the runs one after another, so that every point gets exactly the value and
  gradient it would get from one thread: the layout is the same whatever the number of threads (`FIELDES_SC_THREADS=n`). A Newton step
  shorter than 0.05 of the step the gradient is taken with is not made (the point is settled, and not evaluated again; the points and
  normals come out the same to a micron). Measured on an imported bracket of 150 x 120 x 88 mm at 5 mm cells (2650 cells, 12 threads):
  154 s with two layouts on one thread, 60 s with one layout, 28 s threaded (about 50 s in the application window with the statistics on). `FIELDES_SC_STATS=1` prints the time and the number of
  field evaluations at every stage.
- *Sharp edges and corners* (`snapToFeatures`): next to a sharp edge a sample lands on one face or the other, up to a step from the
  edge, so nothing of the graph is ON the edge and a lattice line laid along it finds only nodes beside it (the outline of a part came
  out ragged by a fraction of a cell, and the rows of cells did not follow the edge). The samples within 1.5 steps of each other are
  read as a set of planes (a point and a normal each); the directions in which the normals span nothing are left out (a flat face: no
  move), and the rest is solved in the least-squares sense, the way dual contouring finds its vertices: a sample by an edge goes to the
  nearest point of the edge line, one by a corner (three directions) to the corner. A move is kept only if the field says the point is
  ON the surface (a fillet, whose planes meet in the air, is not an edge) and at most 0.8 steps long; samples that land within 0.45
  steps of each other are one node (corners first). The edge nodes carry the middle of their faces' normals and the direction of the
  edge; the carriers by an edge take it as their fixed direction and the edge as a lattice line, as before, but now the line is exact.
  A sample is NOT moved when a normal pointing against its faces lies in the neighbourhood (a wall, a rib or a gap thinner than the look
  radius: the planes of the two sheets cannot be told apart from an edge's, and the fit lands in the middle of the top of the rib;
  without this rule two mechanical test parts could not be given a closed map at all). The nodes that `addBridges` put on an edge
  are marked as edge nodes too. (`FIELDES_SC_NOSNAP=1` turns snapping off.)
- *The graph* (`SGraph`): two points are neighbours if the SURFACE joins them: a hop of at most 1.6 `delta` between points that face
  within 107° of each other, whose middle lies on the surface or whose chord, put onto the surface in three points, is a connected curve
  of about its length (`connected`); a wall or a gap between two points is never crossed. `addBridges` adds the points the samples miss:
  ON a sharp edge (where the tangent planes of two nodes meet, with the bisector as the normal) and in a void of one sheet (the
  projected middle of two nodes); every hop stays within the reach, so a node has neighbours all round it wherever the surface is.
  `unfold` walks a way over the graph with a frame carried by the least rotation at each hop, which puts a neighbour's tangent plane onto
  ours round any edge.
- *The field*: carriers (a Poisson choice, then Lloyd steps), a direction field with four-fold symmetry over them (`orientationField`:
  sharp edges are lines it must follow; where the surface bends one way more than the other -- a cylinder, a torus, a fillet -- the
  directions are pulled towards the principal directions, read from the Hessian of the field divided by its gradient,
  `curvatureDirections`, so that the cells run round a tube and along it, `FIELDES_SC_NOPRIOR=1`), and a lattice position field
  (`positionField`). The position field is grown from a seed: the carriers by an edge first (their lattice line is known), then
  outwards, each taking its lattice from the neighbours already placed, the nearest first (a neighbour counts the more the nearer it
  is, `1/(0.25+(t/h)²)`); the sweeps that follow move the seams where the ways round a loop do not fit to where they cost least. A
  carrier within a carrier spacing of a CORNER of the part has its lattice point AT the corner (a lattice cannot go round a cone
  point unless the point is one of its own: with the corner a lattice point, the lattices on its faces agree about where the lines
  across each edge go).
- *The lattice* (`latticeVertices`, `refineVertices`, `partition`): vertices are carriers that share a lattice point. A corner of the
  part is always a vertex (put first; the vertices within half a spacing of it give way), and a cluster whose seed is by a sharp edge
  takes the nearest node ON the edge as its vertex (the lattice line is straight, a rim that bends away from it is not). Every point of
  the graph belongs to the vertex nearest to it over the surface (a multi-source Dijkstra), and vertices are added until every such region
  is a disc, every two regions touch along one arc, and every piece of the surface has four.
- *Faces* (`tripleFaces`, `fillHoles`, `mergeTriangles`): a face for every three regions that meet at a node (a polygon triangulated for
  four to eight), taken in the order of how many nodes see them, under exact checks (an edge on at most two faces, the faces round a
  vertex one fan, all going round the same way — a union–find of the orientation parities). Candidates turned away at a hole are tried
  again with a higher priority (repair rounds), a hole that is a plain cycle of up to six corners is filled with one face, and two
  triangles whose shared edge touches less than the four sides are one quad -- or, where the four corners are nearly a square (within
  45 degrees and an aspect of 2.2; 60 degrees and 3 when one end of the shared edge already has six faces round it), whatever the touch:
  a triangle is a three-valent vertex at the middle of its cells, and a lattice has none where it is regular (`FIELDES_SC_MERGE=0|1|2|3`;
  measured on ten bodies: a quarter fewer triangles, three per cent fewer cells, no more cells that are forbidden). Loops of open edges that remain are
  closed with one face each (`closeBoundaries`, up to 16 corners; the closing is audited and undone if it does not leave fewer open
  edges). A vertex whose faces are two or more fans that meet only at it is a neck (the surface is narrower than the vertex spacing
  there), and it is bridged with a tube, one polygon face between the two fans (`bridgeNecks`; its Euler number is one lower, as a
  handle's is). (Splitting the vertex, one copy to each fan, was tried: it cuts the neck and caps both sides, which closes a handle
  that is really there.) A face of six corners or more (the
  faces of the repairs, mostly) puts six cells or more round its middle: it is cut by chords between its own corners into faces of
  four and five corners (`splitBigFaces`: the chord that is shortest against the three sides it cuts off, and only one that lies on
  the surface and is not an edge already).
- *Quads*: a face of k corners is k quads (a corner, the middle of the side after it, the middle of the face, the middle of the side
  before it); the middle of a side is half way along the way over the surface, the middle of a face the node nearest the mean of its
  corners unfolded about a node (`surfaceCentre`).  That node is CHECKED: every corner of every quad must turn the right way and be near
  a right angle, and no spoke from the middle of a side to the middle of the face may run through the air.  If it fails, the 40 nodes
  nearest to it are scored by the shapes of the quads they would give (no reading of the field), and the best four by that and by the
  spokes; the best of them is the middle if it is better than the nearest node (`FIELDES_SC_NOCENTRE=1` turns this off).  A face
  whose nearest node passes is not touched.  The middle of a face is never a node ON a sharp edge (an edge is where cells end; the band
  beside an edge holds only edge nodes, and a face whose middle lay on one was squeezed flat against it).
- *Evening out* (`relaxCells`): every node is tried with several moves and takes the one that makes the cells round it best (the energy
  `cellEnergy`: corners further than 15° from a right angle — measured as a signed angle, so a dented corner over 180° costs the most —
  the longest side against the shortest, and sides far from the cell size), if it makes them better at all: towards the middle of its
  neighbours, to where each cell round it becomes a parallelogram, away from a neighbour that is too near or towards one that is too far.
  Each is put back on the surface (within a hundredth of its own edge length). A node ON a sharp edge or at a corner stays where the
  layout put it: it is read from the field -- the gradient at eight points round the node, 0.05 of a cell away in its tangent plane,
  turns by more than 30° -- not from the normals (at an edge the normal is one face's, and a node that looks as if it sat on one face is
  moved into it). A node next to the edge moves over its own face. A corner of a cell is judged along its node's normal when that agrees
  with the cell and along the cell's own normal (the cross of its diagonals) when it does not: at a node on an edge the normal belongs to the
  other face, and a cell on this one would be seen from the side. A cell round a thin rim (its corners' normals differ by more than 100°)
  is judged by its sides only. A move that would fold a cell is not made. Nothing but the places of the nodes change.
- *Straightening* (the second phase of `relaxCells`): the energy above has a dead zone (corners within 15° of a right angle and sides
  within 1.35 of each other cost nothing), so a row of cells that is nearly straight but rocks back and forth costs nothing and the moves
  above leave it alone. Every node that is not on an edge or a corner (and not in a cell round a thin rim) is drawn towards the mean of
  its neighbours and put back on the surface: rows beside a straight row (an edge, or a row already straight) relax into straight
  lines, elsewhere into smooth ones. A move is made if it dents no cell, makes none worse by more than a hair, and keeps the node on
  its own face; the neighbours of a node that moved wake up again. Edge nodes on a STRAIGHT stretch (their two neighbours on the edge
  in line with them) slide to the middle of the two, which spreads them evenly along the edge (the middle of two nodes of a straight
  edge is on the edge; the field and the eight probes say whether it still is: a bent edge fails both). Before the rounds, a lattice
  vertex that lies within half a cell of an exact edge node (the layout hands the edge nodes of the graph on with the map) and is not
  on an edge itself moves onto that node when the chord to it lies on the surface and the move is a valid one: a straight lattice line
  cannot follow the rim of a hole, and a vertex a few tenths of a cell beside the rim made a ragged outline there.
  `FIELDES_SC_NOSTRAIGHT=1`, `FIELDES_SC_NOSLIDE=1`, `FIELDES_SC_NOVSNAP=1`.
- *What is forbidden* (`mapDefects`): a cell that is dented or turned over, one that lies on top of another, an edge whose middle is more
  than half a cell from the surface (it runs through the air), two corners at one place. They are counted exactly on the map that is
  delivered, and what is left is said in the warning (`libfive_lattice_last_warning`) with its number. `thinFeatureShare` follows the
  way into the material and the way out from up to 600 nodes of the map until the field changes sign (the thickness of the wall, the
  width of the gap or hole there), and when 1 % or more lie on features under 0.8 of the cell the warning says so, with the smallest
  size: a hole or a wall thinner than a cell can be missing from the map even when all the placements agree. (Edges much shorter or
  longer than the rest, and edges that cut a corner of the surface -- a cell that straddles a sharp edge with no vertex on it -- are
  counted as ugly, not forbidden.)

*Nothing is left out* is the rule of this layout, and the code that keeps it is `mapPass`, `growAttempt` and `growQuads`. The pieces of
the surface graph (`SGraph::pieces`) are each mapped and each checked on its own (`checkPiece`: every edge on two faces, one fan round
every vertex, one orientation, one connected surface; then four different corners to every quad, every edge on two quads, every node on
the surface). What does not pass is not dropped:
a piece with fewer nodes than four regions of the lattice's own size hold (`4·(s/delta)²`, 225) cannot be judged at this cell size and is
sampled finer by itself (`FailedPiece`, `mapPass` with `seeds`: the box shrinks to the piece as it is learned, only the cubes near its
nodes are looked at, up to twelve halvings), until it is mapped, is found to be joined to a map that
exists (a node of it within 0.75 step of a mapped node on the same sheet), or is found not to be a surface at all (nothing at the finer
sampling, and the field on a grid round it keeps one sign: a speck within the placement tolerance of zero that never crosses it); a
piece of all-coincident samples (extent under a tenth of a step: a corner that samples from several sides landed on) has no area and
no cells. A piece whose faces make several separate surfaces is two surfaces that a few hops joined: the hops between them are cut
(`cutOut`) and the surface is laid out again. `growQuads` makes the whole layout ONCE, from the grid of sample points at the offset the user
asked for (`grid_offset`, 0 to 3: four fixed grids; `growAttempt`, `shift`), and the same call gives the same layout every time. It does
not try the other grids behind the user's back (an earlier version made two to four layouts and voted on their topology, which doubled
or quadrupled the run time of a real part and hid from the user that the answer depended on where the grid fell). Where the surface has
detail about as small as the spacing of the points (a hole, a wall or a neck about as thin as a cell) the grid decides which points are
joined, so one offset may close and another not, or give another number of holes. A map that is closed and covers the whole surface is
delivered whatever its topology, with the warning that says where the doubt is (the holes that were closed with a face, a piece that
was mapped at half the cell, the share of the surface on features thinner than a cell, the number of forbidden cells) and names the
remedy: another `grid_offset`, or a smaller `cell_size`. Where the grid gave no closed map, the error names the piece and where it is,
and gives the same two remedies; nothing is returned. The box a piece is sampled in may reach 1.5 cells beyond the region (a body's
region is its own extent, so that a piece that fills it -- a tube, a plate -- is not always "cut by the box"; a test with a margin
round the body had hidden that). (`FIELDES_SC_SHIFT=n` overrides `grid_offset` for the developer.)

**The sheet layout** (`quad_layout.inl`, `sheet::growQuads`): for a field that is zero on a sheet with no body, cut by the region. A
scaffold is made of marching tetrahedra over the cubes the surface passes through, in a box two cells larger than the region (the
sheet's edge is ragged, and the region must lie well inside it); its vertices are projected onto the surface and, where it turns
sharply, onto the edge. A direction field and a lattice position field are solved over the scaffold on a hierarchy of coarser vertex
graphs, the triangles that lie in one square of the lattice are a region (a sliver is joined to a neighbour, a region with six corners
or more is cut in two), a region of k corners is k quads, and the nodes are moved over the surface until the cells are even. The
scaffold is closed except where the box cuts the surface, so the layout has an edge there and only there; it is checked like the other
(four different corners, every edge on two cells, one only on the edge).

No cell is left out for its shape: a cell is as stretched or bent as the surface makes it (earlier versions threw cells away at every tight bend, by a stretch test, then by tests on columns and rings; none is left). Each node has a
second normal, `nl`, the mean of the normals of the nodes it shares a cell side with (`liftNormals`), which is what a layer
is lifted along, so that the cells over a crease share the plane they meet in. Thickness (`measureThickness`) is the
deepest the body goes along `nl`, twice the distance of the deepest point of the tent formula (a normal that runs along a
face of a thin part would otherwise leave the body far off), smoothed over the nodes that share a cell side (the middle
value). **The material is filled once** (`dropRedundantLayers`, after the thickness is known, only for `side='inside'`): the
map of a shell has both faces of the slab, and the column of a cell on one face is the column of a cell on the other. The
column of a cell is the hexahedron of its four corners and the four points a layer's depth below them along `nl`; a cell
(deeper than 0.3 of a cell) is left out only if each of 27 points of its column (3 x 3 x 3) that lies in the material (the
field is negative there) is inside the column of another cell that is not left out (a Newton inversion of the trilinear
map, found through a hash of the columns); the cells that cover those points are marked and can no longer be left out
themselves, so the coverage of the material can never shrink by a chain of leaving-outs. The order in which cells are tried:
the smallest surface piece first, and on equal pieces the cell that faces away from a fixed direction. (A first version
matched the middles of columns of cells that face opposite ways: it left the rims of plates bare, 9 points of the material
inside no column; the test of covering costs one inversion per sample and leaves 0.4 to 2.) On a frying-pan skin (the one of example 17)
290 of 1120 cells are left out. `FIELDES_SC_NODEDUP` switches it off, for measuring the whole map. `beamsFromCells` carries each
beam of the unit cell over by a **Coons patch** of the cell's four edge paths (`coons`): on a flat cell the bilinear point
between the corners, on a cell that wraps a lip a point that stays by the surface; each point is then projected onto the
surface, and lifted along the normal by the layer's depth (bilinear between the corners). The nodes of the whole graph are
keyed by the node ids (a corner column by its node, a point on a side by the two nodes and the position along it, a point
inside by the cell), so shared faces give the same node to both cells, and the output order depends on nothing but the
cells. The graph goes to `libfive_beam_lattice` (`BeamOracle`: a BVH of beams, a distance with a Lipschitz interval, the
gradient of the nearest beam's axis for beams of one radius), which is what the mesher sees. A selection is cut out with its
own `patch - whole` field.

*A periodic surface on the cells* (`fieldCellTpms`, `CellMapData`, `CellMapOracle`). The same cells carry a TPMS too. Each
cell is a map `X(s, t, w) = C(s, t) + h·w·T(s, t)·N(s, t)` of the unit cube: `C` the Coons patch of the cell's four edges (each a
quadratic Bézier through the start, the middle by arclength and the end, so that two cells that share a side give the same
curve), `T` the thickness (bilinear) and `N` the normalised bilinear mean of the node normals `nl`. The oracle finds the
cell a point is in by a BVH over the cells' boxes (`w` from −0.6 to 1.6, so that a point a little outside a cell still
finds it) and inverts the map by Newton's method with the analytic Jacobian (start: the middle, then the corners), and takes
the cell whose coordinates are most central; the field must be a pure function of position (a "cell I was last in" hint
made it depend on the order of the queries, and the mesher's threads then saw overlapping cells and crashed in the
evaluator — it is not used). The periodic function is evaluated at `(2π s, 2π t, 2π·layers·w)` with its analytic gradient
(`tpmsGrad`: gyroid, Schwarz P, diamond, Neovius, Lidinoid, split P, IWP, FRD, Fischer–Koch S); the gradient is divided by
its length times a scale, taken from the edge lengths of the nodes interpolated over the cell (continuous across a
cell side, where the physical gradient is not), to make `d`, an approximate distance; the sheet is `|d| − thickness/2`, a
network `±d − offset`, trimmed to the layer by `−min(w, 1−w)·T` (and a skin `skin` thick along the faces). The interval of
the oracle is `value ± 3·r` (a Lipschitz bound of 3 on `d`), the gradient is that of `d` by the map's Jacobian. The cosine-only
functions look the same when the axes of a cell are turned a quarter, so they have no seam where rows of cells meet; the others
do. It is a TPMS on a surface that is not smooth in the corners, with cells that are not exactly rectangles, so the
walls in a few cells at a crease or where rows of cells meet are rougher than the rest.

What was tried, and went: coordinates from a mesh of the surface (`u` the arclength of the base curve, `v` a geodesic found by fast
marching, four oracles that read the nearest triangle), evaluated by the mesher at every point it samples — about a hundred
nearest-triangle searches per output triangle, and unsound or loose intervals so that the whole layer's volume was sampled, not its beams.
It also depended on the mesh being watertight, and a mesh of the exact-distance field of an imported part (what `shell_outside`,
`thicken` and `offset` use) is not: its zero set has cracks along the first planes the mesher splits its region at (14,000 open edges for
a frying pan), the surface fell in two pieces and the coordinates were garbage (the cracks are the exact-distance field's own, `_dist`,
which is itself the distance to a mesh of the part, and still have to be fixed there). Then a walk of columns from a base curve, a square
grid grown as a front over a shared set of nodes, and rings grown from one point (a ring is a line and the strip between two lines closes
by construction; what was left was where fronts meet: a seam across every body, triangles and pinched pattern cells along a line, a start
point that mattered): every one of them left cells that did not close — isolated tilted boxes on a wall, holes on a rim — which a spring
relaxation and a string of thresholds could not make clean. A scaffold of marching tetrahedra with a global field (`quad_layout.inl`)
cannot have a hole and gives cells that look good, but its regions of triangles do not make a closed map of a body of arbitrary
topology; it is kept as the layout of a sheet, where its edge is the region's. The body layout reads the map off a graph of points
instead and CHECKS it, every piece, every time, because a layout that is closed can still cover too little: a cavity left unmapped, a piece dropped for
being small. What no check of the map can know is a feature thinner than its cells: a handle through a hole narrower than a cell, or a wall thinner than
a cell, can be lost in a map that is closed and consistent (edges through the gap are not distinguishable from the sag of an edge round a thin rim by
any measure on the field that was tried), so the cells have to be smaller than the features, and the documentation says so. Each of those was found by measuring on bodies it had not been built
on (random solids and the example parts, a voxel count of every body as the reference, and a count of the separate surfaces of each
piece); the voxel count itself cannot see a wall or a gap thinner than its voxel, which is why a body with a wall 0.2 mm thick can look
wrong when it is right.

## The render cache

The cache is **on by default**: a shape the script does not mention keeps its finished mesh when meshing took 0.4 s or more
(`Shape::m_cache_on` starts true; `m_cache_forced` is set by an explicit `render_cache(x)`, which keeps it however
quick). `render_cache(shape, False)` (`stdlib/render_cache.py`) puts the attribute `_render_cache = False` on a copy of the
shape, the opt-out; the interpreter (`recordShape`) hands it to `Shape::setRenderCache`. A shape with the cache on keeps its finished mesh
(`Shape::writeRenderCache`, `<cache dir>/render-cache/<sha1 of the key>.fdmesh`: header, box, the key itself, float
vertices, triangles and the colour values) and `Shape::renderMesh` looks the key up before it meshes, at the start of a
render and again when the key changes; a hit is the finished mesh whatever level asked for it. The key is
`libfive::treePersistentKey` of the tree (a free variable counts by its value in a snapshot of what the evaluators
hold, an oracle by `OracleClause::persistentKey()`, a hash of its data — an oracle with none, such as a solved
analysis' field, makes the shape un-keepable and the row's button amber) plus the colour field, the exact regions
(file size and time, the placement trees), the region, the resolution, the quality and the algorithm, and
`kRenderCacheVersion` (bumped when the mesher's output changes — not on every build). The tree's key is made of the tree
as the script built it (`Shape::built_tree`), not of the optimized one: the optimizer's output differs from run to
run in the order of operands. A mesh an oracle holds is keyed by the surface, not by the order the mesher wrote it
in (`meshContentKey`: each triangle from its smallest corner, the triangles sorted). `render_cache_key()` shows the key. When anything about the math
changes the key is another one: a miss, the usual progressive render, and the new mesh is kept. The folder is
limited to 2 GB (`FIELDES_RENDER_CACHE_MB`), the least recently used files first out (a mesh that is read back counts as used again); a mesh is tied to the build that made it (the key holds the time of the executable and of the Python library, `fieldesBuildKey`): the first start of another build deletes the meshes of the one before, and 20 s after a start and every six hours the program deletes the meshes that no recently opened file still holds (`fieldesSweepRenderCache`, by `owners.idx`: which file was open when a mesh was kept); `Settings → Clear caches` empties it (and the field cache).
The model tree's cache button writes and deletes the opt-out line `x = render_cache(x, False)` under the shape's definition
(under its `handles()` call) like every other button of the tree (`ScenePanel::toggleCache`; the script
parser records the line as `cache_off`, an explicit `render_cache(x)` as `cache`).

**Selecting several models.** The tree selects whole rows (`ExtendedSelection`: the view does Ctrl and Shift itself; an event
filter on its viewport notes the modifiers of a click for `onItemClicked`, which then leaves the editor and the camera alone).
`ScenePanel` keeps the order the rows were selected in (`m_selectOrder`, kept across `rebuild()`, which restores every selected
row): the first selected model is what a *difference* subtracts from. `selectedModels()` turns the rows into models (a variable
or an expression displayed on its own, with the text that names it and the line after which a statement using it goes) and
`operandsFor(line)` says what a menu works on: the selected models when the one right-clicked is among two or more, else that
one; `createFromMenu` writes `union(a, b, c)`, `difference(a, b, c)` or `intersection(a, b, c)` (the library's variadic functions;
`other` is the list joined by commas) under the model defined last, and `combines(name)` asks the catalogue which operations
combine. In the viewport a Ctrl+click emits `shapeToggled`; a left press that pulls nothing starts a mouse state (`DRAG_RECT`; a click that does not move is a selection click, as before, a drag with Ctrl held adds) drawn by `paintOverlay` as a
thin outlined rectangle (Shift+left and the middle button start `DRAG_ROT`, the turntable), and on release `View::linesInside` projects every vertex of every displayed mesh with the camera and
keeps the shapes whose vertices all lie inside (`shapesRectSelected`). `View::mousePressEvent` takes the keyboard for the viewport
and the window gives it back to the viewport after every selection; `Editor::showScriptTab` switches tabs without taking the
keyboard and `Editor::onDragEnd` returns it to the script only if the script had it, so a click on a model never types the next key
into the code.

**The keys on a selection** (`ScenePanel::toggleSelected*`): each reads the state of every selected model and sets the target
`!all_on`, so a mixed selection first goes to *on* (`toggleSelectedVisible` through `visibilityEdit`, `toggleSelectedLock`
through `applyLock`, `toggleSelectedCache` through `applyCache`, `toggleSelectedEdit` through `applyModes`: the stored mode of
each model, gizmo or handles, which with several selected the tree's buttons show and the viewport does not use).
**The multi-select state** (two or more models selected) is not a mode: `View::mousePressEvent` starts no surface drag, and
`View::groupHandles` finds the shared gizmo -- all the selected shapes that have move numbers (`Shape::hasMoveVars`, in any mode)
-- at the middle of their pivots. `ScenePanel::prepareMultiSelect` (after the selection has settled, `m_prepareTimer`) writes
`position=`, `rotation=` and `scale=` (`ScenePanel::placementEdits`: into its call, or a `place(x, ...)` statement) for a selected model that has no numbers to move it by, never twice (the scene may be a run
behind the text: `m_editPending`, and a check of the text); `stripLocked` deselects the locked models of a selection of
several (`warnLockedMultiSelect`: the warning with a *do not show again* box in QSettings `hidden-messages/`, silent in
automation and after a run), `updateMultiNote` says what the state is under the tree. The shared gizmo's arrows and the centre dot (grip kind 3, also on every single gizmo) are `HandleGrip`s with `group` set,
and a drag changes the move number of every member at once (`handle_vars`: the id, the axis and the value when the drag began; the
dot adds the displacement of the cursor's ray on the plane through the pivot that faces the camera). A plain click on empty space
calls `ScenePanel::clearSelection`. A primitive made from the menu gets its calls once it exists (`m_selectNew`, `applyModes(...,
quiet)` from `setScene`).

**Lock.** `lock(x)` (in `stdlib/handles.py`) returns a copy of `x` with `_locked = True`; the interpreter reads it into
`Shape::setLocked`, which `hasGizmo()` (the gizmo) and `nativeDragOk()` (dragging a surface) respect. It is a call of its own,
recorded by the scene parser as `locked`, so toggling the way of editing (the gizmo mode, which the tree keeps by the name of the model, or `handles`) and the lock
never write each other's calls. `ScenePanel::applyModes` and `applyLock` build one edit for all the selected models.

The right-click in the viewport opens a menu (`View::showSurfaceMenu` on a model: Primitives, Parametric shapes, Operations (`View::fillOperationsMenu`), the quick operations, and Select surface, which opens
`View::showSelectMenu`; `View::showEmptyMenu` on empty space: Primitives -- the basic 3D shape / 2D shape / 1D shape / point / surface / field, `menu_catalog.BASIC` --, Parametric shapes (the rest of the shapes) and Operations). Select emits `surfaceSelectRequested`;
`ScenePanel::addSurfaceSelection` writes the call into the script as an edit, so the selection is code like everything else (and selects the new model).
A `SurfaceSelection` displays itself through `_display()`: the part it was picked on, coloured by `patch - whole`
(zero or less where the vertex's nearest surface point is in the patch), with `_color_cutoff = 0`; the viewport gives `Shape` a
per-vertex `patch_value` and its fragment shader discards what is above zero, so only the patch is drawn, a hair towards the eye. The
other entries emit `createRequested`: `ScenePanel::createFromMenu` asks the interpreter for the call (`menu_call` in
`app_support.py`, from `fieldes/menu_catalog.py`, the one list of what the menus offer: the primitives with their placement
templates, the operations with the model passed in), writes `name = call` and a line showing it, and selects the new model once
the script has run. A primitive's place is the point of the ray under the cursor closest to the origin (`View::placeOnRay`),
its size about a hundred pixels (`View::scaleAt`). The `I` key (`ScenePanel::toggleIsolation`) hides all other models and shows
the selected one with the same edits as the tree's eyes, and remembers what was shown. The boundary conditions
(`stdlib/boundary_conditions.py`) are the part itself painted (colour field with the categories of the
`bc` colour map in `colormap.hpp`) plus **symbols the viewport draws over it**: Python finds an even array of points on
the surface inside each region (a grid of samples near the surface, one to a square of the spacing, projected onto the
surface by Newton steps on the field) and hands `_bc_glyphs` (kind, tip, point, direction, size) and `_bc_labels` to the
`Shape` (`setBoundarySymbols`); `View` draws arrows and pads (`Glyphs` in `arrow.cpp`, lit by the `basic` shader, depth
tested) and the texts (`drawBoundaryLabels`). They are not in the mesh, so the render region does not clip them and the
render's resolution does not make them ragged. The symbols are part of `Shape::colorKey`, so a shape is only reused when
they are the same.

## Fluid flow

`kernel/src/fea/tetflow.cpp` (`TetFlowProblem`, `include/libfive/fea/tetflow.hpp`) solves the steady incompressible
laminar Navier-Stokes equations on the body-fitted tetrahedral mesh of `tetmesh.cpp` -- the fluid domain is a shape, meshed
where its field is negative -- with linear velocity and pressure (P1/P1) stabilised by Tezduyar's SUPG / PSPG / LSIC terms
and a backflow term on the outlets, all residual-based (`elementRows` has the closed-form element integrals; the assembly is
row-gathered per vertex like the other solvers, into a scalar CSR of 4 x 4 blocks on the vertex adjacency). The viscous term
is the Laplacian form, whose natural outlet condition a developed profile satisfies. Boundary conditions are regions on the
boundary triangles (`resolveConditions`): a triangle belongs to a region when its three corners lie in it; a triangle of the
rounded edge between two surfaces (one corner in a region, one out, facing within 75 degrees of that region's triangles)
belongs to the region, else the inlet would leak through the free node; the velocity at a node comes from the triangles at
it (explicit wall > wall at rest > inlet > slip; an outlet imposes nothing); the inlet's speed or flow rate is matched on
the discrete flux, with a 'developed' profile from -laplace phi = 1 on the inlet patch. The nonlinearity: the Stokes
solution, Picard, then Newton once the residual is below 1e-2; the linear systems: BiCGSTAB with Eigen's incomplete LU
above 12,000 unknowns (tolerance 1e-3 of the nonlinear residual), Eigen's sparse LU below and when the iterative solve
fails. Results are a `MeshResult` (fields 0..7: speed, vx, vy, vz, pressure, total pressure, shear rate, vorticity) read
as Trees through `meshFieldTree`, so they are fields like any other; the flows, mean pressures and wall forces come from
the boundary triangles (the force from the full stress of the adjacent element). `optimizeDensity` is the topology
optimisation of a body in the flow, on the density optimiser every design shares (`topopt::runDensityDesign`, `density_design.cpp`): one density per tetrahedron, filtered, sharpened
(for a flow a little at every iteration: `DesignSettings::smoothSharpening`), averaged over the planes of symmetry and the lines of an extrusion, moved by the method of moving
asymptotes (`topopt::Mma`) on the sensitivities of the measures of a `topopt::Program`; the flow's side is a `Physics` adapter: a Brinkman friction alpha_max times the density in
each tetrahedron (alpha_max = mu / (darcy h^2)), the Navier-Stokes flow solved once per iteration (warm-started: from the last flow, with no Stokes start, by Newton's method from its first step -- a first residual above a fifth falls back to Picard -- and to 1e-5 of the load, the drag of a flow differing by 1.3e-6 between 1e-5 and 1e-9), the force on the body F = sum alpha_e (V_e / 4) sum u_i along the flow and
across it, and, for each direction a constraint reads, one adjoint (`solve` re-assembles the Newton Jacobian at convergence, builds its transpose on the same block pattern and solves it
for lambda in each direction of `m_objDirs`, to a reduction of 1e-6 on an incomplete LU of its own (`m_ilutAdj`, kept from one iteration to the next as the flow's is, and made again only when a solve with it takes more than twice the iterations of the first one after it was built); the sensitivity of an element is lambda . dR/d alpha_e by differencing `elementRows`
in alpha_e, plus the explicit part of the force); the body is cut from the density at the level that keeps the design's volume (`volumeShareAbove`, exact: the density is linear in each
tetrahedron); every iteration's flow is kept as a step. A steady `solve` keeps its nonlinear iterations as steps too (the Stokes start, then each iteration). `FIELDES_TOPO_FDCHECK=<iteration>` checks the
sensitivities by finite differences (as for the structural designs). C API `libfive_tetflow_*`, Python `stdlib/fluid.py`
(`fluid_analysis`, and the flow's side of `topology_optimization`).
The heat conduction has its own adapter on the same core (`TetThermalProblem::optimizeDensity`, `tetthermal.cpp`): the conductivity of an element is the material's times kmin + (1 - kmin) rho^p, the temperature is solved by Jacobi-preconditioned conjugate gradients on the free nodes, and each measure (the peak temperature and the lowest, as p-norms brought to the peak; the peak heat flux; the temperature the heat comes in at; the temperature at a point) has its sensitivity from one adjoint solve, dM/drho_e = dM/drho_e - lambda . (dK/drho_e) T with K_ff lambda = dM/dT; the elements that hold a temperature or carry a heat input are solid, a generation region is a condition of the design space (its heat is made there, material or not: the classic volume-to-point problem), the ones that hold a temperature or a convecting face are what material must join; the result file keeps the density, its history and the temperature of the heat inputs. Python: `thermal.py` (`topology_optimization_thermal`, `ThermalTopologyResult`), `optimization_measures.py` (`Program.thermal_measure`).
The mesh of the flow, of the structural analysis and of the heat conduction is made by `meshShapeMirrored` (`tetmesh.cpp`): a shape that is symmetric about a plane through the middle of its region is meshed on one side of the plane and mirrored, so the mesh of a symmetric
problem is exactly symmetric (`findMeshMirrors` finds the planes by comparing the field with its mirror image at 3000 fixed points; where the plane meets the surface the half mesh has a corner, and the vertices on the plane that belong to a face of the surface are moved along it onto the surface (to the nearest change of side of the field); a plane whose mirrored boundary does not lie on the shape (to a fiftieth of an element) is dropped;
stat 28 of `libfive_tetflow_stat` is the number of planes used).
The linear solves count iterations and never read a clock or the number of cores (the boxes of the incomplete LU follow the size of the problem: `FlowIlut::build`), so a problem is solved with the same iterations on every machine.
`FIELDES_FLOW_DEBUG=1` prints the iterations and the linear solves,
`FIELDES_FLOW_DUMP=<file>` the boundary nodes with their conditions, `FIELDES_FLOW_DIRECT_LIMIT=n` overrides the limit.
`solveTransient(dt, steps, storeEvery)` is the flow in time: backward Euler with the consistent mass matrix (the time
terms are in the SUPG / PSPG residuals too; the stabilisation parameter has no time term, so a settled flow is the
steady solver's flow), an impulsive start from the Stokes flow, every stored step a `MeshResult` of its own sharing the
mesh and the locator (`stepResult(k)`, `stepStats(k)`). `streamlines` integrates particle paths through a result by
fourth-order Runge-Kutta steps of half an element (`TetLocator::locateInside`), `inletSeeds` spreads seeds over the
inlet triangles. Both optimisers (`TetProblem::optimize`, `TetFlowProblem::optimizeDensity`) keep the nodal density after
every iteration (`densityResultAt(k)`, C API `*_density_at`).

## Result steps and the flow view

A result displayed in the app (the interpreter calls the object's `_display()`; see `python/fieldes/stdlib/fea.py`)
carries `_color_fields` (its fields), and may carry `_color_steps`: a list of dicts `{label, channels, deform, lines,
shape}`, each a step with its own fields (the same names), deformation, streamlines or geometry -- the load growing
(`Result`), the phases of a mode (`Mode`), the stored times of a flow (`FluidResult`), the iterations of an
optimisation (`TopologyResult`, with the part after each one as `shape`) -- and `_flow_lines` with `_flow_range`
(streamlines as `(x, y, z, speed, time)` points, coloured by the speed). `Shape::setSteps` / `setStep` show a step: a
step's own fields are evaluated at the mesh's vertices on the GUI thread when first shown and kept per (step, channel);
a step's own geometry is meshed when first shown (`MESH_DIV_NEW_TREE` rebuilds the evaluators; the render thread works
on a copy of the fields it evaluates) and its finished mesh kept in `step_meshes`. `Shape::drawFlowLines` draws the
lines (`GL_LINES`, the basic shader unlit) and the particles (bright streaks released every tenth of the longest
line's time); `View::paintGL` draws them after every shape with the depth test off, so they are seen through the fluid,
which is drawn like any other result. The result card (`result_panel.cpp`) has the step row (play / pause, the play mode
and speed buttons, slider, label) and the **Flow** toggle; `View::m_stepTimer` plays (round and round, back and forth or
once; waiting for a geometry step to finish meshing), `View::m_flowTimer` moves the particles at 30 frames a second.

## The field cache

`python/fieldes/field_cache.py`, called by the runner (`_continue`) for every statement `name = <expression>` that is not a
call of a file reader (`import_*`, `load*`, `read*`, `open`, `save*`, `write*`, `export*`, `input`, `var`, `gizmo`, `handles`,
`render_cache`, `progress`). `lookup` makes the key — sha1 of the statement text, the content key of every name it reads
(`content_cache.value_key` / `shape_key`; a function or module without content makes the statement uncacheable), the
current `var()` numbers and the code identity (the kernel library's size and time, the library's Python files' sizes and
times) — and returns the kept `(Shape, printed text)`; `store` keeps a statement that took 0.25 s or more. The memory layer
holds the Shape itself; the disk layer holds `<key>.fdtree` (`libfive_tree_save`) and `<key>.fdfield` (JSON: the plain
Python attributes of the Shape and the text it printed) and is written only when `libfive_tree_can_save` says every oracle
in the tree installs a serializer (`OracleClause::install<T>(name)`; `libfive_tree_save` refuses an unsavable tree instead of
writing a file that cannot be read). Oracles that serialize today: `BeamLattice` (blend and beams); a call of one is saved as the call and the oracle it calls.
A new oracle type gets persistence by installing its serializer — nothing else changes. The folder is `field-cache/` beside
the render cache (`FIELDES_FIELD_CACHE_DIR`), 3 GB, oldest first.

A call of the conformal layout is ONE `libfive::run_progress::Task` (`stagePlan` in `surface_cells.cpp`, created in
`makeCells` for the layout it chooses): `kBodySteps` / `kSheetSteps` list the steps in the order they run, each with its
share of a typical call (percent, measured with `FIELDES_SC_STAGES=1`, which prints each step's seconds and its last
words). `stageBegin(name)` puts the bar in that step (a step already passed, or one that is not in the list, only changes
the text); `stageSet(fraction)` / `stageTick(evaluations)` move it inside the step's share by what the step has counted
(levels, rounds, sweeps as point updates, field evaluations against the number the step is known to need). The task never
goes back. A second pass of the body layout (the first map was cut apart and mapped again) is recognised by the first step
beginning again; it spends the rest of the bar from where the first stopped. Not predicted per body: the shares are one
table, so a step can end earlier or later than its share.

## The exact tessellator

`step_tessellate.cpp`, used by `exclude()` (for the locked field of a STEP part) and the tessellating importer: each face is meshed in its own (u, v) parameter space and its
boundary edges are shared between neighbouring faces through an edge cache, so the pieces join into a
watertight surface without a global weld.

- Planar, cylindrical, conical, spherical and toroidal faces are sampled analytically.
- B-spline faces (`step_bspline`) are evaluated from the spline exactly (de Boor), with a foot-point search
  for projecting onto the surface and adaptive edge sampling that follows curvature.
- The boundary polygon of each face is triangulated in (u, v) with Manifold's polygon triangulation, then
  improved: edge flips (Delaunay and tilt aware), refinement where the surface turns faster than the
  triangles, splits where a facet is tilted from the true surface.
- The chord error is bounded by an absolute tolerance scaled to the solid's size, so micro-features do not
  over-tessellate.

- The free-form faces of a solid are refined **in parallel** after the others (each depends on its own outline
  only: `Deferred` in `tessellateSolid`), and the result is the same on any number of threads.
- A cylinder or cone whose holes are windows that wind round it (a worm's grooves cover every u, so no cut along
  the axis misses them) is cut open along a **helix**: the (u, v) are sheared by the windows' slope, the widest gap
  found there, and the cut's points are put on both sides, one turn's share apart. Holes of a face with a partial
  outline are moved by whole turns to where the outline is. A sphere's cap, bounded by one curve round its pole,
  gets curves between the outline and the pole. Tori are refined by the turn of the normal and the new point is
  the surface point nearest the edge's middle; a refinement is kept only if the mesh's area comes closer to the
  patch's own (`A = r |∮ (R v + r sin v) du|`), except at the apex of a spindle dome.
- The tessellated import (`tessellate`, and `import_model` for the parts it tessellates) is made of this tessellation: `step::brepParts` tessellates every
  solid (a few at a time, each on all threads) and describes the placed occurrences; the Python side makes
  the triangles a distance field (`libfive_mesh_from_arrays`), places it with a call (a part that stands in many places is one field), and keeps the tessellation
  in `<file>.fieldes-tessellation` (keyed by the file, `quality` and `kTessellationVersion`).

Verified against OpenCascade (gmsh) face by face and by volume, and against the main importer by inside/outside
sampling (see the changelog for the numbers); two recognisers of rational arcs (cylinder, cone) now check that an
arc is circular at two more points, as the quarter of an ellipse has a circle's weights.

## FielDes apps

An app is a script whose inputs are declared with `app.number(...)`, `app.file(...)`, ... (`python/fieldes/app.py`). The form is read from the
**text** of the script (`app_package.inputs_of`: every call `app.<kind>(...)` found in the syntax tree, its arguments plain values), so it exists before
the script has run; at run time the same functions return the value the person chose (`app.begin(values)` is what the host calls first) or, in the editor,
their defaults.

- **Bundling** (`app_package.build`): a zip with `manifest.json` (title, inputs, assets, blocks, files), `app.py`, `blocks/` (the custom blocks the script *calls*, and the ones those call:
  `blocks.info()` and the names of the calls in the syntax tree), and `files/` (the files named in `app.asset(...)`, the relative string literals that name a file next to the script,
  and the modules next to the script that it imports). It is unpacked once per version of the file (the folder name is a hash of its content) into the user's cache,
  `FIELDES_APPS_DIR` overrides it; the app runs with `files/` as its working folder and `blocks/` as its blocks folder.
- **The window** (`AppWindow`) is a process of its own: `Interpreter` is a singleton of the process (`g_interpreter`), so a preview from the editor is `FielDes <temp>.fieldesapp`, which watches
  its file and is read again when it is replaced. It asks Python through `Interpreter::callSupport` (`app_support.app_open / app_check / app_outputs / app_end`) and runs the script with
  `Interpreter::eval` like the editor does (`noteRequest()` first); Stop is `Interpreter::terminate()`. The progress bar reads `libfive::run_progress::current()`.
  `field_cache.py` never caches a statement that calls `app.` (its value is what a person chose).
- **The command line** (`app_package.main`): `execute()` runs the statements one after another with `var(x)` = `x`, as `scripts/run_example.py` does. `--watch` polls the modification times of the files.
- **File type**: `FileAssociation::registerForUser` (Windows: `HKCU\Software\Classes\.fieldesapp`, `FielDes.App`, the open command; Linux: `~/.local/share/mime/packages/application-x-fieldesapp.xml` and a desktop
  entry, `xdg-mime default`); the Windows installer (`installer/Setup.cs`), the Linux installer and the `.deb` do the same for their copy.
- **Testing**: `FIELDES_AUTOMATION` works in the app window too, with `appset <key> <value>`, `apprun`, `appstop`, `appwatch on|off`, `appwait <seconds>` and `appdump <file>`; the editor has
  `exportappto <file>` and `previewapp`.

## Files FielDes writes

| File | Where | Holds |
|---|---|---|
| `<name>.step.fieldes-cache.py` and `.fieldes-cache.trees/` | next to each imported STEP file | the import cache; safe to delete |
| `field-cache/<key>.fdtree`, `.fdfield` | FielDes's cache folder (beside the render cache) | the field cache; safe to delete (Settings → Clear caches) |
| `<name>.step.fieldes-tessellation/` | next to a STEP file imported with `tessellate` (or tessellated parts of `import_model`) | its tessellation (`meta.json`, one `.mesh` per solid); safe to delete |
| autosave | the script's own file, every 5 s once it has a name | your script |
| settings | the usual per-user location (`QSettings`: `FielDes`) | window, splitter, recent files, shortcuts, and per app (`apps/<id>/...`) the values last chosen |
| `apps/<name>-<hash>/` | the user's cache folder (`%LOCALAPPDATA%\FielDes\FielDes\apps`, `~/.cache/FielDes/apps`) | an unpacked `.fieldesapp`; safe to delete |

Nothing else is written outside the folders you choose (meshes exported by the script, STLs).

## Environment variables

| | |
|---|---|
| `FIELDES_DIR` | folder holding `fieldes.dll` (for the Python library without the application) |
| `FIELDES_AUTOMATION` | path of a command file: run a scripted GUI session (developer facility, `automation.hpp`) |
| `FIELDES_TIMING` | print timing lines to stderr |
| `FIELDES_APPS_DIR` | folder the apps are unpacked into (default: the user's cache) |
| `FIELDES_FIELD_CACHE_DIR` | folder of the field cache (default: `field-cache` beside the render cache) |
| `FIELDES_SCENE_CACHE_DIR` | folder of the kept model trees (default: `scene-cache` beside the render cache) |
| `FIELDES_TOUR_HOLD_MS` | how long the result of a tour step's *Show me* stays on show before everything is put back, in milliseconds (default 1500): a test window that takes pictures of the result sets it long |
| `FIELDES_SETTINGS_DIR` | folder for the settings: they are an `.ini` file in it (`FielDes/FielDes.ini`), and nothing of the user's -- the registry, the configuration folder -- is read or written (a test window uses one of its own) |
| `FIELDES_SHAPE_LOG`, `FIELDES_TREE_LOG` | files the tests read: per run, how many viewport shapes were kept / new (`View::setShapes`); and the model tree's rebuild phases, the edits it followed and their times (developer) |
| `FIELDES_NO_EXACT_OFFSETS` | thicken, shell and offset an imported part with its own field instead of its exact distance |
| `FIELDES_TESS_DEBUG`, `_TRACE`, `_QUALITY`, `_DUMP` | tessellator diagnostics (developer) |
| `FIELDES_STEP_*`, `FIELDES_FEA_*`, `FIELDES_TET_*` | importer and solver diagnostics and tuning knobs (developer; see the `getenv` calls in `kernel/src`) |

## Origins and licences

FielDes stands on **libfive** (Matt Keeter, [github.com/libfive/libfive](https://github.com/libfive/libfive)).
From libfive come: the expression tree and evaluators, the dual-contouring/simplex mesher, the Python
bindings' shape and the GUI ("Studio") from which `app/` derives. Everything FielDes adds — the STEP
importer and exact tessellator, mesh import, fields, lattices, FEA and thermal solvers, optimisation, the
model tree, section and result cards, handles, the new theme — is in the same files and folders under
the same licences: `kernel/` and `python/` are MPL-2.0; `app/` is GPL-2.0-or-later. See
[NOTICE](../NOTICE.md) for third-party components.

## Placement, units, solvers, validation and the pop-out windows

- **Placement** (`stdlib/placement.py`): every function that makes a model is wrapped (`install`, from the table `PLACEABLE`) so that it takes `position`, `rotation`, `scale` and `alpha` after its own arguments; the wrapper
  applies them with `handles._place` (about the middle of the box, `var()` numbers draggable) and notes them on the shape (`_placement_args`), `place(x, ...)` does the same for a model that is not made by a call. `outline.py` describes
  them for each model (`item['placement']`: the form -- call, statement, none --, the spans of the arguments) and adds four rows to its `args` (the ones not written are `default`); `ScenePanel::placementEdits` writes, removes and
  moves them in the call (`appendCallArguments`, `removeCallArgument`) or in a `place` statement. The gizmo mode is UI state kept by the name of the model (`ScenePanel::m_gizmoModes`, `gizmoModesChanged` to the view); the gizmo itself
  is the one it always was and drags the `var()` numbers of those arguments.
- **Units** (`units.py`, `app/include/fieldes/units.hpp`): Python holds the tables and says, for every unit the program works in, how it is shown now (`units_set` in `app_support.py` answers the window with `table()`); `Units::setTable`
  makes C++ convert what it draws (the ruler, the colour bars, the result card, the work plane's boxes). Mesh files take the length unit from the same place (`meshfiles.write_mesh(..., unit=)`).
- **Solvers** (`stdlib/solvers.py`): a registry of Python solvers (`@solver`), the `solve()` call that meshes the part and hands the solver a `Problem`, `Sparse` and `tet_gradients`; the Settings > Solver dialog (`Window::openSolverDialog`)
  lists the C++ analyses with their equations and edits the files of the solvers folder (`app_support.solvers_*`).
- **Validation** (`docs/validation.md`): the page Help > Validation and accuracy shows (`Window::openValidation`: Qt's markdown, a list of its headings beside it).
- **Pop-out windows** (`popout.hpp`, `popout.cpp`): `PopOut::attach(widget, title, key)` gives a widget a button at its top right that moves it into a window of its own (a child window of the main window) and back; a placeholder keeps its
  place in a splitter or a layout; a card in a window has the property `floating`, which the card controller (`carddrag.cpp`) respects. The viewport is a `QOpenGLWidget`: a new window is a new graphics context, and `View::releaseGL`
  (connected to `QOpenGLContext::aboutToBeDestroyed`) lets go of the buffers of every shape, the textures of the planes, the picking buffer and the programs, which `initializeGL` and the next draw make again.
