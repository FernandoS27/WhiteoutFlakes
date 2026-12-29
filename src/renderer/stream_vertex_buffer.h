#pragma once

// A CPU-writable vertex buffer, refilled every frame and grown to fit. The
// particle side streams — multi-texture, the refraction mask and Diablo III —
// each keep one, and so does each list of an overlay's lines.

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <algorithm>

namespace whiteout::flakes::renderer {

class StreamVertexBuffer {
public:
    StreamVertexBuffer() = default;
    /// @p slots: how often it is written before the GPU has read the first,
    /// so a frame's views times the frames in flight.
    explicit StreamVertexBuffer(u32 slots) : slots_(slots) {}

    /// @brief Room for @p count vertices of type @p V, handed to `fill(V*)`.
    ///
    /// Outgrowing the buffer replaces it with one at least twice the size and
    /// never under @p floor, so a rising count does not reallocate every frame.
    /// False when the device gives back no buffer or no mapping. Always the
    /// same @p V: the room is counted in vertices.
    template <typename V, typename Fill>
    bool Upload(gfx::IGFXDevice& dev, i32 count, i32 floor, Fill&& fill) {
        most_ = std::max(most_, count);
        floor_ = floor;
        if (buffer_ == gfx::BufferHandle::Invalid || count > capacity_) {
            const i32 size = std::max({count, floor, capacity_ * 2});
            Release(dev);
            gfx::BufferDesc bd;
            bd.size = static_cast<u64>(sizeof(V)) * static_cast<u64>(size);
            bd.usage = gfx::BufferUsage::Vertex | gfx::BufferUsage::CpuWritable;
            bd.ringSlotsHint = slots_;
            buffer_ = dev.CreateBuffer(bd);
            if (buffer_ == gfx::BufferHandle::Invalid)
                return false;
            capacity_ = size;
        }
        void* mapped = dev.MapBuffer(buffer_);
        if (!mapped)
            return false;
        fill(static_cast<V*>(mapped));
        dev.UnmapBuffer(buffer_);
        return true;
    }

    gfx::BufferHandle Handle() const {
        return buffer_;
    }

    /// Once a frame, for a list that a user can empty or switch off: one far
    /// larger than what was written for about two seconds gives its memory
    /// back, and the next upload makes one that fits.
    void EndFrame(gfx::IGFXDevice& dev) {
        const bool tooLarge = capacity_ > floor_ && most_ < capacity_ / 4;
        framesTooLarge_ = tooLarge ? framesTooLarge_ + 1 : 0;
        most_ = 0;
        if (framesTooLarge_ >= kFramesTooLarge)
            Release(dev);
    }

    void Release(gfx::IGFXDevice& dev) {
        if (buffer_ != gfx::BufferHandle::Invalid)
            dev.Destroy(buffer_);
        buffer_ = gfx::BufferHandle::Invalid;
        capacity_ = 0;
        framesTooLarge_ = 0;
    }

private:
    static constexpr i32 kFramesTooLarge = 120;

    gfx::BufferHandle buffer_ = gfx::BufferHandle::Invalid;
    i32 capacity_ = 0;
    i32 floor_ = 0;
    i32 most_ = 0; ///< Vertices in the frame's largest upload.
    i32 framesTooLarge_ = 0;
    u32 slots_ = 4; ///< Written once a frame.
};

} // namespace whiteout::flakes::renderer
