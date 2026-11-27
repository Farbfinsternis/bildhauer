# The .bh model file

bildhauer saves its models as `.bh` files. Sculptris `.sc1` files can still be
opened: they are imported (`src/io/sc1.*`, re/docs/sc1-format.md) and saved
as `.bh`, never written back as `.sc1`. Reading and writing live in
`src/io/bh.*`; `tests/bh_test.cpp` checks the round trip and the error cases.

All numbers are little-endian. `u8`, `u32`, `i32` and `f32` are 1-byte
unsigned, 4-byte unsigned, 4-byte signed and IEEE 754 single precision;
`vec3` is three `f32` (x, y, z); `str` is a `u32` byte count followed by that
many UTF-8 bytes.

## Layout

```
header   8 bytes  "BHMODEL" 0x1A
         u32      format version (1)
chunk*            any number of chunks, in any order
end chunk         tag "END ", version 1, length 0
```

Every chunk:

```
tag      4 bytes  ASCII, e.g. "MESH"
version  u32      version of this chunk's layout
length   u32      payload bytes
payload  length bytes
crc      u32      CRC-32 (as zlib/PNG) of the payload
```

Rules for readers:

- A file with a newer **format version** is refused ("made by a newer
  bildhauer").
- A **known chunk** in a newer version than the reader knows is refused, so
  it is never misread.
- **Unknown chunks** are skipped. New kinds of data get a chunk of their own,
  and older versions of bildhauer still open the file.
- A wrong CRC, or a file that ends before the end chunk, is refused as
  damaged or cut off.
- If a tag appears twice, the first one counts.

Writers put the chunks in the order below. Saving the same model twice gives
the same bytes. Saving writes `<file>.tmp` first and then puts it in place,
so a failed save leaves the previous file intact.

## MESH (version 1, required)

The stored mesh: with symmetry on only the +x half, as bildhauer keeps it in
memory (re/docs/symmetry.md). Active vertices and triangles are written in
slot order. Loading gives the same order, so a vertex's index in the file
equals its slot.

```
u8   flags          bit 0: symmetric; bit 1: quads follow the triangles
u32  vertex count
per vertex:
  vec3 position
  f32  mask weight   1 = editable, 0 = masked
  u8   flags         bit 0: on the symmetry plane
u32  triangle count
per triangle:
  u32  v0, v1, v2    vertex indices; the order gives the orientation
  u8   flags         bit 0: hidden (Sculptris' triangle flag; its vertices are hidden)
  u8   quad marker   only if flags bit 1: 0 triangle, 1 first, 2 second triangle of a quad
```

A quad is a triangle marked 1 followed by one marked 2: T1 = (v0, v1, v2),
T2 = (v2, q, v0). Their shared diagonal is T1's edge v2–v0. A pair that does
not share that edge stays two triangles.

## XFRM (version 1)

The OBJ export transform (re/docs/obj.md 2): `p' = scale * p + offset`.

```
f32  scale
vec3 offset
```

Missing: scale 1, offset 0.

## PANT (version 1, only for models in paint mode)

UVs, the paint images and the material slots. A file with this chunk opens
in paint mode.

```
i32  texture size              width and height of the UV square in texels
i32  chart count
u32  frame count               ≤ chart count
per frame:  vec3 uvOrigin, vec3 center, vec3 axes[3]
u32  texvert count
per texvert: f32 u, f32 v, i32 vertex index
per triangle (MESH order):
  i32  texvert per corner (3)  -1 = none
  i32  chart                   -1 = none
i32  image width
i32  image height
RLE  color layer               i32 per texel, 0xAABBGGRR
RLE  bump layer                i32 per texel, heights (flat = 1 << 28)
u32  material count            ≤ 16
per material:
  i32  slot                    0 = base material, 1..15 layers
  str  matcap                  built-in name ("bildhauer:clay") or an image path
  u8   flags                   bit 0 colored, bit 1 additive, bit 2 hidden
  RLE  mask                    u8 per texel, image width x height
```

RLE is Sculptris' run-length coding (re/docs/sc1-format.md "RLE"). Literal and
run segments alternate, starting with a literal, and each starts with a `u8`
count of at most 255. A literal holds that many elements; a run repeats the
last literal element that many times.

## Changes

| Format | Date | |
|---|---|---|
| 1 | 2026-11-27 | first version: MESH 1, XFRM 1, PANT 1 |
