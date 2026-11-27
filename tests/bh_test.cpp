// Validates the .bh model file:
//   - a model saved and loaded again is the same: vertices (position, mask
//     weight, plane flag), triangles with their flags and quads, symmetry,
//     export transform, and in paint mode UVs, images and material slots
//   - saving the loaded model again gives the same bytes
//   - damaged, cut off and newer files are refused with a message; unknown
//     chunks are skipped
//   - Sculptris .sc1 files given on the command line are imported and go
//     through the same round trip
//
// Usage: bh_test [file.sc1|file.bh...]   (without files: a generated model only)

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

#include "core/mesh.h"
#include "core/paint.h"
#include "core/texmap.h"
#include "io/bh.h"
#include "io/binary.h"

using namespace bh;

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) ++failures;
}

// Active elements in slot order, as the file stores them.
bool sameMesh(const Mesh& a, const Mesh& b) {
  if (a.symmetric != b.symmetric || a.numVertices() != b.numVertices() || a.numTriangles() != b.numTriangles())
    return false;
  std::vector<int> ia(a.vertexSlots(), -1), ib(b.vertexSlots(), -1);
  std::vector<int> va, vb;
  for (int v = 0; v < a.vertexSlots(); ++v)
    if (a.vertex(v).active) { ia[v] = int(va.size()); va.push_back(v); }
  for (int v = 0; v < b.vertexSlots(); ++v)
    if (b.vertex(v).active) { ib[v] = int(vb.size()); vb.push_back(v); }
  for (size_t i = 0; i < va.size(); ++i) {
    const Vertex &x = a.vertex(va[i]), &y = b.vertex(vb[i]);
    if (!(x.pos == y.pos) || x.weight != y.weight || x.onSymmetryPlane != y.onSymmetryPlane || x.hidden != y.hidden)
      return false;
  }
  std::vector<int> ta, tb;
  for (int t = 0; t < a.triangleSlots(); ++t)
    if (a.triangle(t).active) ta.push_back(t);
  for (int t = 0; t < b.triangleSlots(); ++t)
    if (b.triangle(t).active) tb.push_back(t);
  for (size_t i = 0; i < ta.size(); ++i) {
    const Triangle &x = a.triangle(ta[i]), &y = b.triangle(tb[i]);
    if (x.fileFlag != y.fileFlag) return false;
    for (int k = 0; k < 3; ++k)
      if (ia[x.v[k]] != ib[y.v[k]]) return false;
    auto marker = [](const Mesh& m, int t) { return t < int(m.quadMarkers.size()) ? m.quadMarkers[t] : 0; };
    if (marker(a, ta[i]) != marker(b, tb[i])) return false;
  }
  return true;
}

bool sameCanvas(const Canvas& a, const Canvas& b) {
  if (a.width() != b.width() || a.height() != b.height() || a.colorImage() != b.colorImage() || a.heights() != b.heights())
    return false;
  for (int k = 0; k < kMaxMaterials; ++k) {
    const Material &x = a.material(k), &y = b.material(k);
    if (x.used != y.used) return false;
    if (x.used && (x.matcap != y.matcap || x.mask != y.mask || x.colored != y.colored || x.additive != y.additive ||
                   x.hidden != y.hidden))
      return false;
  }
  return true;
}

bool sameMapping(const TextureMapping& a, const TextureMapping& b) {
  if (a.size != b.size || a.numCharts != b.numCharts || a.texverts.size() != b.texverts.size() ||
      a.corners != b.corners || a.chart != b.chart || a.frames.size() != b.frames.size())
    return false;
  for (size_t i = 0; i < a.texverts.size(); ++i)
    if (a.texverts[i].u != b.texverts[i].u || a.texverts[i].v != b.texverts[i].v ||
        a.texverts[i].vertex != b.texverts[i].vertex)
      return false;
  for (size_t i = 0; i < a.frames.size(); ++i)
    if (!(a.frames[i].uvOrigin == b.frames[i].uvOrigin) || !(a.frames[i].center == b.frames[i].center))
      return false;
  return true;
}

// Saves the model, loads it again, compares, and saves once more.
void roundTrip(const ModelFile& model, const Canvas* canvas) {
  std::vector<uint8_t> data;
  writeBh(model.mesh, model.exportTransform, canvas ? &model.map : nullptr, canvas, data);
  ModelFile back;
  std::string err;
  const bool read = readBh(data, back, &err);
  check(read && !back.imported && back.warning.empty(), "save and load" + (read ? "" : ": " + err));
  if (!read) return;
  check(sameMesh(model.mesh, back.mesh), "mesh identical (positions, mask, flags, quads, symmetry)");
  std::string why;
  check(back.mesh.validate(&why), "loaded mesh invariants" + (why.empty() ? "" : ": " + why));
  check(back.exportTransform.scale == model.exportTransform.scale &&
            back.exportTransform.offset == model.exportTransform.offset,
        "export transform identical");
  check(back.painted == (canvas != nullptr), "paint data present exactly when painted");
  std::unique_ptr<Canvas> loaded;
  if (canvas && back.painted) {
    check(sameMapping(model.map, back.map), "UVs, corners and charts identical");
    loaded = std::make_unique<Canvas>(back.mesh, back.map, back.imageWidth, back.imageHeight);
    const bool ok = paintToCanvas(back, *loaded, &err);
    check(ok && sameCanvas(*canvas, *loaded), "images and material slots identical" + (ok ? "" : ": " + err));
  }
  std::vector<uint8_t> again;
  writeBh(back.mesh, back.exportTransform, loaded ? &back.map : nullptr, loaded.get(), again);
  check(again == data, "a second save is byte-identical");
}

