#include "io/bh.h"

#include <array>
#include <cstring>
#include <map>

#include "io/binary.h"
#include "io/sc1.h"

namespace bh {

namespace {

constexpr char kMagic[8] = {'B', 'H', 'M', 'O', 'D', 'E', 'L', '\x1A'};
constexpr uint32_t kFormatVersion = 1;
constexpr int64_t kMaxImageTexels = int64_t(1) << 26;

// Chunk tags and the newest version of each that this build reads.
constexpr char kMesh[] = "MESH", kTransform[] = "XFRM", kPaint[] = "PANT", kEnd[] = "END ";
constexpr uint32_t kMeshVersion = 1, kTransformVersion = 1, kPaintVersion = 1;

bool fail(std::string* error, std::string msg) {
  if (error) *error = std::move(msg);
  return false;
}

// Opens a chunk; close() fills in its length and CRC.
class ChunkWriter {
 public:
  ChunkWriter(Writer& w, const char* tag, uint32_t version) : w_(w) {
    w_.raw(tag, 4);
    w_.u32(version);
    lengthAt_ = w_.size();
    w_.u32(0);
  }
  void close(std::vector<uint8_t>& out) {
    const size_t begin = lengthAt_ + 4;
    const size_t length = out.size() - begin;
    w_.patchU32(lengthAt_, uint32_t(length));
    w_.u32(crc32(out.data() + begin, length));
  }

