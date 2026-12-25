// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// Write (PRINT_EXPORT_DESIGN.md §13): every ticked file of one export, from
// the one print solid, beside the file the save dialog named.

#include "print_draft.h"

#include "../gltf_export.h"
#include "../texture_io.h"

#include "io/wem/wem_import.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/obj/writer.h>
#include <whiteout/models/stl/writer.h>
#include <whiteout/models/threemf/writer.h>
#include <whiteout/models/wem/obj_converter.h>
#include <whiteout/models/wem/stl_converter.h>
#include <whiteout/models/wem/threemf_converter.h>
#include <whiteout/zip.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <string>

namespace whiteout::flakes::print {

namespace {

/// Where a 3MF keeps its pictures; the converter's `Texture2D` paths name it.
constexpr const char* kTextureFolder = "/3D/Textures/";
constexpr const char* kThumbnailPath = "/Metadata/thumbnail.png";

std::string LowerExtension(const std::filesystem::path& path) {
    std::string ext = io::PathToUtf8(path.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

bool WriteBytes(PrintDraft& draft, const std::filesystem::path& path, std::span<const u8> bytes) {
    if (!WriteFileCreatingDirs(path, bytes)) {
        draft.report.error = "could not write " + io::PathToUtf8(path);
        return false;
    }
    draft.report.written.push_back(path);
    return true;
}

/// How Deliver coloured the solid, as 3MF carries it.
wem::PrintColour ThreeMfColourOf(const PrintDraft& draft) {
    switch (draft.request.options.colour) {
    case PrintDelivery::Texture: return draft.atlas ? wem::PrintColour::Texture : wem::PrintColour::None;
    case PrintDelivery::VertexColours: return wem::PrintColour::VertexColours;
    case PrintDelivery::Filaments:
        return draft.filaments.empty() ? wem::PrintColour::None : wem::PrintColour::Filaments;
    default: return wem::PrintColour::None;
    }
}

/// Whether the solid's corners carry its print colour.
bool CornerColoured(const PrintDraft& draft) {
    const PrintDelivery colour = draft.request.options.colour;
    return colour == PrintDelivery::VertexColours || colour == PrintDelivery::Filaments;
}

bool WriteThreeMf(PrintDraft& draft, const std::filesystem::path& path) {
    wem::ThreeMfWriteOptions write;
    write.axes = wem::AxisPreset::ZUpMax;
    write.documentUnit = wem::LengthUnit::Centimetre;
    write.colour = ThreeMfColourOf(draft);
    if (write.colour == wem::PrintColour::Filaments) {
        write.filaments = draft.filaments;
        write.slicerPaint = draft.request.options.slicerPaint;
    }
    write.bakeChildModels = false;
    write.title = draft.solid->name;
    write.application = "WhiteoutFlakes";
    const wem::ThreeMfConverter converter;
    wem::Result<wem::ThreeMfExport> converted = converter.toThreeMf(*draft.solid, wem::ProfileId::Generic, write);
    draft.report.diagnostics.append(converted.diagnostics);
    if (!converted.ok()) {
        draft.report.error = "the 3MF conversion refused; see the diagnostics";
        return false;
    }
    wem::ThreeMfExport exported = converted.take();
    if (draft.atlas) {
        // Every face is in the picture, so an object's default base is read only
        // by a slicer that drops textures: let it show the model's mean colour.
        ::whiteout::models::threemf::ModelPart& part = exported.package.model;
        for (const ::whiteout::models::threemf::Object& object : part.objects)
            for (::whiteout::models::threemf::BaseMaterials& group : part.baseMaterials)
                if (group.id == object.pid && object.pindex < group.bases.size())
                    group.bases[object.pindex].display = {draft.atlasMean[0], draft.atlasMean[1], draft.atlasMean[2], 255};
    }
    // The one picture the solid names is the atlas Deliver painted.
    for (const wem::InterchangeImage& image : exported.images) {
        if (!draft.atlas || image.texture != 0)
            continue;
        EncodedTexture png = EncodePng(*draft.atlas, NormalPacking::None);
        if (png.bytes.empty()) {
            draft.report.error = "the colour picture could not be encoded: " + png.problem;
            return false;
        }
        exported.package.attachments.push_back({std::string(kTextureFolder) + image.name, "image/png",
                                                std::move(png.bytes)});
    }
    if (draft.thumbnail) {
        EncodedTexture png = EncodePng(*draft.thumbnail, NormalPacking::None);
        if (png)
            exported.package.thumbnail = ::whiteout::models::threemf::Attachment{kThumbnailPath, "image/png",
                                                                                 std::move(png.bytes)};
    }
    const std::vector<u8> bytes = ::whiteout::models::threemf::Writer::ToBytes(exported.package);
    return WriteBytes(draft, path, bytes);
}

bool WriteStl(PrintDraft& draft, const std::filesystem::path& path) {
    wem::StlWriteOptions write;
    write.axes = wem::AxisPreset::ZUpMax;
    write.documentUnit = wem::LengthUnit::Centimetre;
    write.bakeChildModels = false;
    const wem::StlConverter converter;
    wem::Result<::whiteout::models::stl::Asset> converted = converter.toStl(*draft.solid, wem::ProfileId::Generic, write);
    draft.report.diagnostics.append(converted.diagnostics);
    if (!converted.ok()) {
        draft.report.error = "the STL conversion refused; see the diagnostics";
        return false;
    }
    const std::vector<u8> bytes = ::whiteout::models::stl::Writer::ToBinary(*converted.value);
    return WriteBytes(draft, path, bytes);
}

/// The solid with its numbers @p factor times what they were: metres for a
/// GLB, millimetres for an OBJ, from the solid's centimetres.
wem::Document Rescaled(const wem::Document& solid, f32 factor) {
    wem::Document scaled = solid;
    for (wem::Model& model : scaled.models) {
        for (wem::Mesh& mesh : model.meshes) {
            for (Vector3f& p : mesh.attributes.edit<Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex))
                p = p * factor;
            mesh.recomputeBounds();
        }
        if (!model.meshes.empty())
            model.bounds = model.meshes.front().bounds;
    }
    if (!scaled.models.empty())
        scaled.bounds = scaled.models.front().bounds;
    return scaled;
}

bool WriteGlb(PrintDraft& draft, const std::filesystem::path& path) {
    constexpr f32 kMetresPerCentimetre = 0.01f;
    std::map<u32, const ::whiteout::textures::Texture*> pixels;
    if (draft.atlas)
        pixels.emplace(0u, &*draft.atlas);
    const std::string problem = WriteMadeDocumentAsGlb(Rescaled(*draft.solid, kMetresPerCentimetre),
                                                       wem::ProfileId::Generic, pixels, path, draft.report.diagnostics);
    if (!problem.empty()) {
        draft.report.error = problem;
        return false;
    }
    draft.report.written.push_back(path);
    return true;
}

/// `name.obj`, `name.mtl` and the picture in one ZIP, in millimetres and
/// 3MF's frame: how the print services that take a coloured OBJ ask for it.
bool WriteZippedObj(PrintDraft& draft, const std::filesystem::path& path, const std::string& stem) {
    constexpr f32 kMillimetresPerCentimetre = 10.0f;
    wem::ObjWriteOptions write;
    write.axes = wem::AxisPreset::ZUpMax;
    write.pbrExtension = false;
    write.vertexColors = CornerColoured(draft);
    write.bakeChildModels = false;
    write.materialLibrary = stem + ".mtl";
    const wem::ObjConverter converter;
    const wem::Document scaled = Rescaled(*draft.solid, kMillimetresPerCentimetre);
    wem::Result<wem::ObjExport> converted = converter.toObj(scaled, wem::ProfileId::Generic, write);
    draft.report.diagnostics.append(converted.diagnostics);
    if (!converted.ok()) {
        draft.report.error = "the OBJ conversion refused; see the diagnostics";
        return false;
    }
    const wem::ObjExport exported = converted.take();
    const std::string header = "Exported by WhiteoutFlakes for printing, in millimetres, +Z up";
    ::whiteout::zip::Writer zip;
    zip.add(stem + ".obj", ::whiteout::models::obj::Writer::ToText(exported.asset, header));
    zip.add(write.materialLibrary, ::whiteout::models::obj::Writer::MaterialsToText(exported.materials, header));
    for (const wem::InterchangeImage& image : exported.images) {
        if (!draft.atlas || image.texture != 0)
            continue;
        const EncodedTexture png = EncodePng(*draft.atlas, NormalPacking::None);
        if (!png) {
            draft.report.error = "the colour picture could not be encoded: " + png.problem;
            return false;
        }
        zip.add(image.name, png.bytes, ::whiteout::zip::Method::Stored);
    }
    const std::vector<u8> bytes = zip.finish();
    if (bytes.empty()) {
        draft.report.error = "the zipped OBJ is too large for a plain ZIP";
        return false;
    }
    return WriteBytes(draft, path, bytes);
}

template <typename T>
void Append(std::vector<u8>& out, const T& value) {
    const u8* bytes = reinterpret_cast<const u8*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
}

/// Binary little-endian PLY in millimetres and 3MF's frame (§13): a position
/// and, when the solid's corners carry colour, the mean of its corners'
/// colours a vertex; three indices a face.
bool WritePly(PrintDraft& draft, const std::filesystem::path& path) {
    namespace geom = wem::geom;
    constexpr f32 kMillimetresPerCentimetre = 10.0f;
    const wem::Mesh& mesh = draft.solid->models.front().meshes.front();
    if (!mesh.hasConnectivity()) {
        draft.report.error = "the PLY could not be written: the solid has no faces";
        return false;
    }
    const geom::Topology& topology = mesh.topology();
    const std::span<const Vector3f> positions =
        mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const std::span<const std::array<u8, 4>> corners =
        CornerColoured(draft) ? mesh.attributes.get<const std::array<u8, 4>>(geom::names::color(0), geom::Domain::Halfedge)
                              : std::span<const std::array<u8, 4>>{};
    const wem::AxisBasis frame = wem::AxisBasis::FromPreset(wem::AxisPreset::ZUpMax);
    const bool mirrored = frame.determinant() < 0.0f;

    std::vector<std::array<u32, 3>> triangles;
    std::vector<std::array<u32, 4>> sums(corners.empty() ? 0 : positions.size(), {0, 0, 0, 0});
    std::vector<geom::HalfedgeId> face;
    for (u32 f = 0; f < topology.faceCount(); ++f) {
        if (topology.isDeleted(geom::FaceId(f)))
            continue;
        face.clear();
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f)))
            face.push_back(h);
        for (const geom::HalfedgeId h : face) {
            if (corners.empty())
                break;
            std::array<u32, 4>& sum = sums[topology.from(h).index()];
            for (u32 c = 0; c < 3; ++c)
                sum[c] += corners[h.index()][c];
            ++sum[3];
        }
        for (std::size_t k = 1; k + 1 < face.size(); ++k) {
            std::array<u32, 3> t{static_cast<u32>(topology.from(face[0]).index()),
                                 static_cast<u32>(topology.from(face[k]).index()),
                                 static_cast<u32>(topology.from(face[k + 1]).index())};
            if (mirrored)
                std::swap(t[1], t[2]);
            triangles.push_back(t);
        }
    }

