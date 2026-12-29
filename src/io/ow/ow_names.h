#pragma once

// Overwatch's listfile: names people give to its files.
//
// The game stores its files under ids and has no names for them. A listfile adds
// them, and anyone can write one or go on with another's: a text file with an id
// and a path on each line, as World of Warcraft's has.
//
//   0D000000000002B1;heroes/genji/default.model
//   0000000002B1.00C;heroes/genji/default.model
//   0D000000000002B1#95;broken
//   # a comment
//
// The id is a file's GUID as the Storage Explorer shows it, or its index and type
// as the community writes them. A comma does for the semicolon. The path is free:
// a name without a folder is fine, and so is one without an extension. The last
// line of an id counts. An id with a number behind it (`#`, in hex) is a part of a
// model, one of Model::partIds, and has a name instead of a path.

#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/guid.h>

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace whiteout::flakes::io {

class OwNames {
public:
    using Guid = models::ow::Guid;

    /// @brief The names in a listfile's text. A line that is not one is skipped.
    static OwNames Parse(std::string_view csv);

    /// @brief The path @p guid was given: `\` between its folders, with the
    ///        extension of its kind of file. Empty when it has none.
    std::string_view PathOf(Guid guid) const;
    /// @brief The file of such a path, in any case, with either separator and
    ///        with or without the extension; 0 when there is none.
    Guid GuidOf(std::string_view path) const;
    /// @brief What part @p part of the model @p guid was called; empty when it was not.
    std::string_view PartOf(Guid guid, u32 part) const;

    usize size() const {
        return paths_.size();
    }
    /// @brief Changes with the names.
    u64 Hash() const {
        return hash_;
    }

private:
    std::unordered_map<Guid, std::string> paths_;
    std::unordered_map<std::string, Guid> guids_; ///< By path, lower case, no extension.
    std::unordered_map<Guid, std::map<u32, std::string>> parts_;
    u64 hash_ = 0;
};

/// @brief The GUID an id of a listfile stands for: 16 hex digits with or without
///        `0x`, or `<index>.<type>`. 0 for anything else.
models::ow::Guid OwGuidOfId(std::string_view id);

/// @brief The line that names @p guid @p path in a listfile.
std::string OwListfileLine(models::ow::Guid guid, std::string_view path);
/// @brief What a listfile calls @p guid by, and part @p part of the model @p guid.
std::string OwFileId(models::ow::Guid guid);
std::string OwPartId(models::ow::Guid guid, u32 part);

/// @brief The install root above @p root when it is an Overwatch install, as
///        WowInstallRoot tells World of Warcraft's. Empty for any other.
std::string OwInstallRoot(const std::string& root);

/// @brief The listfile to read for the install at @p root: @p configured when a
///        host picked one, else `listfile.csv` or `overwatch-listfile.csv` in the
///        install, else `overwatch-listfile.csv` beside the program (where
///        `listfile.csv` is World of Warcraft's), else the one that comes with it,
///        `listfiles/overwatch.csv`. Empty for none.
std::string ResolveOwListfile(const std::string& root, const std::string& configured);

/// @brief The names in the listfile at @p path, read again only when the file
///        has changed. Null when there is no such file.
std::shared_ptr<const OwNames> AcquireOwNames(const std::string& path);

/// @brief The size and the time of the file at @p path: what AcquireOwNames
///        reads it again by. 0 for no file.
u64 OwListfileStamp(const std::string& path);

} // namespace whiteout::flakes::io
