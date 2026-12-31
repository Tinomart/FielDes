# Caching and performance

A FielDes script runs again after every edit, and a few of its operations are expensive: reading a large STEP
file, meshing a shape, solving an analysis. The caches make the second run cheap **without changing any
result**: every cache is keyed by *exactly what the result was built from*, never by a name or a printed
approximation, and a hit returns the very thing a miss built. Nothing is ever sampled onto a grid to save time.

- [What is cached](#what-is-cached)
- [How keys work](#how-keys-work)
- [Controlling the caches](#controlling-the-caches)
- [The field cache](#the-field-cache)
- [The result cache](#the-result-cache)
- [The render cache](#the-render-cache)
- [Editing while it runs](#editing-while-it-runs)
- [The model tree](#the-model-tree)
- [Resolution and quality](#resolution-and-quality)
- [Long renders](#long-renders)
- [Making things faster](#making-things-faster)

## What is cached

| What | Kept | Key |
|---|---|---|
| **STEP import** (the rebuilt fields) | on disk, next to the STEP file: `<file>.fieldes-cache.py` and `.fieldes-cache.trees` | the file's SHA-256, the import-algorithm version, `rev=` |
| **Any field a script builds** (`name = <expression>`: a lattice laid out on a part, an offset, a thickness field — [the field cache](#the-field-cache)) | in memory, and on disk when every part of the field can be saved | the statement's text, the exact content of every name it reads, the `var()` numbers, the code that builds it |
| **Shapes already meshed in the viewport** | in memory, for the session | the shape's expression (structural identity) and its colouring |
| **The finished mesh of a shape you asked for** ([render cache](#the-render-cache)) | on disk, in FielDes's cache folder | the shape's expression with the numbers it is drawn with, its colours, the render region, resolution and quality |
| **The model tree of a script** ([the model tree](#the-model-tree)) | on disk, in FielDes's cache folder (`scene-cache`) | the md5 of the script's text, and the program and library that made the tree |
| **Analyses** (static, modal, thermal, flow, all optimisations — [the result cache](#the-result-cache)) | in memory, and on disk: the solved problem with its mesh, fields, modes, iterations and steps | the whole problem as asked: the part by its expression, every condition, the material, the fluid, the element size, every setting |
| **Manufacturing analysis and optimization** (`manufacturing_analysis`, `manufacturing_optimization` — [manufacturing results](#manufacturing-results)) | in memory, and on disk: the result as a whole — its fields (the correction lattices of the kernel included), its checks and numbers | the whole call as made: the part by its expression, the constraints, every setting, and the manufacturing files of the library |
| **Mesh imports** | in memory | path, size, modification time, units |
| **Graph lattices** (`voronoi_graph`, `surface_graph`, `points_graph`) | in memory | their inputs |
| **`mass_properties` / `volume_of`** | in memory | the shape, bounds and resolution |
| **Field queries** (`wall_thickness`, `curvature_field`, data fields) | in memory | they remember their answer at every point they were asked about — the same values, exactly |

The first opening of a STEP file is the slow one (a 90-part assembly with free-form surfaces takes about a minute and a
half). Afterwards the import is read from its cache, which is much faster, as long as the file and the
algorithm are unchanged.

## How keys work

A shape's **content key** is a 128-bit structural hash of its expression: every operation, every constant
bit-for-bit, every joint, and for the shapes that carry data (imported meshes, data fields, analysis results)
the key of that data. Two shapes built separately from the same expression have the same key; constants
differing in the seventh digit, another imported file, another data field all differ. A free variable
matches only itself, so a shape that holds one is not mistaken for another.

That is why an edit late in the script does not repeat the work above it: the analysis above the edited line
has the same key as before.

**The import cache** is keyed to the **import algorithm's version**, not to the program's build. Rebuilding
FielDes does not discard it; only a change to the algorithm's output does (and a new version says so in the
changelog). Drop it by hand with the **bin** in the model tree (Reset), by deleting the
`*.fieldes-cache.*` files, or with `import_model(..., cache=False)`; `rev=` (the **⟳ Reimport** button)
forces a fresh reconstruction.

## Controlling the caches

```python
cache_info()        # {name: (entries, hits, misses)}
clear_caches()      # forget everything held in memory (to measure, or to free it)
```

The tessellated import (`tessellate`, and `import_model` for the parts it tessellates) keeps the tessellation of a file in the folder
`<file>.fieldes-tessellation` next to it, by the file's content, `quality` and the tessellation's version; `cache=False`
does not, `rev=` makes it again.

Analyses take `cache=False` to solve every time; `import_model`, `reconstruct` and `tessellate` take `cache=False` or
`cache='path.py'`. Memory caches are bounded (least recently used goes first).

Developers writing their own expensive construction can use the same machinery from
`fieldes.stdlib.content_cache`: `@content_cached('name', limit=8)` on a function of shapes and numbers,
`shape_key(shape)`, `value_key(v)`, `problem_key(kind, **parts)`.

## The field cache

Every statement of the form `name = <expression>` whose value is a field is remembered, **by what it was made of**: its
text, the exact content of every name it reads (a field by the structural hash of its expression, a number by its bits,
lists, text, the library's own functions), the numbers of the script's `var()`s and the code that builds it (the library
and its Python files). There is nothing to switch on and no function to wrap: a lattice laid out on a bracket, an exact
offset or a thickness field is cached because it is a field, not because somebody wrote a cache for it. Run the same
statement with the same inputs and the field is not built again: in the same session the very same field is handed back,
and in a later session (after closing and opening FielDes) it is read from a file. What the statement printed is printed
again. A hit returns exactly what a run builds; nothing is sampled onto a grid.

What is not kept this way:

- a statement that calls something that reads or writes a file (`import_...`, `load...`, `read...`, `open`, `save...`,
  `write...`, `export...`) or `var()`, `handles()`, the placement arguments — a file may have changed (imports have their own cache next
  to the file);
- a statement that reads a function or module of your own (it has no content to compare);
- a statement that took less than a quarter of a second (a file would be slower than the run).

A field is written to disk when **every part of it can be saved** (`libfive_tree_can_save`): operations, bodies, the
struts of a lattice (the cell map included), any expression of them. A field with a part that cannot be saved (a conformal
TPMS lattice, a field an analysis solved, a mesh distance field) is kept in memory for the session and is computed again in
the next one — the cache never writes a file it could not read back. The files are in `field-cache` beside the render
cache (`FIELDES_FIELD_CACHE_DIR` moves them); the folder holds at most 3 GB, oldest first out.
**Settings → Clear caches** deletes them together with the kept meshes of the render cache. The restart button of a script (**Run again**) goes further: it does the same and then starts the program afresh. The new program has empty cache and temporary folders of its own, so nothing calculated before can be reused; it opens with your editor tabs (saved or not) and their undo history, the console's history, the view and the window as they were. Imported files are read again.

A call of `lattice_surface_conform` has **one bar** from its first step to its last, so you can tell when that line of the
script will be over. The text says which of the steps it is in (`step 6 of 17: joining the samples into a surface`, with
the round or level it is at); the bar moves through every step's share of the whole and, inside a step, counts what the
step has really done (levels, rounds, field evaluations against the number the step needs). The shares are those of a
typical call, measured on the bracket and the pan (the joining of the samples and the two evening-out steps are most of
it), so on another body a step can end earlier or later than its share says: the bar never goes back and is full when the
call is over. When the layout has to be made again (a second attempt, text `attempt 2, ...`), it goes on from where the
first one left the bar and takes the rest.

## The result cache

An analysis is the slowest line of a script, and it is asked again every time the script runs. So **every analysis and
optimisation is kept**: `static_analysis`, `modal_analysis`, `thermal_analysis`, `fluid_analysis` (steady and in time) and
`topology_optimization` (of a structure, of a heat conduction and of a body in a flow). The key is the whole problem
as asked — the part by the content of its expression, every support, load, condition and region, the material or the
fluid, the element size and every setting — before anything is built. In the same session the problem asked again is
handed back from memory; in a later session its solved form is read back from a file the kernel wrote: the mesh, every
field at the nodes, the elements' own values, the modes, the density after every iteration of an optimisation, the steps
of a flow and all the numbers. Nothing is meshed or solved again, and the result answers every question as the solved one
did (fields, `.verify()`, `streamlines()`, the Elements view). The log says `[result cache] read the static analysis
back (12.4 MB, 0.3 s)` when it did, `kept` when it wrote one. A change to any argument is a new problem — solved and kept
beside the old one, so going back to the old values costs nothing either. `cache=False` solves every time and keeps
nothing.

The keys of a result's fields (what the render cache and the field cache know them by) are made from the same problem
key, so a result read back has the same keys it had when it was solved: **the renders of it are found again too**, and a
field made from a result (`result.von_mises > 100`) is the same field in every session.

The files are in `result-cache` beside the field cache (`FIELDES_RESULT_CACHE_DIR` moves them); the folder holds at most
4 GB, oldest first out. A file that cannot be read as written is refused and the problem is solved. **Settings → Clear the
caches** deletes them with the rest.

**Solved problems that come with the program.** The guided tour shows a solved beam, a flow, an optimization: asked cold, each is
a wait of seconds with nothing to look at. So the program's folder carries what the tour solves, `seed-cache/result-cache`
next to its `python` folder, and a problem that the user's own `result-cache` has no file for is read from there (the log says
`read the static analysis back (4.1 MB, 0.1 s, shipped with the program)`); nothing is copied, the folder may be read-only, and
the user's own files come first. The seeds are made for one version of the solvers -- the key holds `RESULT_VERSION` -- by
`scripts/make-seed-cache.ps1`, which runs the tour's solving steps in a window with a result cache of its own, and the build
scripts copy them into the packages (they are not in git, so the release workflow makes them on its Linux runner before it
packages either system). `FIELDES_NO_SEED=1` reads none (to time a cold solve),
`FIELDES_SEED_CACHE_DIR` names another folder. After the restart button of a script or **Settings → Clear caches** neither these
problems nor the shipped meshes are read for the rest of the session: a restart is a clean run.

### Manufacturing results

`manufacturing_analysis` measures a part and `manufacturing_optimization` shapes it until the rules of a process are kept: seconds to a minute for a small part, more for a
topology-optimized one. A call that was made before in the same session is handed back from memory, as it always was; **a call made in an earlier session is read back from a
folder now, and measures and shapes nothing.** The result is kept whole: its fields (the part changed, the colour of the change, the drawn lattice copy, the supports), the
checks of the part as it was and as it is (`.before`, `.after`) and every number of the card. All the fields go into ONE file of the kernel (`trees.fdtrees`: what they share is written once; the correction lattices of the walls, the
gaps, the draft, the gussets and the access fills know how to save themselves -- a lattice is tens of millions of nodes for a small part, 100 MB of numbers, and writes a stretch of one
value as a count, so the printer's result of the tour is 2 MB in all --, with the key they are drawn under, so the renders of a result read back are found in the render cache too),
the rest into one JSON head that says where each field goes back; the part and the constraints of the call are not written, the result is read back onto the ones of
the call that asks. The key is the whole call as made (the part by its expression, every constraint, every setting), the version of the store, the content of the
manufacturing files of the library (so a change of the tools makes new results, line endings aside) and the environment switches that change what they make
(`FIELDES_BAKE`, `FIELDES_SCOPE`, ...). The log says `[manufacturing store] read the manufacturing optimization back (4.2 MB, 0.2 s)`, `kept` when it wrote one, and why when it
did not (a part with an imported mesh holds a field that a file cannot): such a result stays in memory for the session
and is made again in the next, as before -- the store never writes a file it could not read back. A script with `var()`s is kept too (a part that was selected has its placement and its handles as `var()`s, and the
tour's Show me selects it): the fields are written with the numbers the variables have, which the key holds, so what is read back is the result for those numbers; dragging a variable
is another number, and another call. The key also takes every argument the call did not give as its default, so the call the right-click menu writes and the one the tour's model
writes (they differ by arguments left at their defaults) are one call.

The files are in `manufacturing/<key>/` beside the result cache (`FIELDES_RESULT_CACHE_DIR` moves both); the folder holds at most 3 GB, oldest first out; **Settings → Clear the
caches** deletes them with the rest. The program's own `seed-cache/result-cache/manufacturing/` carries what the guided tour shows (the printer's analysis and optimization of
chapter 12), read where it is when the user's folder has none, and its `seed-cache/render-cache/` carries the meshes of those steps (the render cache reads them where they are, as
it reads its own): the step shows the result at once instead of an empty viewport for the seconds the tool takes and the seconds the picture of it takes.
`scripts/make-seed-cache.ps1` makes them with the solved problems above, for the manufacturing files of the packaged library.

## The render cache

Meshing is the slow part of showing a big shape, and the viewport's memory of it ends with the session. So **every
shape keeps its finished mesh on disk** (in FielDes's cache folder, never in your project) once it has taken a while to
mesh (a sphere is not worth a file), and is shown from there at once the next time it is rendered — when you open the
script again, or after you changed it and changed it back. It is **on** unless you turn it off: the model tree's
**cache button** on every shape (a stack of disks; a menu entry in the right-click menu too) writes the line
`part = render_cache(part, False)` under the shape's definition; click it again (or delete the line) to have it on
again. `part = render_cache(part)` says the default aloud and keeps the mesh however quickly it was made.

The mesh is looked up by what the shape *is*: its expression with the numbers it is drawn with (a dragged `var()`
is another shape), what colours it, the render region, resolution and quality, and the STEP files it uses (their size
and time). When **anything about the math changes** the key is another one: the shape is meshed again, shown as
usual, and the new mesh is kept. The button shows what happened — blue: on, green: the mesh on screen was read from
the cache, amber: this shape cannot be kept (hover for why).

`render_cache_key(shape)` shows the key a shape is kept by (the same text in every run for the same math, another one when
anything about the math changes, `None` when the shape cannot be kept).

A shape can be kept when everything it is made of can be recognised from one run to the next: operations, numbers,
`var()`s, imported meshes and parts, lattices and their surface coordinates, field-driven sizes. A shape shown with the
fields of a solver (a result coloured by stress) cannot: the solvers have caches of their own. The result of `manufacturing_analysis` and
`manufacturing_optimization` can -- its fields are expressions -- and its mesh is kept with the values of every field at its vertices (the key holds each field).
The meshes that come with the program (`seed-cache/render-cache`, the pictures of the guided tour's printer steps) are read where they are when the
folder has none. The folder holds at
most 2 GB (`FIELDES_RENDER_CACHE_MB` changes that), the least recently used files first out; **Settings → Clear caches**
deletes all of it (and the field cache's files). A mesh is tied to the build that made it (its key holds the time of the program and of the Python library), so a new build never shows a mesh of an older one, and the first start of a new build deletes the old ones from the folder. The program also tidies the folder as it runs, 20 s after a start and every six hours: a mesh that none of the files you opened lately still holds, and one nothing has asked for in two weeks, is deleted. The window's status bar ends with the build it is (`build 2026-11-03 20:05`), so that a picture and a bug report say which program they came from.

## Editing while it runs

The script runs again after every edit, and an edit usually has nothing to do with most of the shapes. Three things keep
the work that does not need doing from being done:

- **A shape that did not change is not meshed again.** Its numbers (`var(...)`) are told apart by the statement they are
  written in and their place in it -- not by how many `var()`s come before them in the script. A new line above a shape, a
  comment, a number changed in another statement, another variable added: the shapes stay as they are, and a render that is
  going on goes on. (What does restart a render is what the render is made of: the shape's expression, its colours, the
  region, the resolution, the quality.)
- **Only the last of a row of edits runs.** The edits of a quick series (typing, several clicks in the model tree) each
  ask for a run of the script as it was then; a run that a newer edit has replaced is not made, and the one that is running
  is told to stop. A script that takes a minute to run does not run six times for six clicks.
- **An edit that does not touch the statement that runs does not stop it.** Showing or hiding a model above an optimisation or
  an analysis that is going, or writing anything below it, is put into the run as it goes: the calculation carries on (it
  can be minutes), and what you unhid is drawn at once. Only an edit of what that statement is made of -- a number in it or in a
  statement it uses, a line added above it -- stops it, and then at once, not when the solver has finished meshing.
- **A part of the script that is stopped half-way shows its last whole result.** The viewport keeps what it had until a run
  is done; an error in the middle of typing does not empty it.

Two more things hold while a long render or a long analysis is going on:

- **A long render is never stopped by a change that has nothing to do with it, and it does not hold the others up.** A render that
  is expected to be long (the next level has more than about 150 000 vertices) runs at a lower priority: it still uses every core that
  nothing else wants, but a small shape that was changed meanwhile is meshed first -- a tiny sphere next to a gyroid that takes half
  a minute was ready in a third of a second -- and a part that is hidden needs no render at all, so it is gone at once.
- **The viewport follows a running analysis or optimisation.** What the statements before a long one have shown is drawn as soon as
  that statement begins, a part hidden or shown meanwhile is seen at once, and the new edit stops the old run within a moment (the
  tetrahedral mesher, which takes seconds on a fine element size, looks at the stop flag as the solvers do) and starts its own. The
  result of the run replaces the partial picture when it is done.

## The model tree

The model tree is **read from the script's text**, so it is there at once, whatever the script is doing (see *The model tree* in
the interface chapter). What only a run can tell it -- the exact kind of what a statement made, how far it reaches -- is **kept**:
after every run that worked, it is written to `scene-cache` in the cache folder (`FIELDES_SCENE_CACHE_DIR` moves it; the sixty
newest are kept), by the md5 of the script's text and of the program and library that made it. Opening the same text again lays
that on the rows **at once**, and they can be clicked while the script runs for the first time. A script that was changed since, or
another version of FielDes, has no kept facts: the rows show a guess from the function names until the statements have run.

**The buttons of a row act at once.** The eye, the lock and the render cache write their lines into the script, and the tree
changes in the same moment -- every row is on the line the edit gave it, the clicked model shows its new state -- without
waiting for the script to run. Several clicks in a row are all made, one after the other, from the tree as it is, and answered by
one run of the last text. The tree then reads the text again, a moment later, and that is the tree that stays: a click made in
that moment follows when it is there. The gizmo button changes its icon at once but its lines are the run's to say: a
second click on it waits for the run. A model that is selected is made ready to be dragged (`handles`, `gizmo` calls) once the
run is done, not while clicks are being followed.

Building the tree is fast: 400 models take about 60 ms (the rows are made apart from the view and put into it once).

## Resolution and quality

The viewport meshes the script's shapes over `view.set_bounds(...)` at `view.set_resolution(...)`
(ten samples across the longest side of a model for every unit of it: a hundred at the default 10) and `view.set_quality(...)` (1–10, mesh
accuracy). The mesher splits the region in halves until a cell is no larger than one over the samples per mm that comes to, so **the cost
changes in steps** of four to six times the vertices at every halving: doubling a resolution that just misses a halving costs nothing extra
until it crosses one. `roi_resolution` picks resolutions that are whole numbers of halvings.

- **The resolution is normed by the size of every model.** `view.set_resolution(r)` is how many samples go across the longest side of the box of a model -- ten for every
  unit of `r` (at most 2000) -- whatever the size of the model in mm and whatever is next to it. Scaling a model does not change its number of triangles, and a huge
  cylinder next to a small one have the same number of vertices. A model whose box could not be found (a formula too large to search, a shape drawn from its points)
  is normed by the box of the mesh it has, and by the region for its first picture. A result is a model like any other and is normed like one -- the result of a solver as well as the optimization of a topology or a check of a process (until 2026-11-15 the result of a solver was the one exception, meshed at the scene's number as samples per mm, so that the same number meant something else for it than for the plate's boundary conditions beside it); its colours are read from the elements at the vertices of whatever mesh is drawn. Raise `view.set_resolution` and every model gets finer; the quick first picture is sized
  by the model too. Models that have a resolution of their own (an imported part's, a render hint) keep it, as samples per mm, and so does a script that writes
  `auto_scale=False` (every model is meshed at the scene's resolution as samples per mm). `fieldes.view.resolution_per_mm(size)` says the samples per mm that comes to for a model `size` mm
  long; the exports (`export_mesh`, `export_layers`, `export_field`) use it when they are not given a resolution.
- Too coarse: thin walls and small features vanish (a lattice with 0.6 mm walls wants 3 samples per mm or
  more: for a part 100 mm long that is 300 samples across, so `view.set_resolution(30)`).
- Too fine: minutes of meshing (and gigabytes). Cancel with `Esc` and lower it.
- For imports, prefer `roi_resolution(model)` — every part gets its own resolution. See
  [Region and resolution](step-import.md#region-and-resolution).
- `view.set_quality(8)` is a good default; lower numbers are faster and rougher.
- **One body that needs more (or less) than the scene**: `custom_resolution(body, 8)` draws that body as if the scene's resolution (`view.set_resolution`) were 8 -- the SAME number, so `custom_resolution(body, 2)` in a scene at 2 is the body as it was and twice as much is twice as fine, and it is normed by the size of the body, as the scene's is. A fine part does not make the whole scene fine. It is a **property row under the variable** in the model tree -- an argument like any other: click it and its number is selected in the code, ready to be typed over; the bin takes the line away -- and an entry of the right-click menu. The finest a body can be drawn is 2000 samples along its longest side; a number above that is not an error: the body is drawn at the finest there is.
- **Quality of the exact STEP surface** is separate: `exclude(..., quality=64)` (points per full turn of a
  circle). The locked field of an excluded STEP part (its tessellation and the distance structure of the
  triangles) is made once per part and kept in memory while the script is run again; the kernel keeps the
  tessellation per file version.

## Long renders

- The status bar and the thin progress bar show what is meshing; the output pane shows the statement
  (`3/12`) and the progress of an operation inside it.
- `Esc` cancels a slow render.
- **Breakpoints** (`F9`) let you look at a half-built model while something later is slow.

## Making things faster

1. **Import once, tune later.** The STEP import is the slowest step. Keep the `import_model` line
   unchanged while you work on what comes after it.
2. **Render only what you need.** Hide what you are not working on (the eye in the model tree), set the
   region with `view.set_bounds` around the part you are looking at.
3. **Coarse first.** Lower `view.set_resolution` and the quality while composing, raise them for the final
   picture or STL.
4. **Analyses: coarse `element_size` first**, then halve it once to check convergence.
5. **Put expensive, rarely changed operations early** in the script, where caches keep them.
6. **Use the exact operations sparingly**: `offset_exact`, `round_edges` (and `fillet` where a face curves
   across the round) read the distance from the shape's own field with a few Newton steps, each a handful of
   calls of it (nothing is meshed), so a drawing of one costs several times the shape's own. Use them on the
   finished shape, not inside a loop.