    std::string header = "ply\nformat binary_little_endian 1.0\n"
                         "comment Exported by WhiteoutFlakes for printing, in millimetres, +Z up\n";
    header += "element vertex " + std::to_string(positions.size()) + "\n";
    header += "property float x\nproperty float y\nproperty float z\n";
    if (!corners.empty())
        header += "property uchar red\nproperty uchar green\nproperty uchar blue\n";
    header += "element face " + std::to_string(triangles.size()) + "\n";
    header += "property list uchar int vertex_indices\nend_header\n";

    std::vector<u8> bytes(header.begin(), header.end());
    bytes.reserve(bytes.size() + positions.size() * 15 + triangles.size() * 13);
    for (std::size_t v = 0; v < positions.size(); ++v) {
        const Vector3f p = frame.toFile(positions[v]) * kMillimetresPerCentimetre;
        Append(bytes, p.x);
        Append(bytes, p.y);
        Append(bytes, p.z);
        if (corners.empty())
            continue;
        const std::array<u32, 4>& sum = sums[v];
        for (u32 c = 0; c < 3; ++c)
            bytes.push_back(sum[3] == 0 ? u8{128} : static_cast<u8>((sum[c] + sum[3] / 2) / sum[3]));
    }
    for (const std::array<u32, 3>& t : triangles) {
        bytes.push_back(3);
        for (const u32 index : t)
            Append(bytes, static_cast<i32>(index));
    }
    if (corners.empty())
        draft.report.diagnostics.info(wem::DiagCode::Unspecified,
                                      "the PLY is uncoloured: it carries the vertex colours and filaments deliveries");
    return WriteBytes(draft, path, bytes);
}

} // namespace

