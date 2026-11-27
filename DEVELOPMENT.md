# bildhauer: notes for developers

How bildhauer is built: the clean-room approach, the source layout, building
and testing, the viewer's keys and snapshot flags, and the status of each
part. The user-facing description is in [README.md](README.md).

## Approach (clean room)

1. **Analysis (`re/`)**: understand Sculptris' behavior, data formats and
   algorithms and **describe** them in `re/docs/`.
2. **Implementation**: written fresh from the docs. No code, shaders, images
   or matcaps from Pixologic are copied into the implementation.

The disassembly (`re/_work/`) stays local and is not committed. Decompiling to
read Sculptris' own file format is covered by interoperability
(§69e UrhG); the implementation itself is based only on the descriptions.

## Layout

```
re/
  docs/
    sc1-format.md     .sc1 file format (fully reconstructed, validated)
    mesh-core.md      mesh data structure, edge split, brush tessellation, collapse, reduction, beautify, subdivision
    symmetry.md       mirror symmetry: half-mesh model, switching on/off, plane snapping
    brushes.md        all 11 brushes, stroke/dab model, falloff, mask, picking
    paint.md          paint mode: color/bump painting, bump normals, matcap shading, material layers
    function-map.md   functions in Sculptris.exe with their debug strings
  tools/
    sc1.js            .sc1 reader/writer, OBJ export (node tools/sc1.js)
    annotate.js       annotates dumpbin listings (strings, imports, labels)
    fileonly.js       strips undo memory-stream branches from readmesh/writemesh
    funcmap.js        generates docs/function-map.md
    names.json        function names, shown by annotate.js
    fn.js, clean.sh   print one function (clean.sh strips debug boilerplate)
    const.js          read float constants from the EXE
  _work/              disassembly and intermediate results (local only)
src/                  implementation (C++20, OpenGL)
  app/                viewer (Win32 + OpenGL): state (app), commands (document),
                      drawing with GLSL paint shading when OpenGL 2.0 is there
                      (render, gl2), mouse and keys (input), UI (ui), matcaps
                      computed or read via Windows Imaging (matcaps), snapshots
  core/               mesh kernel (mesh.h), brushes (brush), picking (pick),
                      edge split + brush tessellation
                      (tessellate), collapse + reduction (reduce), relaxation +
                      beautify (relax), subdivision, symmetry, UV atlas
                      (texmap), painting (paint)
  io/                 .bh model file (bh, docs/bh-format.md), .sc1 import (sc1),
                      byte buffers and file writing (binary), OBJ export
third_party/
  imgui/              Dear ImGui 1.92.9 (MIT, see its LICENSE.txt) with the Win32
                      and OpenGL 2 backends; only what the viewer needs
tests/
  bh_test.cpp         .bh round trip (generated model, painted, imported samples),
                      damaged, cut off and newer files, unknown chunks
  sc1_test.cpp        validates the .sc1 import + mesh kernel against real .sc1 files
  ops_test.cpp        runs every mesh operation and checks validity and topology
  brush_test.cpp      picking and all 11 brushes on real meshes
  texmap_test.cpp     UV atlas on every sample, stored UVs of painted files
  paint_test.cpp      texel baking, range query, color/bump/flatten dabs, undo,
                      stamps, heightmask, Fill/Clear, material masks, tangents, saving and loading paint data
  obj_test.cpp        OBJ export read back: counts, transform, closed surface, normals, UVs, quads
  brush_bench.cpp     times strokes phase by phase (not a test; brush_bench <file.sc1>)
```

### Building and testing

