// ============================================================================
// Where the reference planes are kept (edit/reference_planes.h): in the
// document, a change to them one undo step that asks for no rebuild; in its
// `.wem`, a picture named from the file's own folder or by its whole path; and
// what the settings file still holds from before that, read and never written.
//
// Device-free: a new document, and files in a folder of the test's own.
// ============================================================================

#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/model_create.h"
#include "edit/reference_edit.h"
#include "edit/reference_planes.h"
#include "ini_file.h"
#include "io/wem/reference_paths.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

wem::Document Model() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    spec.name = "references";
    return edit::NewModelDocument(spec);
}

/// A folder of its own, gone with the test.
struct Folder {
    fs::path path = fs::temp_directory_path() / "wdx_reference_save_test";
    Folder() {
        fs::remove_all(path);
        fs::create_directories(path / "models");
        fs::create_directories(path / "other" / "deep");
    }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

edit::ReferencePlane Plane(const fs::path& image, bool relative) {
    edit::ReferencePlane plane = edit::DefaultPlane(edit::ReferenceView::Left);
    plane.image = io::PathToUtf8(image);
    plane.relative = relative;
    return plane;
}

/// The first plane's picture as the bytes of @p file name it.
std::string Written(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    wem::Parser parser;
    const std::optional<wem::Document> document = parser.parse(bytes);
    REQUIRE(document);
    REQUIRE_FALSE(document->references.planes.empty());
    return document->references.planes[0].image;
}

/// A front plane as a settings file from before held it.
ini::IniMap OldFile() {
    ini::IniMap file;
    file.Set("ReferencePlanes.Count", "2");
    file.Set("ReferencePlanes.Object", "152.4324,117.0142,60.0000");
    file.Set("ReferencePlanes.ObjectKeep", "2");
    file.Set("ReferencePlanes.ObjectProportional", "0");
    file.Set("ReferencePlanes.0.Image", "E:\\Sheets\\ship sheet.png");
    file.Set("ReferencePlanes.0.View", "Top");
    file.Set("ReferencePlanes.0.Shown", "0");
    file.Set("ReferencePlanes.0.Region", "12.0000,34.0000,560.0000,480.0000");
    file.Set("ReferencePlanes.0.Size", "123.5000,105.7500");
    file.Set("ReferencePlanes.0.KeepAspect", "0");
    file.Set("ReferencePlanes.0.Turns", "2");
    file.Set("ReferencePlanes.0.Mirror", "1");
    file.Set("ReferencePlanes.0.Anchor", "2");
    file.Set("ReferencePlanes.0.Offset", "-7.0000,3.2500");
    file.Set("ReferencePlanes.0.Distance", "40.0000");
    file.Set("ReferencePlanes.0.Opacity", "0.3500");
    file.Set("ReferencePlanes.0.Draw", "Over");
    file.Set("ReferencePlanes.0.Grid", "1");
    file.Set("ReferencePlanes.0.GridStep", "2.5000");
    file.Set("ReferencePlanes.0.GridMajor", "4");
    file.Set("ReferencePlanes.0.GridColor", "0.2500,0.5500,0.8500,0.6000");
    file.Set("ReferencePlanes.0.Box", "20.0000,30.0000,400.0000,250.0000");
    file.Set("ReferencePlanes.0.FitBox", "1");
    // The second's own section taken out of the file.
    return file;
}

} // namespace

TEST_CASE("a change to the planes is one undo step and asks for no rebuild", "[references]") {
    edit::EditSession session(Model(), wem::ProfileId::Wc3Classic);
    REQUIRE_FALSE(session.Unsaved());
    CHECK_FALSE(session.Commit(edit::ReferenceEdit{session.Document().references, session.Document().references}));
    CHECK_FALSE(session.Unsaved());

    edit::ReferenceEdit edit;
    edit.before = session.Document().references;
    session.Document().references.stated = true;
    session.Document().references.planes.push_back(Plane("sheet.png", true));
    edit.after = session.Document().references;
    REQUIRE(session.Commit(edit));
    CHECK(session.Unsaved());
    CHECK_FALSE(session.Stale());

    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document().references, edit.before));
    CHECK_FALSE(session.Unsaved());
    CHECK_FALSE(session.Stale());
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document().references, edit.after));
    CHECK(edit::Summarize(edit::EditStep{edit}, session.Document(), 0).kind == std::string("reference planes"));
}

