# Retopology mode: milestone plan

Status: plan, nothing built yet (2026-11-27). It replaces the earlier
draft (M1–M6 with triangle decimation and an animation check). Why: the
target is a quad mesh with clean edge loops, not a decimated triangle mesh,
and bildhauer does not animate anything.

## Goal

An iterative retopology loop inside bildhauer:

```
sculpt ──► retopo preview ──► steer density and edge flow ──► back to sculpting ──► …
                                        │
                                        └──► export the quad mesh as OBJ ──► Blender
```

The result is a lower-resolution, quad-dominant mesh. An animator can read
its edge loops: rings around the eyes and mouth, loops along the folds, a
clean center seam. Work continues on it in Blender (UVs, rigging,
subdivision, baking).

### Not goals

- Animation, rigging or deformation tests inside bildhauer (the old M6).
  Blender checks whether the mesh deforms well.
- Polygon budgets or "saving elsewhere". Density is set by a global slider
  plus a brush. The user decides where detail goes.
- Hand-placing polygons (manual retopo as in Blender's poly build). The
  user steers an automatic remesher. They do not draw faces.
- UVs, normal map baking or paint transfer onto the quad mesh.
- Sculpting on the quad mesh. Dynamic tessellation would break the quads
  anyway.

## Principles

1. **The sculpt is the source of truth.** The quad mesh is derived from it
   and knows which input it came from. A result whose input changed is
   shown as outdated. It is never patched silently.
2. **Guidance lives on the sculpt.** Density and guide strokes are stored
   with the sculpt and survive sculpting, tessellation, reduction, undo and
   saving. Nothing is cleared when the user switches modes.
3. **Deterministic.** The same input, settings and seed give the same quad
   mesh, byte for byte. Tests rely on this.
4. **Stable across iterations.** A local sculpt change gives a local
   change in the quad mesh. This is an acceptance criterion, measured on
   real models (M5), not a hope.
5. **Symmetric models are remeshed as a half.** The remesher runs on the
   stored +x half with the plane as a constraint, and `mirrorHalf` builds
   the full mesh. This gives a clean center loop and halves the work.
6. **Platform-free core.** The remesher lives in `src/core/retopo` with no
   OpenGL, no ImGui and no new dependency, so it runs unchanged on
   Android. It runs on a background thread and can be cancelled.

## What bildhauer already has

| Need | Existing piece | Gap |
|---|---|---|
| Vertex attribute that survives sculpting | the mask `weight`: averaged on split (`splitEdge`), kept on collapse | a second attribute, `density`, wired the same way; `subdivide` resets the mask but must keep density |
| Quads in the mesh and in the OBJ | `quadMarkers` (triangle pairs), quads in `meshToObj` | a converter from the remesher's faces to `Mesh` + `quadMarkers` |
| Symmetry | stored half, `onSymmetryPlane`, `mirrorHalf`, `snapPlaneVertices` | the seam as a remesher constraint |
| Surface queries | `MeshTree::ray`, `MeshTree::sphere` | a closest-point query (deviation, guide reprojection, field transfer) |
| Model file with room for new data | `.bh` chunks; unknown chunks are skipped (docs/bh-format.md) | `DENS` and `RTPO` chunks |
| Undo | `std::deque<Mesh>` of whole meshes | an input revision per undo step and the guides in the step |
| Brush strokes, picking, tool ring, brush menu | `src/core/brush`, `src/core/pick`, `tool_ring`, `brush_menu` | retopo tools in the ring |
| Background work | `update.cpp` uses `std::thread` | a cancellable job with a progress value |

## Algorithm choice

The core is **field-aligned quad remeshing** after *Instant Field-Aligned
Meshes* (Jakob, Tarini, Panozzo, Sorkine-Hornung, SIGGRAPH Asia 2015):

1. a hierarchy over the input vertices,
2. an orientation field (4-RoSy), smoothed and constrained by guide strokes
   and boundaries,
3. a position field (4-PoSy) at the target edge length, which density
   scales locally,
4. extraction of the quad-dominant mesh, then cleanup (non-manifold bits,
   tiny faces, n-gons split into quads and triangles).

Why this method: it works locally and fast. The paper describes exactly
the interactive tools this loop needs (orientation strokes, edge strokes).
A warm start from the previous field keeps results stable. QuadriFlow
gives cleaner meshes with fewer poles. It optimizes globally, though, so
it suits local corrections less well. It stays a fallback if the spike
shows that Instant Meshes is too noisy.

Port or embed is decision **D1** in M0. The reference implementation
depends on Eigen, TBB and nanogui. bildhauer has no dependencies besides
Dear ImGui and builds the same core for Android. The recommendation is our
own port of the four steps above (a few thousand lines), written from the
paper, with the reference implementation as a test oracle in the spike.
Taking code from it is possible too. Its license is BSD-style, but check
it before taking any code.

## Data model

```cpp
// src/core/retopo.h (sketch)
struct RetopoSettings {
  int targetFaces = 4000;    // for the whole model, mirrored half included
  uint32_t seed = 1;
  bool pureQuads = false;    // D2: quad-dominant or pure quads
};

struct Guide {               // a stroke on the sculpt
  std::vector<Vec3> points;  // on the surface, re-projected after sculpting
  std::vector<Vec3> normals;
  bool closed = false;       // a ring (eye, mouth)
  enum Kind : uint8_t { Flow, Edge } kind = Flow;  // Edge: a loop must run along it (M6)
};

struct QuadMesh {            // the result
  std::vector<Vec3> positions;
  std::vector<std::array<int, 4>> faces;  // [3] == -1: triangle
};

struct RetopoState {
  RetopoSettings settings;
  std::vector<Guide> guides;
  QuadMesh result;
  uint64_t resultInput = 0;  // input revision the result was built from
  std::vector<Vec3> field;   // last orientation field per input vertex, for the warm start (M5)
};
```

- `Vertex::density` (float, 0 = neutral): local edge length =
  global length × 2^(-density). It is wired like `weight` in `splitEdge`,
  `collapseEdge`, `subdivide`, `symmetryOn`/`symmetryOff` and `mirrorHalf`.
- **Input revision.** `App` counts a revision that goes up with every change
  to the mesh, density, guides or settings. Each undo step stores the
  revision it restores. Undoing back to the state of the result makes the
  result current again, with no recompute.
- **Undo steps** become `{Mesh, revision, guides}` instead of a bare `Mesh`.
  The budget counts the guides too.
- **In the file.**
  - `DENS` v1: the per-vertex density in `MESH` order, run-length encoded
    like the mask. It is written only if any vertex is non-zero.
  - `RTPO` v1: settings, guides, the result and the CRC-32 of the `MESH`
    payload the result was built from. The CRC already exists, because
    every chunk has one. On loading, a matching CRC means the result is
    current. A different CRC means it is shown as outdated.
  - Old files and older bildhauer versions are unaffected: both skip
    unknown chunks.

## Milestones

Release 1 is M0–M3: automatic retopo that is good enough for Blender.
Release 2 is M4–M5: steering and iteration. M6 is planned only after
feedback on release 1.

### M0: Spike (gate, 1–2 days)

Run the reference Instant Meshes on 3–5 real heads and busts (the sample
files and their `.bh` versions, exported as OBJ from bildhauer).

- Quality. Are the loops around the eyes and mouth readable without
  guides? How many poles, and where?
- Stability. Make a small sculpt change at the eyelid, run again with the
  same seed and look at the mouth.
- Time. Measure at 100k, 300k and 1M triangles for 2k, 5k and 10k faces.
- Seam. Check the half mesh with the plane as a boundary.

Result: `docs/retopo-spike.md` with pictures and numbers, plus the
decisions:
- **D1** port or embed,
- **D2** quad-dominant or pure quads (pure quads doubles the resolution),
- **D3** the range of the density slider,
- **go/no-go** for Instant Meshes, with QuadriFlow as the fallback.

If no-go: rework this plan before M1.

### M1: Retopo mode and data

- A Retopo mode next to Sculpt. Unlike Paint it works both ways, and it is
  reachable from sculpt mode only (painted models: decision **D4**,
  default "not in release 1").
- `RetopoState` in `App`, the input revision, undo steps with revisions.
- The result is drawn as a wireframe overlay on the shaded sculpt, with an
  "outdated" state (grayed, with a hint in the status bar).
- A Compute button. It starts the background job (a stand-in remesher
  until M2), shows progress and can be cancelled. Mode switches and camera
  moves never start it.
- The `RTPO` chunk with settings and result.

Done when:
- switching Sculpt → Retopo → Sculpt → Retopo computes nothing;
- sculpting makes the result outdated; undoing back makes it current;
- a model with a result round-trips through `.bh` byte-identically
  (`bh_test`), and older files load without a result;
- the UI never blocks during Compute; Cancel leaves the old result.

### M2: Automatic quad remesh (first usable state)

- `src/core/retopo`: hierarchy, orientation field, position field,
  extraction, cleanup, as decided in M0.
- It runs on the stored half with the plane as a boundary constraint.
  Seam vertices are snapped to x = 0, then mirrored with `mirrorHalf`.
- A global density slider (target face count) and the seed in the retopo
  panel.
- **File > Export retopo mesh (OBJ).** It converts to `Mesh` + `quadMarkers`
  and goes through `writeObj` with the export transform and the mirrored
  half.
- `tests/retopo_test.cpp` on the samples.

Done when:
- every sample gives a mesh that passes `validate()` after conversion,
  with ≥ 95 % quads (100 % with pure quads);
- running twice gives identical bytes;
- the full mesh of a symmetric model has a center seam that forms an edge
  loop on x = 0, with no doubled vertices and no faces crossing it;
- the target face count is met within ±10 %;
- time: a 300k-triangle half at 5k faces takes under 3 s on the desktop
  and under 15 s on the tablet (to be checked against the spike numbers);
- the exported OBJ opens in Blender as one connected mesh, and Select Loop
  runs around the head without breaking at the seam (checked by hand).

### M3: Reading topology

Tools to read the mesh the way an animator does:

- **Loop highlight.** Hovering over an edge highlights its whole loop.
  The walk crosses valence-4 vertices and stops at poles and boundaries.
  Hovering over a face highlights its face ring.
- **Poles.** Valence 3 and 5 are colored differently; 6 and more are
  shown as a warning. The panel shows their counts.
- **Deviation heatmap.** It colors the distance from the quad mesh to the
  sculpt, relative to the local edge length. This needs a closest-point
  query in `MeshTree`, tested in `mesh_tree_test`.
- Stats in the panel: faces, quads, triangles, poles, maximum deviation.

Done when:
- a loop on a quad cylinder and a torus closes; on a pole cube it stops
  at the poles (unit tests);
- the heatmap is 0 for a quad mesh that lies exactly on the sculpt and
  grows with an offset (unit test).

**End of release 1.**

### M4: Steering: density brush and guide strokes

- Retopo tools in the tool ring:
  - **Density.** Inverted (Ctrl) it removes density, like the mask tool.
  - **Smooth density.**
  - **Guide.** Draws a flow stroke on the surface. Closing it near its
    start makes a ring.
  - **Erase guide.**
- Density is drawn as a color overlay on the sculpt, only in retopo mode.
- Density is a vertex attribute (`Vertex::density`) wired through split,
  collapse, subdivide, symmetry on/off and mirroring, and saved as `DENS`.
- Guides are stored in `RTPO` and in undo steps. In the solver they
  constrain the orientation field around the stroke (flow) and act as a
  boundary-like alignment (rings).
- With symmetry, guides are drawn on either side and kept on the stored
  half, the same way brushes are.

Done when:
- density survives a sculpt stroke with tessellation, a reduction, a
  subdivision, symmetry off/on, undo and `.bh` save/load (`ops_test`,
  `bh_test`);
- with a ring guide around an eye, the test head gets a closed loop
  around the eye that Select Loop in Blender picks as one ring (checked by
  hand; automated: a loop walk in `retopo_test` that follows the guide
  closes);
- doubling the density over the face roughly halves the local edge length
  there (±20 %) and leaves the back of the head within ±10 %.

### M5: Iterating with the sculpt

- Going back to sculpting keeps everything. Density moves with the
  vertices. After each stroke, guides are re-projected onto the changed
  surface along their normals (closest point as the fallback).
- Recompute happens only for a new input revision. An option recomputes
  automatically when the user enters retopo mode.
- **Warm start.** The previous orientation field is carried over to the
  new sculpt by closest point and used as the starting value, with the
  same seed.
- **Stability measurement** in `retopo_test`: a scripted brush stroke
  changes one region (the eyelid), then the remesh runs again. The test
  compares the quad mesh in a region far away (the mouth).

Done when:
- after a local stroke, ≥ 90 % of the quad vertices outside 3 stroke radii
  keep their connectivity and move less than 10 % of the edge length (the
  threshold is set from the spike numbers before M5 starts);
- guides stay on the surface after Grab, Inflate and Flatten strokes
  (distance below 1 % of the edge length after re-projection);
- undoing all sculpt steps back to the result's input makes the result
  current again without recomputing.

**End of release 2.**

### M6: After feedback (not planned in detail)

Candidates, ordered by expected value:
- **Edge guides.** A loop must run exactly along the stroke (a position
  constraint, from the same paper).
- **Freeze a region.** Keep a confirmed part of the quad mesh and remesh
  only the rest, with a stitched border. This is the strongest
  stabilizer, and it takes much more work.
- Local fixes on the result: rotate an edge, dissolve a pole, merge
  triangles into quads.
- Retopo for painted models, and transferring the paint as a texture on
  the quad mesh.

## Risks

| Risk | Effect | Countermeasure |
|---|---|---|
| Remeshing is unstable across iterations | the core idea fails: fixing the eye breaks the mouth | warm start, fixed seed, guides; M5 measures it; freezing regions (M6) as the last resort |
| Instant Meshes gives too many poles or noisy loops on faces | the result is not good enough for animators | M0 gate; guides; QuadriFlow as the fallback |
| Extraction leaves non-manifold faces or holes | the export breaks in Blender | cleanup pass, `validate()` on every result in the tests, failing faces reported in the status bar |
| Thin parts (ears, fingers) collapse at low density | holes or welded parts | density brush; a warning from the heatmap |
| Seam: vertices near x = 0 that are not on the plane | doubled or torn center line | a snap and check after extraction, tested on every symmetric sample |
| Tablet time and memory at 1M triangles | slow or killed app | background job, progress, Cancel; hierarchy memory measured in the spike |
| License of taken code | MIT conflict | D1; a license check before any copy |

## Tests (summary)

| Test | Checks |
|---|---|
| `retopo_test` (new) | validity, quad ratio, face count, determinism, seam, loop walks, guide rings, stability, on all samples |
| `mesh_tree_test` | closest-point query against brute force |
| `ops_test` | density through split, collapse, subdivide, symmetry, mirror |
| `bh_test` | `DENS` and `RTPO` round trip, current/outdated detection via the `MESH` CRC, old files without the chunks |
| `obj_test` | retopo export: quads, mirrored half, export transform |
| `perf_bench` | remesh times for the M2 targets |

## Open decisions

| | Question | When |
|---|---|---|
| D1 | port Instant Meshes or embed it | end of M0 |
| D2 | quad-dominant or pure quads (or both as an option) | end of M0 |
| D3 | range and scale of the density slider | end of M0 |
| D4 | retopo for painted models in release 1 | start of M1 |
| D5 | the stability threshold for M5 | after M0, before M5 |
