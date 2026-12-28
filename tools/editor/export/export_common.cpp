// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "export_common.h"

#include "io/mdx_model_adapter.h"
#include "io/wem/wem_export.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/physics/bake.h>

#include <exception>
#include <system_error>

namespace whiteout::flakes {

TextureExportCounters& TextureExportCounters::operator+=(const TextureExportCounters& other) {
    exported += other.exported;
    skipped += other.skipped;
    failed += other.failed;
    unused += other.unused;
    inWar3Mod += other.inWar3Mod;
    inGame += other.inGame;
    return *this;
}

io::ReplaceableScene ReplaceablesOf(const ExportSubject& subject) {
    const auto* source = dynamic_cast<const io::MdxModelAdapter*>(subject.source);
    if (source == nullptr || source->ModelPath().empty() || source->ModelPath() == subject.replaceables.modelPath)
        return subject.replaceables;
    return {.modelPath = source->ModelPath(),
            .tileset = subject.replaceables.tileset,
            .tier = subject.replaceables.tier};
}

std::optional<::whiteout::models::wem::KeyReduceOptions> ExportKeyReduction(std::optional<f32> percent) {
    if (!percent || !(*percent > 0.0f))
        return std::nullopt;
    ::whiteout::models::wem::KeyReduceOptions options;
    options.heightShare = *percent * 0.01f;
    return options;
}

std::string WriteModelFile(const std::filesystem::path& path,
                           const std::function<void(const std::string& utf8Path)>& write) {
    std::error_code dirError;
    std::filesystem::create_directories(path.parent_path(), dirError);
    try {
        write(io::PathToUtf8(path));
    } catch (const std::exception& e) {
        return std::string("could not write the model: ") + e.what();
    }
    if (!std::filesystem::exists(path)) {
        return "could not write the model to " + io::PathToUtf8(path);
    }
    return {};
}

namespace {

std::optional<::whiteout::models::wem::Document> ConvertHere(const ExportSubject& subject,
                                                             const io::WemExportOptions& options,
                                                             ConversionReport& report,
                                                             std::map<u32, ::whiteout::textures::Texture>* media) {
    // Copied: the export edits its document (bakes, derives) and the held one
    // is the edit buffer or the tab's.
    if (subject.document != nullptr) {
        report.formatId = "wem";
        return *subject.document;
    }
    io::WemExportOptions converting = options;
    if (!converting.m3Profile)
        converting.m3Profile = subject.m3Profile;
    io::WemExportResult exported = io::ExportModelToWem(*subject.source, subject.provider, converting);
    report.diagnostics.append(exported.diagnostics);
    if (!exported.ok()) {
        report.error = exported.error;
        return std::nullopt;
    }
    report.formatId = exported.formatId;
    if (media != nullptr)
        *media = std::move(exported.media);
    // Moved, not copied: the result is ours, and a document is every mesh and
    // track the model has.
    return std::move(exported.document);
}

} // namespace

std::optional<::whiteout::models::wem::Document> ConvertThroughWem(
    const ExportSubject& subject, const io::WemExportOptions& options, ConversionReport& report,
    std::span<const ClipPick> clips, std::vector<std::shared_ptr<const ::whiteout::models::wem::BakeRun>>* runs,
    std::map<u32, ::whiteout::textures::Texture>* media) {
    io::ProgressOr(subject.progress).Begin(io::ExportStage::Converting);
    std::optional<::whiteout::models::wem::Document> document;
    // What is not kept need not be sampled.
    io::WemExportOptions picked = options;
    for (const ClipPick& pick : clips)
        if (!pick.keep)
            picked.leftOutClips.push_back(pick.clip);
    const auto convert = [&] { document = ConvertHere(subject, picked, report, media); };
    if (!subject.onHost) {
        convert();
    } else if (!subject.onHost(convert)) {
        report.error = "the export was cancelled";
        return std::nullopt;
    }
    if (document && !clips.empty())
        PickExportClips(*document, clips, runs, report.diagnostics);
    return document;
}

void PickExportClips(::whiteout::models::wem::Document& document, std::span<const ClipPick> clips,
                     std::vector<std::shared_ptr<const ::whiteout::models::wem::BakeRun>>* runs,
                     ::whiteout::models::wem::Diagnostics& diagnostics) {
    namespace wem = ::whiteout::models::wem;
    std::vector<bool> keep(document.clips.size(), true);
    for (const ClipPick& pick : clips) {
        if (pick.clip >= document.clips.size() || wem::IsGlobalLoop(document.clips[pick.clip]))
            continue;
        keep[pick.clip] = pick.keep;
        if (pick.keep && !pick.name.empty())
            document.clips[pick.clip].native.setText(io::kExportClipName, pick.name);
    }
    // Each clip's index once the ones left out are gone; theirs is none.
    std::vector<u32> moved(document.clips.size(), wem::kInvalidIndex);
    u32 kept = 0;
    for (u32 c = 0; c < moved.size(); ++c)
        if (keep[c])
            moved[c] = kept++;
    const usize dropped = moved.size() - kept;
    if (dropped == 0)
        return;
    const auto gone = [&](u32 clip) { return clip < moved.size() && moved[clip] == wem::kInvalidIndex; };
    const auto follow = [&](u32& clip) {
        if (clip < moved.size())
            clip = moved[clip];
    };
    for (wem::AnimSet& set : document.animSets) {
        std::erase_if(set.byTag, [&](const wem::AnimTag& row) { return gone(row.clip); });
        for (wem::AnimTag& row : set.byTag)
            follow(row.clip);
    }
    // A test pose on a clip left out falls back to rest.
    for (wem::Model& model : document.models)
        for (wem::TestPose& pose : model.testPoses) {
            if (gone(pose.clip))
                pose.timeMs = 0.0f;
            follow(pose.clip);
        }
    std::vector<wem::Clip> left;
    left.reserve(kept);
    for (u32 c = 0; c < moved.size(); ++c)
        if (keep[c])
            left.push_back(std::move(document.clips[c]));
    document.clips = std::move(left);
    if (runs != nullptr) {
        std::vector<std::shared_ptr<const wem::BakeRun>> following;
        for (const std::shared_ptr<const wem::BakeRun>& run : *runs) {
            if (run == nullptr || run->clip >= moved.size() || gone(run->clip))
                continue;
            if (moved[run->clip] == run->clip) {
                following.push_back(run);
                continue;
            }
            auto renumbered = std::make_shared<wem::BakeRun>(*run);
            follow(renumbered->clip);
            for (wem::BakeRun::Piece& piece : renumbered->pieces)
                follow(piece.clip);
            following.push_back(std::move(renumbered));
        }
        *runs = std::move(following);
    }
    diagnostics.info(wem::DiagCode::Unspecified,
                     std::to_string(dropped) + " clip(s) left out by the export's Animations tab",
                     wem::ElementRef(wem::ElementKind::Document, 0));
}

} // namespace whiteout::flakes