TEST_CASE("a relative picture is named from the .wem's folder and comes back whole", "[references]") {
    const Folder folder;
    const fs::path sheet = folder.path / "models" / "sheets" / io::FsPathFromUtf8("caf\xC3\xA9 sheet.png");
    wem::Document document = Model();
    document.references.stated = true;
    document.references.planes = {Plane(sheet, true)};

    const fs::path beside = folder.path / "models" / "ship.wem";
    REQUIRE(io::WriteWemDocument(document, beside));
    CHECK(Written(beside) == "sheets/caf\xC3\xA9 sheet.png");
    // The document written keeps its whole path: only the file's is short.
    CHECK(document.references.planes[0].image == io::PathToUtf8(sheet));

    const auto read = io::ParseWemFile(beside);
    REQUIRE(read);
    REQUIRE(read->document.references.planes.size() == 1);
    CHECK(read->document.references.stated);
    CHECK(read->document.references.planes[0].relative);
    CHECK(io::FsPathFromUtf8(read->document.references.planes[0].image) == sheet);

    // Saved into another folder, it is named from there.
    const fs::path away = folder.path / "other" / "deep" / "ship.wem";
    REQUIRE(io::WriteWemDocument(read->document, away));
    CHECK(Written(away) == "../../models/sheets/caf\xC3\xA9 sheet.png");
    const auto again = io::ParseWemFile(away);
    REQUIRE(again);
    CHECK(io::FsPathFromUtf8(again->document.references.planes[0].image) == sheet);

    // The folder moved with the model and the sheet in it.
    fs::rename(folder.path / "models", folder.path / "moved");
    const auto moved = io::ParseWemFile(folder.path / "moved" / "ship.wem");
    REQUIRE(moved);
    CHECK(io::FsPathFromUtf8(moved->document.references.planes[0].image) ==
          folder.path / "moved" / "sheets" / io::FsPathFromUtf8("caf\xC3\xA9 sheet.png"));
}

TEST_CASE("an absolute picture keeps its whole path", "[references]") {
    const Folder folder;
    const fs::path sheet = folder.path / "models" / "sheet.png";
    wem::Document document = Model();
    document.references.stated = true;
    document.references.planes = {Plane(sheet, false)};
    const fs::path file = folder.path / "models" / "ship.wem";
    REQUIRE(io::WriteWemDocument(document, file));
    CHECK(Written(file) == io::PathToUtf8(sheet));
    const auto read = io::ParseWemFile(file);
    REQUIRE(read);
    CHECK_FALSE(read->document.references.planes[0].relative);
    CHECK(read->document.references.planes[0].image == io::PathToUtf8(sheet));
}

TEST_CASE("a path that leads nowhere from the folder stays as it is", "[references]") {
    edit::ReferencePlane plane = Plane("", true);
#if defined(_WIN32)
    plane.image = "E:\\Sheets\\sheet.png";
    CHECK(io::SavedReferenceImage(plane, "D:\\Models") == "E:\\Sheets\\sheet.png");
    // The drive's letter is one letter, whatever its case.
    CHECK(io::SavedReferenceImage(plane, "e:\\Models") == "../Sheets/sheet.png");
    const char* const elsewhere = "/home/me/sheet.png";
#else
    const char* const elsewhere = "E:\\Sheets\\sheet.png";
#endif
    // Another system's whole path: neither shortened nor taken for one from
    // the folder.
    plane.image = elsewhere;
    CHECK(io::SavedReferenceImage(plane, fs::temp_directory_path()) == elsewhere);
    edit::ReferenceSetup setup;
    setup.planes = {plane, Plane("", true)};
    io::ResolveReferenceImages(setup, fs::temp_directory_path());
    CHECK(setup.planes[0].image == elsewhere);
    CHECK(setup.planes[1].image.empty());
}

