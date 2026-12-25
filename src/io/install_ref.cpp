#include "io/install_ref.h"

#include "io/file_content_provider.h"

namespace whiteout::flakes::io {

InstallRef::InstallRef(IContentProvider* from) : provider(from) {
    if (const auto* files = dynamic_cast<const FileContentProvider*>(from))
        key = files->InstallKey();
}

} // namespace whiteout::flakes::io
