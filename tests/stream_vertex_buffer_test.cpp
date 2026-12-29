// ============================================================================
// StreamVertexBuffer: what an overlay's lines, the reference planes and the
// particle streams are drawn from (specs/LOW_CORE_PERFORMANCE_PLAN.md §3.2).
// One buffer a list, kept from frame to frame, and given back once it is far
// too large.
// ============================================================================

#include "numbering_device.h"
#include "renderer/stream_vertex_buffer.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using renderer::StreamVertexBuffer;

namespace {

struct Vertex {
    f32 at[3];
    u32 colour;
};
constexpr i32 kFloor = 256;

/// One that gives a buffer memory, and counts those destroyed.
class MemoryDevice final : public tests::NumberingDevice {
public:
    u64 destroyed = 0;
    std::vector<unsigned char> memory;

    gfx::BufferHandle CreateBuffer(const gfx::BufferDesc& desc, const void* data) override {
        memory.assign(static_cast<usize>(desc.size), 0);
        return NumberingDevice::CreateBuffer(desc, data);
    }
    using NumberingDevice::Destroy;
    void Destroy(gfx::BufferHandle) override {
        ++destroyed;
    }
    void* MapBuffer(gfx::BufferHandle) override {
        return memory.data();
    }
};

/// A frame that draws @p count vertices from each of @p lists.
template <usize N>
void Frame(MemoryDevice& dev, std::array<StreamVertexBuffer, N>& lists, i32 count) {
    for (StreamVertexBuffer& list : lists)
        if (count > 0)
            REQUIRE(list.Upload<Vertex>(dev, count, kFloor, [&](Vertex* to) { to[count - 1].colour = 7; }));
    for (StreamVertexBuffer& list : lists)
        list.EndFrame(dev);
}

} // namespace

TEST_CASE("frames alike make no buffer after the first", "[stream]") {
    MemoryDevice dev;
    std::array<StreamVertexBuffer, 3> lists;
    Frame(dev, lists, 900);
    CHECK(dev.made == 3);
    for (i32 i = 0; i < 100; ++i)
        Frame(dev, lists, 900);
    CHECK(dev.made == 3);
    CHECK(dev.destroyed == 0);
}

TEST_CASE("a list that grows a little each frame seldom makes a buffer", "[stream]") {
    MemoryDevice dev;
    std::array<StreamVertexBuffer, 1> lists;
    for (i32 count = 1; count <= 4096; ++count)
        Frame(dev, lists, count);
    CHECK(dev.made == 5); // 256, 512, 1024, 2048, 4096
}

TEST_CASE("a buffer far too large is given back, and one just large is not", "[stream]") {
    MemoryDevice dev;
    std::array<StreamVertexBuffer, 1> lists;
    Frame(dev, lists, 100'000);
    // A quarter of it still in use.
    for (i32 i = 0; i < 300; ++i)
        Frame(dev, lists, 25'000);
    CHECK(dev.destroyed == 0);
    for (i32 i = 0; i < 300; ++i)
        Frame(dev, lists, 1'000);
    CHECK(dev.destroyed == 1);
    CHECK(dev.made == 2);
    CHECK(dev.memory.size() == 1'000 * sizeof(Vertex));
}

TEST_CASE("a list switched off gives its buffer back", "[stream]") {
    MemoryDevice dev;
    std::array<StreamVertexBuffer, 1> lists;
    Frame(dev, lists, 100'000);
    for (i32 i = 0; i < 300; ++i)
        Frame(dev, lists, 0);
    CHECK(dev.destroyed == 1);
    CHECK(lists[0].Handle() == gfx::BufferHandle::Invalid);
    // Switched off and on by a blinking light, it stays.
    for (i32 i = 0; i < 300; ++i)
        Frame(dev, lists, i % 60 == 0 ? 100'000 : 0);
    CHECK(dev.made == 2);
}