TEST_CASE("a damaged setup is brought back into range", "[references]") {
    edit::ReferenceSetup setup;
    setup.planes.resize(1);
    edit::ReferencePlane& plane = setup.planes[0];
    plane.view = static_cast<edit::ReferenceView>(200);
    plane.anchor = static_cast<edit::ReferenceAnchor>(99);
    plane.draw = static_cast<edit::ReferenceDraw>(7);
    plane.turns = 5;
    plane.width = std::numeric_limits<f32>::quiet_NaN();
    plane.height = -4.0f;
    plane.opacity = 9.0f;
    plane.gridStep = 0.0f;
    plane.up = std::numeric_limits<f32>::infinity();
    setup.object.size.x = 0.0f;
    setup.object.keep = 9;
    io::SanitizeReferences(setup);
    CHECK(plane.view < edit::ReferenceView::Count);
    CHECK(plane.anchor < edit::ReferenceAnchor::Count);
    CHECK(plane.draw < edit::ReferenceDraw::Count);
    CHECK(plane.turns == 1);
    CHECK(plane.width > 0.0f);
    CHECK(plane.height > 0.0f);
    CHECK(plane.opacity == 1.0f);
    CHECK(plane.gridStep > 0.0f);
    CHECK(plane.up == 0.0f);
    CHECK(setup.object.size.x > 0.0f);
    CHECK(setup.object.keep == 2);
}

TEST_CASE("the settings file's planes are read, marked and never written", "[references]") {
    ini::IniMap file = OldFile();
    const edit::ReferenceSetup old = edit::LoadOldReferencePlanes(file);
    CHECK(old.stated);
    REQUIRE(old.planes.size() == 1);
    const edit::ReferencePlane& plane = old.planes[0];
    CHECK(plane.image == "E:\\Sheets\\ship sheet.png");
    CHECK_FALSE(plane.relative);
    CHECK(plane.view == edit::ReferenceView::Top);
    CHECK_FALSE(plane.shown);
    CHECK(plane.cropX == 12.0f);
    CHECK(plane.cropY == 34.0f);
    CHECK(plane.cropW == 560.0f);
    CHECK(plane.cropH == 480.0f);
    CHECK(plane.width == 123.5f);
    CHECK(plane.height == 105.75f);
    CHECK_FALSE(plane.keepAspect);
    CHECK(plane.turns == 2);
    CHECK(plane.mirror);
    CHECK(plane.anchor == edit::ReferenceAnchor::TopRight);
    CHECK(plane.right == -7.0f);
    CHECK(plane.up == 3.25f);
    CHECK(plane.distance == 40.0f);
    CHECK(std::abs(plane.opacity - 0.35f) < 1.0e-4f);
    CHECK(plane.draw == edit::ReferenceDraw::Over);
    CHECK(plane.grid);
    CHECK(plane.gridStep == 2.5f);
    CHECK(plane.gridMajor == 4);
    CHECK(std::abs(plane.gridColor.x - 0.25f) < 1.0e-4f);
    CHECK(std::abs(plane.gridColor.w - 0.6f) < 1.0e-4f);
    CHECK(plane.boxX == 20.0f);
    CHECK(plane.boxH == 250.0f);
    CHECK(plane.fitBox);
    CHECK(std::abs(old.object.size.x - 152.4324f) < 1.0e-3f);
    CHECK(std::abs(old.object.size.z - 60.0f) < 1.0e-3f);
    CHECK_FALSE(old.object.proportional);
    CHECK(old.object.keep == 2);

    // Marked once, its planes left as they were.
    CHECK(edit::DeprecateOldReferencePlanes(file));
    CHECK(file.Get("ReferencePlanes.Deprecated"));
    CHECK_FALSE(edit::DeprecateOldReferencePlanes(file));
    CHECK(wem::SameReflected(edit::LoadOldReferencePlanes(file), old));

    // A file that never had a plane loses the empty section; one with no
    // section is left alone.
    ini::IniMap none;
    none.Set("ReferencePlanes.Count", "0");
    none.Set("ReferencePlanes.Object", "100.0000,100.0000,100.0000");
    none.Set("Display.Grid", "1");
    CHECK_FALSE(edit::LoadOldReferencePlanes(none).stated);
    CHECK(edit::DeprecateOldReferencePlanes(none));
    CHECK(none.values.size() == 1);
    CHECK_FALSE(edit::DeprecateOldReferencePlanes(none));
}
