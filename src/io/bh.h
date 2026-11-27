#pragma once

// bildhauer's model file (.bh), described in docs/bh-format.md: a header and
// chunks, each with its own version, length and CRC-32. Unknown chunks are
// skipped, so newer files with extra data still open. Sculptris .sc1 files
// are read through the same ModelFile (importSc1 in io/sc1.h), but never
// written.

#include <cstdint>
#include <string>
#include <vector>

#include "core/mesh.h"
#include "core/paint.h"
#include "core/texmap.h"
#include "core/vec3.h"

namespace bh {

// OBJ export transform: p' = scale * p + offset (obj.md 2).
struct ExportTransform {
  float scale = 1.0f;
  Vec3 offset;
};

// A material slot as stored. In .bh the mask has the size of the paint
// images; an imported .sc1 may hold another size, which the canvas resamples.
struct PaintLayer {
  int slot = 0;
  std::string matcap;  // name of a built-in matcap, or an image path
  bool colored = false, additive = false, hidden = false;
  int width = 0, height = 0;  // of the mask
  std::vector<uint8_t> mask;
};

// What a model file holds.
struct ModelFile {
  // The stored mesh (with symmetry only the +x half); vertex and triangle
  // slots equal the file indices.
  Mesh mesh;
  ExportTransform exportTransform;

  // Paint mode data: UVs per triangle slot of `mesh`, the color layer
  // (0xAABBGGRR) and bump heights, each imageWidth x imageHeight, and the
  // material slots in use.
  bool painted = false;
  TextureMapping map;
  int imageWidth = 0, imageHeight = 0;
  std::vector<int32_t> color, bump;
  std::vector<PaintLayer> layers;

  bool imported = false;  // read from a Sculptris .sc1
  std::string warning;    // something that could not be read, the rest is usable
};

// Whether the data starts with the .bh header.
bool isBhFile(const std::vector<uint8_t>& data);

bool readBh(const std::vector<uint8_t>& data, ModelFile& out, std::string* error);

// The mesh (active elements in slot order) and, if map and canvas are
// given, its paint data. Writing the same model twice gives the same bytes.
void writeBh(const Mesh& mesh, const ExportTransform& transform, const TextureMapping* map, const Canvas* canvas,
             std::vector<uint8_t>& out);

// A .bh file, or a Sculptris .sc1 imported (out.imported), told apart by the
// first bytes.
bool readModel(const std::vector<uint8_t>& data, ModelFile& out, std::string* error);

// Puts the stored images and material slots into a canvas of the images'
// size, made for the file's mesh and mapping.
bool paintToCanvas(const ModelFile& file, Canvas& canvas, std::string* error);

// Pairs triangles into quads by a marker per triangle slot (1 = first, 2 =
// second triangle of a quad), as .bh and .sc1 store them: T1 = (v0, v1, v2),
// T2 = (v2, q, v0), the shared diagonal is T1's edge e2. Pairs that do not
// share that edge stay triangles.
void applyQuadMarkers(Mesh& mesh, const std::vector<uint8_t>& markers);

}  // namespace bh