bool WriteForPrint(PrintDraft& draft) {
    const std::filesystem::path& named = draft.request.subject.outPath;
    PrintFiles files = draft.request.options.files;
    // The file the save dialog named is always written.
    const std::string ext = LowerExtension(named);
    files.threeMf = files.threeMf || ext == ".3mf";
    files.stl = files.stl || ext == ".stl";
    files.glb = files.glb || ext == ".glb";
    files.obj = files.obj || ext == ".zip";
    files.ply = files.ply || ext == ".ply";
    std::filesystem::path stem = named;
    stem.replace_extension();
    if (ext == ".zip" && LowerExtension(stem) == ".obj")
        stem.replace_extension();
    const auto beside = [&](const char* extension) {
        std::filesystem::path path = stem;
        path += extension;
        return path;
    };
    io::ProgressOr(draft.request.subject.progress).Begin(io::ExportStage::Writing);
    if (files.threeMf && !WriteThreeMf(draft, beside(".3mf")))
        return false;
    if (files.stl && !WriteStl(draft, beside(".stl")))
        return false;
    if (files.glb && !WriteGlb(draft, beside(".glb")))
        return false;
    if (files.obj && !WriteZippedObj(draft, beside(".obj.zip"), io::PathToUtf8(stem.filename())))
        return false;
    if (files.ply && !WritePly(draft, beside(".ply")))
        return false;
    return true;
}

} // namespace whiteout::flakes::print