// A small symmetric mesh with a mask, a hidden triangle, a quad and an odd
// export transform.
ModelFile generatedModel() {
  ModelFile m;
  Mesh& mesh = m.mesh;
  const int n = 6;
  for (int y = 0; y <= n; ++y)
    for (int x = 0; x <= n; ++x) {
      const int v = mesh.addVertex({float(x) / n, float(y) / n, 0.1f * float((x * 7 + y * 3) % 5)});
      mesh.vertex(v).weight = float((x + y) % 4) / 3.0f;
      mesh.vertex(v).onSymmetryPlane = x == 0;
    }
  for (int y = 0; y < n; ++y)
    for (int x = 0; x < n; ++x) {
      const int a = y * (n + 1) + x, b = a + 1, c = a + n + 1, d = c + 1;
      mesh.addTriangle(a, b, d);
      mesh.addTriangle(d, c, a);
    }
  mesh.symmetric = true;
  mesh.triangle(5).fileFlag = true;  // as loading does: its vertices are hidden
  for (int v : mesh.triangle(5).v) mesh.vertex(v).hidden = true;
  std::vector<uint8_t> markers(mesh.triangleSlots(), 0);
  markers[0] = 1;
  markers[1] = 2;
  applyQuadMarkers(mesh, markers);
  mesh.updateGeometry();
  m.exportTransform = {2.5f, {0.25f, -1.0f, 3.0f}};
  return m;
}

// Robustness on a saved file: damage, cut-offs, unknown chunks, versions.
void testRobustness(const std::vector<uint8_t>& good) {
  std::printf("robustness\n");
  ModelFile out;
  std::string err;
  check(!isBhFile({'S', 'C', '1', 'F'}) && isBhFile(good), "header recognized");

  // Each check reads first and then builds its message from the error.
  auto refused = [&](const std::vector<uint8_t>& data, const char* expected) {
    err.clear();
    return !readBh(data, out, &err) && err.find(expected) != std::string::npos;
  };
  std::vector<uint8_t> bad = good;
  bad[bad.size() / 2] ^= 0x40;
  bool ok = refused(bad, "damaged");
  check(ok, "a flipped byte is detected (" + err + ")");

  bool allRefused = true;
  for (size_t cut : {size_t(10), size_t(30), good.size() / 2, good.size() - 1})
    if (readBh(std::vector<uint8_t>(good.begin(), good.begin() + std::ptrdiff_t(cut)), out, &err)) allRefused = false;
  check(allRefused, "cut off files are refused");

  // An unknown chunk before the end chunk (the last 16 bytes) is skipped.
  std::vector<uint8_t> extra(good.begin(), good.end() - 16);
  {
    Writer w(extra);
    const std::vector<uint8_t> payload = {1, 2, 3, 4, 5};
    w.raw("ZZZZ", 4);
    w.u32(7);
    w.u32(uint32_t(payload.size()));
    w.raw(payload.data(), payload.size());
    w.u32(crc32(payload.data(), payload.size()));
  }
  extra.insert(extra.end(), good.end() - 16, good.end());
  ModelFile plain, withExtra;
  check(readBh(good, plain, &err) && readBh(extra, withExtra, &err) && sameMesh(plain.mesh, withExtra.mesh),
        "unknown chunks are skipped");

  std::vector<uint8_t> newer = good;
  newer[8] = 2;  // format version
  ok = refused(newer, "newer");
  check(ok, "a newer format is refused (" + err + ")");
  newer = good;
  newer[16] = 2;  // MESH chunk version (tag at 12, version at 16)
  ok = refused(newer, "newer");
  check(ok, "a newer mesh chunk is refused (" + err + ")");
}

void testFile(const std::string& path) {
  std::printf("%s\n", path.c_str());
  std::vector<uint8_t> data;
  ModelFile model;
  std::string err;
  if (!readBinaryFile(path, data) || !readModel(data, model, &err)) {
    check(false, "load: " + err);
    return;
  }
  std::printf("  %s, %d verts, %d tris%s\n", model.imported ? "imported .sc1" : ".bh", model.mesh.numVertices(),
              model.mesh.numTriangles(), model.painted ? ", painted" : "");
  if (!model.painted) return roundTrip(model, nullptr);
  Canvas canvas(model.mesh, model.map, model.imageWidth, model.imageHeight);
  const bool ok = paintToCanvas(model, canvas, &err);
  check(ok, "stored paint data loads" + (ok ? "" : ": " + err));
  if (ok) roundTrip(model, &canvas);
}

}  // namespace

int main(int argc, char** argv) {
  std::printf("generated model\n");
  const ModelFile generated = generatedModel();
  roundTrip(generated, nullptr);
  {
    TextureMapping map = buildAtlas(generated.mesh, {256});
    ModelFile painted = generatedModel();
    painted.map = map;
    Canvas canvas(painted.mesh, painted.map, 256, 256);
    canvas.material(0).matcap = "bildhauer:clay";
    const int slot = canvas.addLayer("bildhauer:gold");
    canvas.material(slot).additive = true;
    canvas.material(slot).hidden = true;
    std::printf("generated model, painted\n");
    roundTrip(painted, &canvas);
  }
  std::vector<uint8_t> good;
  writeBh(generated.mesh, generated.exportTransform, nullptr, nullptr, good);
  testRobustness(good);

  for (int i = 1; i < argc; ++i) testFile(argv[i]);
  std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
  return failures ? 1 : 0;
}