 private:
  Writer& w_;
  size_t lengthAt_ = 0;
};

struct Chunk {
  uint32_t version = 0;
  size_t begin = 0, end = 0;  // payload
};

bool readMesh(const std::vector<uint8_t>& data, const Chunk& c, Mesh& mesh, std::string* error) {
  Reader r(data, c.begin, c.end);
  mesh = Mesh{};
  const uint8_t flags = r.u8();
  mesh.symmetric = (flags & 1) != 0;
  const bool quads = (flags & 2) != 0;
  const uint32_t numVerts = r.u32();
  if (!r.ok() || !r.has(size_t(numVerts) * 17)) return fail(error, "truncated vertices");
  for (uint32_t i = 0; i < numVerts; ++i) {
    const Vec3 pos = r.vec3();
    const float weight = r.f32();
    const uint8_t vf = r.u8();
    const int v = mesh.addVertex(pos);
    mesh.vertex(v).weight = weight;
    mesh.vertex(v).onSymmetryPlane = (vf & 1) != 0;
  }
  const uint32_t numTris = r.u32();
  if (!r.ok() || !r.has(size_t(numTris) * (quads ? 14 : 13))) return fail(error, "truncated triangles");
  std::vector<uint8_t> markers;
  if (quads) markers.reserve(numTris);
  for (uint32_t i = 0; i < numTris; ++i) {
    std::array<int, 3> v{};
    for (int& x : v) {
      const uint32_t k = r.u32();
      if (k >= numVerts) return fail(error, "triangle " + std::to_string(i) + " references vertex " + std::to_string(k));
      x = int(k);
    }
    const uint8_t tf = r.u8();
    if (quads) markers.push_back(r.u8());
    const int t = mesh.addTriangle(v[0], v[1], v[2]);
    if (t < 0) return fail(error, "triangle " + std::to_string(i) + " could not be added");
    if (tf & 1) {
      mesh.triangle(t).fileFlag = true;
      for (int x : v) mesh.vertex(x).hidden = true;
    }
  }
  if (!r.ok()) return fail(error, "truncated mesh");
  if (quads) applyQuadMarkers(mesh, markers);
  mesh.updateGeometry();
  mesh.storeReference();
  mesh.clearDirty();
  return true;
}

bool readPaint(const std::vector<uint8_t>& data, const Chunk& c, ModelFile& out, std::string* error) {
  Reader r(data, c.begin, c.end);
  const int numVerts = out.mesh.vertexSlots();
  const int numTris = out.mesh.triangleSlots();
  TextureMapping& map = out.map;
  map = TextureMapping{};
  map.size = r.i32();
  map.numCharts = r.i32();
  const uint32_t numFrames = r.u32();
  if (!r.ok() || map.numCharts < 0 || numFrames > uint32_t(map.numCharts) || !r.has(size_t(numFrames) * 60))
    return fail(error, "truncated charts");
  map.frames.resize(numFrames);
  for (ChartFrame& f : map.frames) {
    f.uvOrigin = r.vec3();
    f.center = r.vec3();
    for (Vec3& a : f.axes) a = r.vec3();
  }
  const uint32_t numTexverts = r.u32();
  if (!r.ok() || !r.has(size_t(numTexverts) * 12)) return fail(error, "truncated texverts");
  map.texverts.resize(numTexverts);
  for (TexVert& tv : map.texverts) {
    tv.u = r.f32();
    tv.v = r.f32();
    tv.vertex = r.i32();
    if (tv.vertex < 0 || tv.vertex >= numVerts) return fail(error, "texvert references a missing vertex");
  }
  if (!r.has(size_t(numTris) * 16)) return fail(error, "truncated triangle UVs");
  map.corners.assign(numTris, {-1, -1, -1});
  map.chart.assign(numTris, -1);
  for (int t = 0; t < numTris; ++t) {
    for (int& k : map.corners[t]) {
      k = r.i32();
      if (k < -1 || k >= int(numTexverts)) return fail(error, "triangle " + std::to_string(t) + " references texvert " + std::to_string(k));
    }
    map.chart[t] = r.i32();
    if (map.chart[t] < -1 || map.chart[t] >= map.numCharts) return fail(error, "triangle " + std::to_string(t) + " has a bad chart");
  }
  out.imageWidth = r.i32();
  out.imageHeight = r.i32();
  if (!r.ok() || out.imageWidth <= 0 || out.imageHeight <= 0 ||
      int64_t(out.imageWidth) * out.imageHeight > kMaxImageTexels)
    return fail(error, "bad image size");
  const size_t texels = size_t(out.imageWidth) * out.imageHeight;
  if (!r.rle(out.color, texels)) return fail(error, "truncated color image");
  if (!r.rle(out.bump, texels)) return fail(error, "truncated bump image");
  const uint32_t numLayers = r.u32();
  if (!r.ok() || numLayers > uint32_t(kMaxMaterials)) return fail(error, "bad material count");
  out.layers.resize(numLayers);
  for (PaintLayer& l : out.layers) {
    l.slot = r.i32();
    l.matcap = r.str();
    const uint8_t f = r.u8();
    l.colored = (f & 1) != 0;
    l.additive = (f & 2) != 0;
    l.hidden = (f & 4) != 0;
    if (!r.ok() || l.slot < 0 || l.slot >= kMaxMaterials) return fail(error, "bad material slot");
    l.width = out.imageWidth;
    l.height = out.imageHeight;
    if (!r.rle(l.mask, texels)) return fail(error, "truncated material mask");
  }
  if (!r.ok()) return fail(error, "truncated paint data");
  out.painted = true;
  return true;
}

}  // namespace

bool isBhFile(const std::vector<uint8_t>& data) {
  return data.size() >= sizeof kMagic && std::memcmp(data.data(), kMagic, sizeof kMagic) == 0;
}

bool readBh(const std::vector<uint8_t>& data, ModelFile& out, std::string* error) {
  out = ModelFile{};
  if (!isBhFile(data)) return fail(error, "not a bildhauer file");
  Reader r(data, sizeof kMagic);
  const uint32_t format = r.u32();
  if (!r.ok()) return fail(error, "truncated header");
  if (format > kFormatVersion)
    return fail(error, "made by a newer bildhauer (format " + std::to_string(format) + ")");

  // Collect the chunks first, so their order in the file does not matter.
  std::map<std::string, Chunk> chunks;
  bool ended = false;
  while (!ended) {
    if (!r.has(12)) return fail(error, "the file ends early (damaged or cut off)");
    char tag[4];
    for (char& ch : tag) ch = char(r.u8());
    Chunk c;
    c.version = r.u32();
    const uint32_t length = r.u32();
    c.begin = r.pos();
    if (!r.has(size_t(length) + 4)) return fail(error, "the file ends early (damaged or cut off)");
    c.end = c.begin + length;
    r.seek(c.end);
    const uint32_t crc = r.u32();
    const std::string name(tag, 4);
    if (crc != crc32(data.data() + c.begin, length)) return fail(error, "the file is damaged (chunk " + name + ")");
    if (name == kEnd) ended = true;
    else chunks.emplace(name, c);  // a repeated tag keeps the first
  }

  auto find = [&](const char* tag) -> const Chunk* {
    auto it = chunks.find(tag);
    return it == chunks.end() ? nullptr : &it->second;
  };
  // A known chunk in a version newer than this build reads: refuse the file
  // rather than misread it.
  auto tooNew = [&](const char* tag, const Chunk& c, uint32_t newest) {
    if (c.version <= newest) return false;
    fail(error, std::string("made by a newer bildhauer (") + tag + " version " + std::to_string(c.version) + ")");
    return true;
  };

  const Chunk* mesh = find(kMesh);
  if (!mesh) return fail(error, "the file has no mesh");
  if (tooNew(kMesh, *mesh, kMeshVersion) || !readMesh(data, *mesh, out.mesh, error)) return false;

  if (const Chunk* t = find(kTransform)) {
    if (tooNew(kTransform, *t, kTransformVersion)) return false;
    Reader tr(data, t->begin, t->end);
    out.exportTransform.scale = tr.f32();
    out.exportTransform.offset = tr.vec3();
    if (!tr.ok()) return fail(error, "truncated export transform");
  }
  if (const Chunk* p = find(kPaint)) {
    if (tooNew(kPaint, *p, kPaintVersion) || !readPaint(data, *p, out, error)) return false;
  }
  return true;
}

void writeBh(const Mesh& mesh, const ExportTransform& transform, const TextureMapping* map, const Canvas* canvas,
             std::vector<uint8_t>& out) {
  out.clear();
  Writer w(out);
  w.raw(kMagic, sizeof kMagic);
  w.u32(kFormatVersion);

  std::vector<int32_t> index(mesh.vertexSlots(), -1);
  int32_t numVerts = 0, numTris = 0;
  for (int v = 0; v < mesh.vertexSlots(); ++v)
    if (mesh.vertex(v).active) index[v] = numVerts++;
  for (int t = 0; t < mesh.triangleSlots(); ++t) numTris += mesh.triangle(t).active;
  const bool quads = !mesh.quadMarkers.empty();

  {
    ChunkWriter c(w, kMesh, kMeshVersion);
    w.u8(uint8_t((mesh.symmetric ? 1 : 0) | (quads ? 2 : 0)));
    w.u32(uint32_t(numVerts));
    for (int v = 0; v < mesh.vertexSlots(); ++v) {
      const Vertex& vx = mesh.vertex(v);
      if (!vx.active) continue;
      w.vec3(vx.pos);
      w.f32(vx.weight);
      w.u8(vx.onSymmetryPlane ? 1 : 0);
    }
    w.u32(uint32_t(numTris));
    for (int t = 0; t < mesh.triangleSlots(); ++t) {
      const Triangle& tri = mesh.triangle(t);
      if (!tri.active) continue;
      for (int v : tri.v) w.u32(uint32_t(index[v]));
      w.u8(tri.fileFlag ? 1 : 0);
      if (quads) w.u8(t < int(mesh.quadMarkers.size()) ? mesh.quadMarkers[t] : 0);
    }
    c.close(out);
  }
  {
    ChunkWriter c(w, kTransform, kTransformVersion);
    w.f32(transform.scale);
    w.vec3(transform.offset);
    c.close(out);
  }
  if (map && canvas) {
    ChunkWriter c(w, kPaint, kPaintVersion);
    w.i32(map->size);
    w.i32(map->numCharts);
    w.u32(uint32_t(map->frames.size()));
    for (const ChartFrame& f : map->frames) {
      w.vec3(f.uvOrigin);
      w.vec3(f.center);
      for (const Vec3& a : f.axes) w.vec3(a);
    }
    w.u32(uint32_t(map->texverts.size()));
    for (const TexVert& tv : map->texverts) {
      const bool ok = tv.vertex >= 0 && tv.vertex < mesh.vertexSlots() && index[tv.vertex] >= 0;
      w.f32(tv.u);
      w.f32(tv.v);
      w.i32(ok ? index[tv.vertex] : 0);
    }
    for (int t = 0; t < mesh.triangleSlots(); ++t) {
      if (!mesh.triangle(t).active) continue;
      const bool mapped = t < int(map->corners.size()) && t < int(map->chart.size());
      for (int k = 0; k < 3; ++k) w.i32(mapped ? map->corners[t][k] : -1);
      w.i32(mapped ? map->chart[t] : -1);
    }
    w.i32(canvas->width());
    w.i32(canvas->height());
    w.rle(std::vector<int32_t>(canvas->colorImage().begin(), canvas->colorImage().end()));
    w.rle(canvas->heights());
    std::vector<int> used;
    for (int s = 0; s < kMaxMaterials; ++s)
      if (canvas->material(s).used) used.push_back(s);
    w.u32(uint32_t(used.size()));
    const size_t texels = size_t(canvas->width()) * canvas->height();
    for (int s : used) {
      const Material& m = canvas->material(s);
      w.i32(s);
      w.str(m.matcap);
      w.u8(uint8_t((m.colored ? 1 : 0) | (m.additive ? 2 : 0) | (m.hidden ? 4 : 0)));
      std::vector<uint8_t> mask = m.mask;
      mask.resize(texels, 0);
      w.rle(mask);
    }
    c.close(out);
  }
  ChunkWriter end(w, kEnd, 1);
  end.close(out);
}

bool readModel(const std::vector<uint8_t>& data, ModelFile& out, std::string* error) {
  if (isBhFile(data)) return readBh(data, out, error);
  Sc1File file;
  std::string err;
  if (!readSc1(data, file, &err)) return fail(error, "neither a bildhauer nor a Sculptris file (" + err + ")");
  return importSc1(file, out, error);
}

bool paintToCanvas(const ModelFile& file, Canvas& canvas, std::string* error) {
  if (file.imageWidth != canvas.width() || file.imageHeight != canvas.height())
    return fail(error, "image sizes do not match the canvas");
  if (!canvas.loadImages(file.color, file.bump, error)) return false;
  for (const PaintLayer& l : file.layers) {
    if (l.slot < 0 || l.slot >= kMaxMaterials) return fail(error, "bad material slot " + std::to_string(l.slot));
    Material m;
    m.used = true;
    m.matcap = l.matcap;
    m.colored = l.colored;
    m.additive = l.additive;
    m.hidden = l.hidden;
    m.mask = l.mask;
    canvas.setMaterial(l.slot, std::move(m), l.width, l.height);
  }
  return true;
}

void applyQuadMarkers(Mesh& mesh, const std::vector<uint8_t>& markers) {
  const size_t n = std::min(markers.size(), size_t(mesh.triangleSlots()));
  mesh.quadMarkers.assign(mesh.triangleSlots(), 0);
  for (size_t i = 0; i + 1 < n; ++i) {
    if (markers[i] != 1 || markers[i + 1] != 2) continue;
    const int diag = mesh.triangle(int(i)).e[2];
    const Edge& e = mesh.edge(diag);
    if (e.tri[0] != int(i + 1) && e.tri[1] != int(i + 1)) continue;
    mesh.edge(diag).quadDiagonal = true;
    mesh.quadMarkers[i] = 1;
    mesh.quadMarkers[i + 1] = 2;
  }
}

}  // namespace bh