Needs CMake ≥ 3.25, Ninja and MSVC; the VS Build Tools bring all three. From
a shell where `vcvars64.bat` has run:

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
ctest --test-dir build --output-on-failure
```

**Version.** A release sets its version in `project()` in `CMakeLists.txt`
(it goes into the exe and its file properties) and in `versionName` /
`versionCode` in `android/app/build.gradle`. The GitHub tag is that version
with a `v` (`v0.1.4`): the Windows app compares the tag of the latest release
with its own version to offer the update (`src/app/update.cpp`). An exe
released without the bumped version would offer its own release as an update.

Release builds (the ZIP on GitHub) link the C++ runtime statically, so the
exe needs nothing but Windows:

```bat
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build build-release --target bildhauer
```

The ZIP holds `bildhauer.exe`, `README.md`, `LICENSE.txt` and Dear ImGui's license
as `LICENSE-imgui.txt`.

### App icons

Both apps use the logo `docs/bildhauer.png` as their icon. After changing it,
run `powershell -File tools/make-icons.ps1`: it writes `src/app/bildhauer.ico`
(embedded through `src/app/bildhauer.rc`) and the Android launcher icon
layers in `android/app/src/main/res/mipmap-*`.

### Android tablet prototype

The experimental Android build shares `src/core`, `src/io`, the document
operations and stroke interaction with Windows. The Android project,
build/install script, controls, supported features and device smoke test are
documented in [android/README.md](android/README.md). Platform-specific
implementations live in `src/platform/windows` and `src/platform/android`.
The Windows build remains available through the existing CMake commands.

### Measuring performance

`tools/perf-bench.ps1` measures the same model files on the PC and on an
Android device: every brush at three sizes, the undo copy, loading, saving,
peak memory and frame times. It simulates no input. The results go to
`build/perf/results.csv` and `build/perf/render.csv`.

```powershell
.\tools\perf-bench.ps1 -Device pc -Model my.bh
.\tools\perf-bench.ps1 -Device android -Serial <adb-serial> -Model my.bh
```

The Android device needs a debug build of the app installed, and its screen
on and unlocked. `-Model` adds a real model. Do not leave it out: generated
spheres spread their triangles evenly, while a sculpted model is dense where
the brush works, and a stroke on it costs several times as much at the same
triangle count. A stroke first and last on each model (`canary` rows) shows
whether the device throttled. `-RenderOnly` measures only the frame times on
Android and prints a stroke frame phase by phase.

Picking and the brushes search a bounding box tree over the triangles
(`src/core/mesh_tree.*`, `tests/mesh_tree_test.cpp`), so that they cost what
lies under the brush, not what the model holds. The mesh keeps it up to date,
and it is copied along with the mesh.

Both renderers keep the sculpt mesh in buffers on the graphics card and send
only what a stroke changed (`src/app/gpu_mesh.*`, `tests/gpu_mesh_test.cpp`).
Without OpenGL 2.0 the Windows viewer falls back to `drawMesh` in
`src/app/render.cpp`, which rebuilds its arrays every frame.

### Running the Windows viewer

```bat
build\bildhauer.exe "F:\Grafik\Sculptris Alpha 6\models\head.sc1"
```

Without a file it starts with an icosphere. The tools sit in the tool ring at
the left edge of the view (`src/app/tool_ring.*`, idea and geometry from
Paintling's spec 007): closed, only the current tool shows as a circle cut by
the edge; hovering over it for 0.3 s, or clicking it, rolls it out into a
column of all tools (own icons, drawn as vector shapes: `src/app/icons.cpp`),
and after a choice it rolls back in around the new tool. Space opens the brush menu around
the pointer (`src/app/brush_menu.*`):
Size and Strength as arcs, the tool's switches as segments at the bottom,
the middle free; held, it closes with the key, tapped, it stays open until
Space, Escape or a click beside it. Segments with an arrow open a panel
beside the ring (the second level): the brush mask (Draw, Smooth, Flatten),
in paint mode Colors, Brush (hardness, angle falloff, fill) and Stamp (with
the heightmask); resting on the title shows what the tool does. Pointing at
or dragging Size fades the ring, so the brush circle on the model shows
through it. The panel on the right
holds what concerns the whole model (symmetry, subdivide, reduce; in paint
mode the material layers). In the view, the axes at the top right show the
camera and turn it to a side on click; the bar at the bottom frames the model
and toggles the wireframe. The mode is shown in the middle of the menu bar,
the status bar names the mouse buttons and keys of the current tool, and
Help > Mouse and keys lists all shortcuts.

Mouse: LMB sculpts or paints (Ctrl inverts; sculpt: with Mask Ctrl unmasks,
Shift smooths), RMB or Alt+LMB orbit, MMB pan, wheel zoom.

Keys in both modes: Ctrl+N new, Ctrl+O open, Ctrl+S save, Ctrl+Shift+S save
as, Ctrl+Z undo, W wireframe; `[` `]` (or `,` `.`) size of the current tool,
with Ctrl its strength (also `-` `=`). Open reads `.bh` files and imports
Sculptris `.sc1` files (docs/bh-format.md). Save writes `.bh` only: back to
the `.bh` that was opened, or, for a new model or an imported `.sc1`, asking
for the file first (suggesting `<name>.bh`), so an imported `.sc1` is never
overwritten. New, Open and closing ask to save unsaved changes.

Sculpt mode, keys as in Sculptris: D Draw, B Smooth, G Grab, C Inflate,
F Flatten, V Pinch, M Mask, E Crease, R Rotate, T Scale, Y Reduce brush;
pressing a tool key again toggles its option (Clay, Lock plane, Global).
Ctrl+D subdivide, Ctrl+Y reduce all, Ctrl+P paint mode (asks first: it is one
way, as in Sculptris). Symmetry is switched in the panel or the Edit menu:
off mirrors the stored half into a full mesh, on keeps the +x side and drops
what differs on the -x side (both undoable). The Brush mask section loads a
grayscale image (the same as in paint mode); Draw, Smooth and Flatten then
work only where it is bright, the stamp lying on the surface under the brush
(Fixed with Angle, Directional or Random as in paint mode).

Paint mode (files with paint data open in it): D Paint color, B Paint bump,
F Flatten bump; with Shift `[` `]` change the hardness; N shows the bump
normal map. Ctrl+F fills the whole color layer (or the edited layer's mask)
with the primary color, or with a bump tool clears the bump, as far as the
Strength slider says; Ctrl+Shift+F fills with the secondary color or empties
the mask. The Stamp panel of the brush menu loads a brush mask (shapes where a
dab paints, from the image's brightness) and a brush texture (Paint color
paints its colors, the bump tools its brightness) from image files, for
example Sculptris' `textures` folder; the stamp lies in the screen plane,
turned by Angle, or follows the stroke (Directional) or turns randomly
(Random). Surface angle falloff paints less where the surface turns away
from the view. Heightmask lets Paint color reach only what lies above the
brush area's average height, from the bump layer and/or the geometry
(Cavity: below it; Depth makes it more selective). Shading follows paint.md 4.1: the matcap lights the paint color
like a hard-light layer, with the bump normals. Materials: L adds a layer (up
to 15), 0-9 choose what Paint color paints (0 the color layer, n the mask of
layer n), M cycles the built-in matcaps of that slot, O loads a matcap image
for it, C toggles Colored, A additive blending, H hides the layer. Matcap
images named in a painted model are loaded from where the file says, if they
exist.

`--snapshot out.png [--demo] [--paint] [--symmetry-off] [--bump-normals] [--save] [--no-ui]
[--brush-mask image] [--brush-texture image] [--heightmask] [--cavity]
[--export-obj file.obj] [--obj-normals] [--tool-ring 0..1] [--brush-menu] [--brush-menu-panel n] [--brush-menu-size]`
renders one frame (after a few demo strokes, in paint mode with paint strokes
and a gold layer; --brush-mask also shapes the sculpt strokes; --save saves as `<name>.bh` first (over an opened `.bh`); --tool-ring holds the tool ring between closed and open; --brush-menu shows the brush menu open, --brush-menu-panel with segment n's panel, --brush-menu-size with Size pointed at and the ring faded) and exits.

The test data is not part of the repository. By default the tests use the
`.sc1` files from `BILDHAUER_SCULPTRIS_DIR` (`data/`, `models/`) and
`re/_work/models/`. Pass other files with
`-DBILDHAUER_SC1_SAMPLES="a.sc1;b.sc1"`.

### Rebuilding the analysis environment

```bash
DUMPBIN="/c/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/Tools/MSVC/14.51.36231/bin/Hostx64/x86/dumpbin.exe"
"$DUMPBIN" /DISASM:NOBYTES /SECTION:.text "F:/Grafik/Sculptris Alpha 6/Sculptris.exe" /OUT:re/_work/sculptris.asm
node re/tools/annotate.js "F:/Grafik/Sculptris Alpha 6/Sculptris.exe" re/_work/sculptris.asm re/_work/sculptris.ann.asm
node re/tools/funcmap.js re/_work/sculptris.ann.asm > re/docs/function-map.md
```

[REA](https://github.com/morluto/rea) (`npm i -g rea-agents`) is registered as
an MCP server. Without a native engine it only covers engine-free PE checks
(e.g. resources); decompiling needs Ghidra 12.1.x via `GHIDRA_INSTALL_DIR`
(check with `rea doctor`).

## Status / roadmap

| Area | Status | Key functions |
|---|---|---|
| `.sc1` format | done; since 2026-11-27 bildhauer only imports it and saves its own `.bh` | `writemesh` 0x4419F0, `readmesh` 0x443912 |
| Mesh data structure (vertex/edge/triangle stores) | documented | `AddTriangle` 0x40B2A0, `VertexAddTriangle` 0x40A010 |
| Dynamic tessellation (splitting edges under the brush) | documented | `Tesselate` 0x40D220, `TesselateForBrush` 0x415000 |
| Reduction (collapsing edges), beautify | documented | `CollapseEdge` 0x40E5F0, `ReduceMesh` 0x4105F0 |
| Subdivision (triangles and quads, smooth/flat) | documented | `SubdivideMesh` 0x40F8C0 |
| Symmetry (half mesh, on/off, seam) | documented; brush picking on the mirror side open | `SetSymmetry` 0x412170, `Symmetry_SnapPlaneVertices` 0x411FF0 |
| Brushes (all 11 tools) | documented, incl. slider mapping, dab path and brush mask; Rotate/Scale symmetry details open | `Brush_Dispatch` 0x41A740 |
| Picking (depth buffer in sculpt mode, ray cast + tree in paint mode) | documented; tree maintenance open | `PickDepth` 0x409200, `PickSurface` 0x408DB0 |
| Paint mode: painting (color, bump, flatten), bump normals | documented, incl. Fill/Clear, stamps and heightmask | `PaintDab` 0x426B90, `PaintTexels` 0x4257A0 |
| Paint mode: UV atlas | pipeline outlined only; bildhauer uses its own unwrapping (decision 2026-10-18) | `BuildTextureMapping` 0x4275A0 |
| Matcap shading, material layers | documented | `data/*.gls` (behavior only), slots 0x5174B0 |
| `.sbm` format (`SBM-V12`) | not used by Alpha 6 (legacy sidecar of old files) | |

Implementation:

| Area | Status |
|---|---|
| Mesh kernel (stores, add/remove triangle, normals, validation) | done (`src/core`), tested on all samples |
| `.bh` model file (mesh, mask, quads, export transform, paint data) | done (`src/io/bh`, docs/bh-format.md); round trip byte-identical, damaged and newer files refused, unknown chunks skipped |
| `.sc1` import, mesh loading, mirroring | done (`src/io/sc1`); every known version, painted files included; never written |
| OBJ export as Sculptris writes it (export transform, mirrored half, UVs in paint mode, quads) | done (`src/io/obj`, File menu); re/docs/obj.md, read back and checked on all samples |
| Edge split, brush tessellation, collapse, reduction, beautify, subdivision (incl. quads) | done (`src/core`); topology kept on all samples and a quad cube |
| Brushes (all 11), strokes, picking | done (`src/core`); tested on all samples |
| Sculpt brush mask (Draw, Smooth, Flatten) | done (`src/core/brush`, brush menu); after brushes.md 3.4 |
| Viewer: matcap rendering, mirrored half, sculpting, undo, open/save | done (`src/app`) |
| UI: tool ring with own icons, brush menu (Space) with panels, model panel, mode switch, axes and view bar, status bar hints | done (`src/app/ui`, `src/app/icons`, Dear ImGui) |
| Symmetry switching with plane-valence reduction | done (`src/core/symmetry`); on and off on all samples, quads kept; model panel and Edit menu |
| Paint mode: texture mapping (own UV atlas; stored .sc1 UVs, images and materials decoded) | done (`src/core/texmap`, `src/io`); atlas checked on all samples, packing coverage 23-50 % |
| Paint mode: brush mask and brush texture (stamps), Fill/Clear, heightmask | done (`src/core/paint`, brush menu); stamp frame, depth falloff, stamp building and heightmask ramps after paint.md 3.2, 3.3, 3.6 |
| Paint mode: painting (color, bump, flatten), bump normals, tile undo | done (`src/core/paint`); formulas checked against paint.md, stored images load unchanged |
| Paint mode: matcap shading with bump, material layers, saving paint data | done (`src/app`, `src/core/paint`, `src/io`); saved files load back identically and open in Sculptris Alpha 6 without visible differences (checked by hand 2026-10-21) |

Planned: a retopology mode (an iterative quad remesh for further work in
Blender). Milestones, data model and acceptance criteria are in
[docs/retopo-plan.md](docs/retopo-plan.md).

## License

bildhauer is released under the MIT License, see [LICENSE](LICENSE). This
covers the code and the documentation in `re/docs/`. Dear ImGui in
`third_party/imgui/` keeps its own MIT License (`third_party/imgui/LICENSE.txt`).
Sculptris and its files remain the property of their owners; bildhauer
contains none of them (see "Approach").
