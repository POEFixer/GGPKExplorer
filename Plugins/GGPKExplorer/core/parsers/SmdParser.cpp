#include "SmdParser.h"
#include "../BinaryReader.h"
#include <cmath>
#include <cstring>
#include <algorithm>

namespace GGPKExp { namespace Parsers {

namespace {

// Byte offsets of the fields the viewer reads inside a vertex; -1 = not in this format.
struct VertexLayout {
    int posOff   = -1;
    int normOff  = -1;
    int uv0Off   = -1;
    int boneIOff = -1;
    int boneWOff = -1;
    uint32_t stride = 0;
};

// Where each field stands in a vertex, from the format's bits. The order is that of the game's
// decoder, the names are the shader semantics it binds the bits to (sub_7FF7A4DD87C0 and
// sub_7FF7A4DD8A40 of version 0.4.0i). Bit 0x008 is the primary UV, not a color as notes on an
// older game have it.
VertexLayout DecodeVertexLayout(uint32_t format) {
    VertexLayout L;
    int off = 0;
    if (format & 0x200) { L.posOff   = off; off += 12; }   // POSITION0:     3 floats
    if (format & 0x010) { L.normOff  = off; off += 4;  }   // NORMAL0:       UBYTE4N
    if (format & 0x020) {                   off += 4;  }   // TANGENT0:      UBYTE4N
    if (format & 0x008) { L.uv0Off   = off; off += 4;  }   // TEXCOORD0:     2 halves, the primary UV
    if (format & 0x080) {                   off += 8;  }   // TEXCOORD1:     secondary UV / lightmap
    if (format & 0x100) {                   off += 8;  }   // TEXCOORD2
    if (format & 0x004) { L.boneIOff = off;                // BLENDINDICES0, BLENDWEIGHT0
                          L.boneWOff = off + 4; off += 8; }
    if (format & 0x001) {                   off += 4;  }   // COLOR3 (gates the bone data behind the vertices)
    if (format & 0x002) {                   off += 4;  }   // COLOR0
    if (format & 0x040) {                   off += 4;  }   // COLOR4
    L.stride = static_cast<uint32_t>(off);
    return L;
}

// Reads one vertex at `src`, which holds a whole one.
SmdVertex ReadVertex(const uint8_t* src, const VertexLayout& L) {
    SmdVertex v;
    if (L.posOff >= 0) {
        std::memcpy(&v.x, src + L.posOff,     4);
        std::memcpy(&v.y, src + L.posOff + 4, 4);
        std::memcpy(&v.z, src + L.posOff + 8, 4);
    }
    if (L.normOff >= 0) {
        v.nx = src[L.normOff + 0];
        v.ny = src[L.normOff + 1];
        v.nz = src[L.normOff + 2];
    }
    if (L.uv0Off >= 0) std::memcpy(v.uvRaw, src + L.uv0Off, 4);
    if (L.boneIOff >= 0) {
        std::memcpy(v.boneData,     src + L.boneIOff, 4);
        std::memcpy(v.boneData + 4, src + L.boneWOff, 4);
    }
    return v;
}

// The box around the vertices. Degenerate ones (FLT_MAX sentinels, NaN, Inf) are left out.
void ComputeBounds(SmdMesh& mesh) {
    constexpr float kMax = 1e6f;
    bool first = true;
    for (const SmdVertex& v : mesh.vertices) {
        // The comparisons are false for NaN.
        if (!(std::fabs(v.x) <= kMax && std::fabs(v.y) <= kMax && std::fabs(v.z) <= kMax)) continue;
        const float pos[3] = { v.x, v.y, v.z };
        for (int i = 0; i < 3; ++i) {
            if (first || pos[i] < mesh.bboxMin[i]) mesh.bboxMin[i] = pos[i];
            if (first || pos[i] > mesh.bboxMax[i]) mesh.bboxMax[i] = pos[i];
        }
        first = false;
    }
}

// Bytes of one triangle's three indices: 16 bits each while they can number every vertex.
constexpr size_t TriangleSize(uint32_t vertexCount) { return vertexCount > 0xFFFF ? 12 : 6; }

// The triangles of a mesh, read into indices[]. One that names a vertex the mesh does not
// have is left out: drawing it takes a wrong vertex or reads past the vertex buffer.
class Triangles {
public:
    // `src` holds `count` triangles.
    Triangles(const uint8_t* src, uint32_t count, uint32_t vertexCount, std::vector<uint32_t>& indices)
        : m_count(count) {
        const bool wide = TriangleSize(vertexCount) == 12;
        indices.reserve(count * size_t{3});
        for (uint32_t t = 0; t < count; ++t) {
            uint32_t tri[3];
            for (int i = 0; i < 3; ++i) {
                if (wide) {
                    std::memcpy(&tri[i], src, 4);
                    src += 4;
                } else {
                    uint16_t idx;
                    std::memcpy(&idx, src, 2);
                    src += 2;
                    tri[i] = idx;
                }
            }
            if (tri[0] < vertexCount && tri[1] < vertexCount && tri[2] < vertexCount)
                indices.insert(indices.end(), tri, tri + 3);
            else
                m_dropped.push_back(t);
        }
    }

