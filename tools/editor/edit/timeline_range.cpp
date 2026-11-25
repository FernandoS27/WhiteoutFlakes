#include "edit/timeline_range.h"

namespace whiteout::flakes::edit {

RangedStep RangedPlayhead(u32 ms, u32 fromMs, u32 toMs, bool loop) {
    RangedStep step;
    step.ms = ms;
    if (fromMs >= toMs)
        return step;
    if (ms > toMs) {
        step.ms = loop ? fromMs : toMs;
        step.seek = true;
        step.stop = !loop;
    } else if (ms < fromMs) {
        step.ms = fromMs;
        step.seek = true;
    }
    return step;
}

u32 RangedStart(u32 ms, u32 fromMs, u32 toMs) {
    if (fromMs >= toMs)
        return ms;
    return ms < fromMs || ms >= toMs ? fromMs : ms;
}

u32 RangedLoopMs(i64 clockMs, u32 fromMs, u32 toMs) {
    if (fromMs >= toMs)
        return fromMs;
    const i64 length = static_cast<i64>(toMs - fromMs);
    i64 into = clockMs % length;
    if (into < 0)
        into += length;
    return fromMs + static_cast<u32>(into);
}

} // namespace whiteout::flakes::edit
