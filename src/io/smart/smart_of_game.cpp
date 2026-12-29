#include "io/smart/smart_games.h"
#include "io/smart/smart_view.h"

#include "io/progress.h"
#include "io/storage/casc_registry.h"

namespace whiteout::flakes::io {

StorageViewPtr SmartViewOfGame(const StorageList& list, const SharedCasc& casc, const SmartWords& words,
                               std::vector<u8>& facts, ProgressMonitor* progress) {
    ProgressMonitor inert;
    const SmartGame game{list, casc, words, facts, progress ? *progress : inert};
    switch (list.info.product) {
#if WDX_ENABLE_D2R
    case ProductId::D2r:
        return SmartViewOfDiablo2(game);
#endif
#if WDX_ENABLE_D3
    case ProductId::D3:
        return SmartViewOfDiablo3(game);
#endif
#if WDX_ENABLE_D4
    case ProductId::D4:
        return SmartViewOfDiablo4(game);
#endif
#if WDX_ENABLE_OVERWATCH
    case ProductId::Overwatch:
        return SmartViewOfOverwatch(game);
#endif
#if WDX_ENABLE_M2
    case ProductId::Wow:
        return SmartViewOfWow(game);
#endif
    default:
        (void)game;
        return nullptr;
    }
}

} // namespace whiteout::flakes::io
