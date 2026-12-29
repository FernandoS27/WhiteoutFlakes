#include "io/install_ref.h"

#include "io/file_content_provider.h"

namespace whiteout::flakes::io {

InstallRef::InstallRef(IContentProvider* from) : provider(from) {
    if (const auto* files = dynamic_cast<const FileContentProvider*>(from))
        key = files->InstallKey();
}

u64 BuildStampOf(const IContentProvider* provider) {
    const auto* files = dynamic_cast<const FileContentProvider*>(provider);
    return files ? files->BuildStamp() : 0;
}

} // namespace whiteout::flakes::io