    // The range of indices[] that holds the file's triangles [first, end). Both are the
    // file's word: cut to the triangles there are, so a range never leaves indices[].
    SmdSubmeshRange Range(uint64_t first, uint64_t end) const {
        SmdSubmeshRange r;
        r.indexOffset = IndexOf(first);
        const uint32_t indexEnd = IndexOf(end);
        r.indexCount = indexEnd > r.indexOffset ? indexEnd - r.indexOffset : 0;
        return r;
    }

private:
    uint32_t IndexOf(uint64_t triangle) const {
        const uint32_t t = static_cast<uint32_t>((std::min)(triangle, uint64_t{m_count}));
        const auto before = std::lower_bound(m_dropped.begin(), m_dropped.end(), t) - m_dropped.begin();
        return (t - static_cast<uint32_t>(before)) * 3;
    }

    uint32_t              m_count;
    std::vector<uint32_t> m_dropped;   // ascending
};

// Versions 1 and 2: header, submesh table, submesh names, indices, vertices.
Result<SmdMesh> ParseSmdV1V2(const uint8_t* data, size_t size, SmdMesh& result) {
    size_t headerSize = (result.version == 1) ? 40 : 44;
    if (size < headerSize)
        return Result<SmdMesh>::Fail("File too small for v" + std::to_string(result.version) + " header");

    BinaryReader reader(data, size);
    reader.Skip(1); // version already read

    result.triangleCount = reader.Read<uint32_t>();
    result.vertexCount = reader.Read<uint32_t>();
    reader.Skip(1); // influences per vertex: 4 in every file
    result.blendCount = reader.Read<uint16_t>();
    const uint32_t nameBytes = reader.Read<uint32_t>();
    // The rest of the header is the bounding box; the viewer's is made from the vertices.

    if (!reader.IsValid())
        return Result<SmdMesh>::Fail("Failed to read v" + std::to_string(result.version) + " header");

    if (result.vertexCount > 10000000 || result.triangleCount > 10000000)
        return Result<SmdMesh>::Fail("Unreasonable counts");

    // A rig of effects can ship a mesh that declares nothing at all (258 files): no error.
    if (result.vertexCount == 0)
        return Result<SmdMesh>::Ok(std::move(result));

    // Version 1 has one format (32 bytes), version 2 names its own.
    uint32_t format = 0x23C;
    if (result.version == 2 && headerSize >= 44) {
        uint32_t hdrFormat = 0;
        std::memcpy(&hdrFormat, data + 40, 4);
        format = hdrFormat | 0x238;
    }

    const VertexLayout layout = DecodeVertexLayout(format | 0x200);
    const size_t stride = layout.stride;
    result.detectedStride = layout.stride;

    size_t blendBytes = result.blendCount * size_t{8};
    size_t idxBytes = result.triangleCount * TriangleSize(result.vertexCount);
    size_t vtxBytes = result.vertexCount * stride;

    size_t blendStart = headerSize;
    size_t nameStart = blendStart + blendBytes;
    size_t idxStart = nameStart + nameBytes;
    size_t vtxStart = idxStart + idxBytes;

    // Every size above is the file's word. Nothing is reserved or read before all of them
    // fit in the file (the counts are bounded, so the sums cannot wrap).
    if (vtxStart + vtxBytes > size)
        return Result<SmdMesh>::Fail("Mesh data past the end of the file");

    // The submesh table: the length of the name in bytes and the first triangle. The names stand one
    // after another without separators.
    struct BlendEntry {
        uint32_t nameLenBytes;
        uint32_t firstTriIdx;
    };
    std::vector<BlendEntry> blendEntries;
    if (result.blendCount > 0) {
        blendEntries.reserve(result.blendCount);
        for (uint32_t i = 0; i < result.blendCount; ++i) {
            BlendEntry e{};
            std::memcpy(&e.nameLenBytes, data + blendStart + i * 8,     4);
            std::memcpy(&e.firstTriIdx,  data + blendStart + i * 8 + 4, 4);
            blendEntries.push_back(e);
        }
    }

    // The printable ASCII characters of a piece of UTF-16LE text.
    auto readUtf16Ascii = [&](size_t off, size_t bytes) -> std::string {
        std::string s;
        s.reserve(bytes / 2);
        size_t end = (std::min)(off + bytes, size);
        for (size_t i = off; i + 1 < end; i += 2) {
            uint16_t ch = 0;
            std::memcpy(&ch, data + i, 2);
            if (ch >= 0x20 && ch < 0x7f)
                s.push_back(static_cast<char>(ch));
        }
        return s;
    };

    {
        size_t cursor = nameStart;
        const size_t nameEnd = nameStart + nameBytes;
        result.submeshNames.reserve(blendEntries.size());
        for (const auto& e : blendEntries) {
            if (cursor >= nameEnd) break;
            size_t take = (std::min<size_t>)(e.nameLenBytes, nameEnd - cursor);
            result.submeshNames.push_back(readUtf16Ascii(cursor, take));
            cursor += take;
        }
    }

    const Triangles triangles(data + idxStart, result.triangleCount, result.vertexCount, result.indices);

    result.vertices.reserve(result.vertexCount);
    for (uint32_t i = 0; i < result.vertexCount; i++)
        result.vertices.push_back(ReadVertex(data + vtxStart + i * stride, layout));

    // The submeshes share the vertices; each is a slice of the indices.
    result.submeshRanges.reserve((std::max)(blendEntries.size(), size_t{1}));
    for (size_t i = 0; i < blendEntries.size(); ++i)
        result.submeshRanges.push_back(triangles.Range(
            blendEntries[i].firstTriIdx,
            i + 1 < blendEntries.size() ? blendEntries[i + 1].firstTriIdx : result.triangleCount));
    if (blendEntries.empty())   // no blend block: one submesh
        result.submeshRanges.push_back(triangles.Range(0, result.triangleCount));

    result.triangleCount = static_cast<uint32_t>(result.indices.size() / 3);
    return Result<SmdMesh>::Ok(std::move(result));
}

// Version 3 on, the DOLm format. Behind its header: a table with the triangle and vertex count of
// each level of detail, then the levels one after another, the most detailed first:
//   per submesh { uint32 first index, uint32 index count }, indices, vertices,
//   and data the viewer has no use for (per submesh with vertex colors, adjacency).
// Only the most detailed level is read: that is the model, the others are coarser copies.
Result<SmdMesh> ParseSmdDOLm(const uint8_t* data, size_t size, SmdMesh& result) {
    // The DOLm header starts at another place in each version.
    size_t dolmOffset = 0;
    bool dolmFound = false;
    size_t maxScan = (std::min)(size, static_cast<size_t>(512));
    for (size_t i = 0; i + 3 < maxScan; ++i) {
        if (data[i] == 'D' && data[i+1] == 'O' && data[i+2] == 'L' && data[i+3] == 'm') {
            dolmOffset = i;
            dolmFound = true;
            break;
        }
    }
    if (!dolmFound)
        return Result<SmdMesh>::Fail("DOLm magic not found in first 512 bytes");

    if (size < dolmOffset + 13)
        return Result<SmdMesh>::Fail("File too small for DOLm header");

    // DOLm header (13 bytes):
    // [0-3]  "DOLm" magic
    // [4-5]  uint16 dolm_version
    // [6]    uint8  level count
    // [7-8]  uint16 submesh count (the same in every level)
    // [9-12] uint32 vertex_format_bitmask
    std::memcpy(&result.dolmVersion, data + dolmOffset + 4, 2);
    result.levelCount = data[dolmOffset + 6];
    uint16_t submeshCount;
    std::memcpy(&submeshCount, data + dolmOffset + 7, 2);
    uint32_t vertexFormat;
    std::memcpy(&vertexFormat, data + dolmOffset + 9, 4);

    const VertexLayout layout = DecodeVertexLayout(vertexFormat | 0x200);
    const size_t stride = layout.stride;
    result.detectedStride = layout.stride;

    size_t cursor = dolmOffset + 13;
    const uint8_t* const levels = data + cursor;
    if (result.levelCount * size_t{8} > size - cursor)
        return Result<SmdMesh>::Fail("The table of detail levels is past the end of the file");
    cursor += result.levelCount * size_t{8};
    if (result.levelCount == 0)
        return Result<SmdMesh>::Ok(std::move(result));   // declares no geometry

    uint32_t triangleCount;
    std::memcpy(&triangleCount, levels, 4);
    std::memcpy(&result.vertexCount, levels + 4, 4);

    // In 64 bits: the counts are the file's word, nothing is reserved or read before all they ask
    // for fits in the file.
    const uint64_t indexBytes = uint64_t{triangleCount} * TriangleSize(result.vertexCount);
    const uint64_t needed = uint64_t{submeshCount} * 8 + indexBytes + uint64_t{result.vertexCount} * stride;
    if (needed > size - cursor)
        return Result<SmdMesh>::Fail("Mesh data past the end of the file");

    const uint8_t* const submeshes = data + cursor;
    const uint8_t* const indices   = submeshes + submeshCount * size_t{8};
    const uint8_t* const vertices  = indices + indexBytes;

    const Triangles triangles(indices, triangleCount, result.vertexCount, result.indices);
    result.triangleCount = static_cast<uint32_t>(result.indices.size() / 3);

    result.vertices.reserve(result.vertexCount);
    for (uint32_t i = 0; i < result.vertexCount; ++i)
        result.vertices.push_back(ReadVertex(vertices + i * stride, layout));

    result.submeshRanges.reserve((std::max)(submeshCount, uint16_t{1}));
    for (uint32_t s = 0; s < submeshCount; ++s) {
        uint32_t firstIndex, indexCount;
        std::memcpy(&firstIndex, submeshes + s * 8, 4);
        std::memcpy(&indexCount, submeshes + s * 8 + 4, 4);
        result.submeshRanges.push_back(
            triangles.Range(firstIndex / 3, (uint64_t{firstIndex} + indexCount) / 3));
    }
    if (submeshCount == 0)
        result.submeshRanges.push_back(triangles.Range(0, triangleCount));

    return Result<SmdMesh>::Ok(std::move(result));
}

} // anonymous namespace

Result<SmdMesh> ParseSmd(const uint8_t* data, size_t size) {
    if (!data || size < 40)
        return Result<SmdMesh>::Fail("File too small");

    SmdMesh result;
    result.version = data[0];

    if (result.version == 0)
        return Result<SmdMesh>::Fail("Unknown version: 0");
    auto parsed = result.version <= 2 ? ParseSmdV1V2(data, size, result) : ParseSmdDOLm(data, size, result);
    if (parsed) ComputeBounds(parsed.value);
    return parsed;
}

}} // namespace GGPKExp::Parsers
