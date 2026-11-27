#include "io/sc1.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>

#include "io/binary.h"

namespace bh {

namespace {

bool fail(std::string* error, std::string msg) {
  if (error) *error = std::move(msg);
  return false;
}

}  // namespace

bool readSc1(const std::vector<uint8_t>& data, Sc1File& out, std::string* error) {
  out = Sc1File{};
  Reader r(data);

  // Magic "SC1Fv00N". Without it, or for versions below 6, the file is read
  // from the start in the old layout.
  int version = 0;
  if (data.size() >= 8 && std::memcmp(data.data(), "SC1Fv", 5) == 0) {
    version = data[7] - '0';
    if (version > 8) return fail(error, "unsupported file version " + std::to_string(version));
    r.seek(version < 6 ? 0 : 8);
  }
  out.version = version;
  bool oldFormat = version < 6;

  int32_t numVerts = r.i32();
  int32_t numTris = r.i32();
  out.symmetry = r.u8() != 0;
  if (!r.ok() || numVerts < 0 || numTris < 0) return fail(error, "truncated header");
  size_t vertSize = oldFormat ? 17 : 14;
  size_t triSize = version >= 7 ? 13 : 12;
  if (r.remaining() < size_t(numVerts) * vertSize + size_t(numTris) * triSize)
    return fail(error, "file too short for its vertex/triangle counts");

  out.vertices.resize(numVerts);
  for (Sc1Vertex& v : out.vertices) {
    v.pos = r.vec3();
    // The old f32 field is not a usable mask weight (0 in the samples).
    v.weight = oldFormat ? (r.f32(), 1.0f) : r.u8() / 255.0f;
    v.flags = r.u8();
  }
  out.triangles.resize(numTris);
  for (Sc1Triangle& t : out.triangles) {
    for (int32_t& i : t.v) {
      i = r.i32();
      if (i < 0 || i >= numVerts) return fail(error, "triangle references vertex " + std::to_string(i));
    }
    if (version >= 7) t.flag = r.u8();
  }

  if (r.eof()) return true;  // old file without extensions
  out.hasExtension = true;
  out.extVersion = r.i32();
  if (out.extVersion >= 3) {
    out.extraA = r.f32();
    out.extraVec = r.vec3();
  }
  if (out.extVersion == 6) r.u8();
  if (out.extVersion >= 7) {
    out.hasPolyList = r.u8() != 0;
    if (out.hasPolyList) {
      int32_t count = r.i32();
      if (count < 0 || !r.has(size_t(count))) return fail(error, "truncated polygon list");
      out.polyList.resize(count);
      for (uint8_t& b : out.polyList) b = r.u8();
    }
  }
  out.hasTexturing = r.u8();
  if (!r.ok()) return fail(error, "truncated extension block");
  if (out.hasTexturing) out.texturing = r.rest();
  else if (!r.eof()) return fail(error, std::to_string(r.remaining()) + " trailing bytes");
  return true;
}

bool decodeTexturing(const Sc1File& f, Sc1Texturing& out, std::string* error) {
  out = Sc1Texturing{};
  if (!f.hasTexturing) return fail(error, "no texturing block");
  Reader r(f.texturing);
  const int ev = f.extVersion;
  // ReadBufferRLE: literal and run segments alternate, each led by a u8
  // count; a run repeats the last literal element.
  auto rle = [&](auto& dst, size_t count, bool wide) {
    dst.resize(count);
    size_t i = 0;
    int32_t last = 0;
    bool literal = true;
    while (i < count && r.ok() && !r.eof()) {
      int n = r.u8();
      for (int k = 0; k < n && i < count; ++k) {
        if (literal) last = wide ? r.i32() : r.u8();
        dst[i++] = static_cast<typename std::decay_t<decltype(dst)>::value_type>(last);
      }
      literal = !literal;
    }
    return i == count;
  };

  int32_t numPatches = r.i32();
  if (numPatches < 0 || !r.has(size_t(numPatches) * 60)) return fail(error, "truncated patches");
  out.patches.resize(numPatches);
  for (auto& p : out.patches) {
    p.uvOrigin = r.vec3();
    p.center = r.vec3();
    for (Vec3& a : p.axes) a = r.vec3();
  }
  int32_t numTexverts = r.i32();
  if (numTexverts < 0 || !r.has(size_t(numTexverts) * (ev >= 6 ? 16 : 28))) return fail(error, "truncated texverts");
  out.texverts.resize(numTexverts);
  for (auto& tv : out.texverts) {
    if (ev >= 6) {
      tv.u = r.f32();
      tv.v = r.f32();
      tv.packedNormal = r.i32();
    } else {
      Vec3 uvw = r.vec3();
      r.vec3();
      tv.u = uvw.x;
      tv.v = uvw.y;
    }
    tv.vertex = r.i32();
  }
  const size_t numTris = f.triangles.size();
  out.triTexverts.resize(numTris);
  out.triPatch.resize(numTris);
  for (size_t t = 0; t < numTris; ++t) {
    for (int32_t& i : out.triTexverts[t]) i = r.i32();
    if (ev >= 6) {
      uint8_t lo = r.u8(), hi = r.u8();
      out.triPatch[t] = lo | (hi << 8);
    } else {
      out.triPatch[t] = r.i32();
    }
  }
  for (Sc1Texturing::Image* im : {&out.color, &out.bump}) {
    im->w = r.i32();
    im->h = r.i32();
    if (!r.ok() || im->w < 0 || im->h < 0 || int64_t(im->w) * im->h > (1 << 26)) return fail(error, "bad image size");
    size_t n = size_t(im->w) * im->h;
    if (ev < 4) {
      im->pixels.resize(n);
      for (int32_t& px : im->pixels) px = r.i32();
    } else if (!rle(im->pixels, n, true)) {
      return fail(error, "truncated image");
    }
  }
  if (ev >= 8) {
    int32_t numMaterials = r.i32();
    if (numMaterials < 0 || numMaterials > 16) return fail(error, "bad material count");
    out.materials.resize(numMaterials);
    for (auto& m : out.materials) {
      m.slot = r.i32();
      for (char& c : m.name) c = char(r.u8());
      for (uint8_t& b : m.flags) b = r.u8();
      m.w = r.i32();
      m.h = r.i32();
      if (!r.ok() || m.w < 0 || m.h < 0 || int64_t(m.w) * m.h > (1 << 26)) return fail(error, "bad material mask size");
      if (!rle(m.mask, size_t(m.w) * m.h, false)) return fail(error, "truncated material mask");
    }
  }
  if (!r.ok()) return fail(error, "truncated texturing block");
  for (size_t t = 0; t < numTris; ++t)
    if (out.triPatch[t] < 0 || out.triPatch[t] >= numPatches)
      return fail(error, "triangle " + std::to_string(t) + " has no patch");
  for (size_t t = 0; t < numTris; ++t)
    for (int32_t i : out.triTexverts[t])
      if (i < 0 || i >= numTexverts) return fail(error, "triangle " + std::to_string(t) + " references texvert " + std::to_string(i));
  for (const auto& tv : out.texverts)
    if (tv.vertex < 0 || tv.vertex >= int32_t(f.vertices.size())) return fail(error, "texvert references a missing vertex");
  return true;
}

bool texturingToMapping(const Sc1Texturing& tex, const Mesh& mesh, TextureMapping& out, std::string* error) {
  out = TextureMapping{};
  const int nt = int(tex.triTexverts.size());
  if (nt > mesh.triangleSlots()) return fail(error, "texturing has more triangles than the mesh");
  out.size = tex.color.w;
  out.texverts.reserve(tex.texverts.size());
  for (const auto& tv : tex.texverts) out.texverts.push_back({tv.u, tv.v, tv.vertex});
  out.corners.assign(mesh.triangleSlots(), {-1, -1, -1});
  out.chart.assign(mesh.triangleSlots(), -1);
  for (int t = 0; t < nt; ++t) {
    if (!mesh.triangle(t).active) continue;
    for (int k = 0; k < 3; ++k) out.corners[t][k] = tex.triTexverts[t][k];
    out.chart[t] = tex.triPatch[t];
  }
  out.numCharts = int(tex.patches.size());
  for (const auto& p : tex.patches) out.frames.push_back({p.uvOrigin, p.center, p.axes});
  return true;
}

bool sc1ToMesh(const Sc1File& f, Mesh& mesh, std::string* error) {
  mesh = Mesh{};
  mesh.symmetric = f.symmetry;
  for (const Sc1Vertex& v : f.vertices) {
    int i = mesh.addVertex(v.pos);
    Vertex& mv = mesh.vertex(i);
    mv.weight = v.weight;
    mv.onSymmetryPlane = (v.flags & 1) != 0;
  }
  for (size_t i = 0; i < f.triangles.size(); ++i) {
    const Sc1Triangle& t = f.triangles[i];
    int ti = mesh.addTriangle(t.v[0], t.v[1], t.v[2]);
    if (ti < 0) return fail(error, "triangle " + std::to_string(i) + " could not be added");
    if (t.flag) {
      mesh.triangle(ti).fileFlag = true;
      for (int v : t.v) mesh.vertex(v).hidden = true;
    }
  }
  if (f.hasPolyList) applyQuadMarkers(mesh, f.polyList);
  mesh.updateGeometry();
  mesh.storeReference();
  mesh.clearDirty();
  return true;
}

bool importSc1(const Sc1File& f, ModelFile& out, std::string* error) {
  out = ModelFile{};
  out.imported = true;
  if (!sc1ToMesh(f, out.mesh, error)) return false;
  out.exportTransform = {f.extraA, f.extraVec};
  if (!f.hasTexturing) return true;
  Sc1Texturing tex;
  std::string err;
  if (!decodeTexturing(f, tex, &err) || !texturingToMapping(tex, out.mesh, out.map, &err)) {
    out.map = TextureMapping{};
    out.warning = "paint data not loaded: " + err;
    return true;
  }
  if (tex.color.w <= 0 || tex.color.h <= 0 || tex.bump.w != tex.color.w || tex.bump.h != tex.color.h) {
    out.map = TextureMapping{};
    out.warning = "paint data not loaded: image sizes do not match";
    return true;
  }
  out.painted = true;
  out.imageWidth = tex.color.w;
  out.imageHeight = tex.color.h;
  out.color = std::move(tex.color.pixels);
  out.bump = std::move(tex.bump.pixels);
  for (Sc1Texturing::Material& m : tex.materials) {
    PaintLayer l;
    l.slot = m.slot;
    l.matcap.assign(m.name.data(), strnlen(m.name.data(), m.name.size()));
    l.colored = m.flags[0] != 0;
    l.additive = m.flags[1] != 0;
    l.hidden = m.flags[2] != 0;
    l.width = m.w;  // the canvas resamples a mask of another size
    l.height = m.h;
    l.mask = std::move(m.mask);
    out.layers.push_back(std::move(l));
  }
  return true;
}

}  // namespace bh

