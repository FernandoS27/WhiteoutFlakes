// ============================================================================
// Which graphics backends a host tries, and in what order
// (tools/common/backend_names.h): the one chosen, the platform's others, and
// Windows' software renderer last. A backend named for the run stands alone.
// ============================================================================

#include "backend_names.h"
#include "gfx/adapter_names.h"
#include "gfx/gfx.h"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using gfx::GfxApi;
using tools::BackendPlatform;
using tools::BackendTry;

namespace {

using Order = std::vector<BackendTry>;
constexpr BackendTry kWarp{GfxApi::D3D11, true};

} // namespace

TEST_CASE("the chosen backend comes first and no other twice", "[backend]") {
    const auto windows = [](GfxApi api) { return tools::BackendOrder({api}, BackendPlatform::Windows); };
    CHECK(windows(GfxApi::D3D12) == Order{{GfxApi::D3D12}, {GfxApi::D3D11}, {GfxApi::Vulkan}, kWarp});
    CHECK(windows(GfxApi::Vulkan) == Order{{GfxApi::Vulkan}, {GfxApi::D3D12}, {GfxApi::D3D11}, kWarp});
    CHECK(windows(GfxApi::D3D11) == Order{{GfxApi::D3D11}, {GfxApi::D3D12}, {GfxApi::Vulkan}, kWarp});
    // A choice this build may not have goes on to those it has.
    CHECK(windows(GfxApi::WebGPU) ==
          Order{{GfxApi::WebGPU}, {GfxApi::D3D12}, {GfxApi::D3D11}, {GfxApi::Vulkan}, kWarp});

    CHECK(tools::BackendOrder({GfxApi::Metal}, BackendPlatform::Apple) == Order{{GfxApi::Metal}, {GfxApi::Vulkan}});
    CHECK(tools::BackendOrder({GfxApi::Vulkan}, BackendPlatform::Apple) == Order{{GfxApi::Vulkan}, {GfxApi::Metal}});
    CHECK(tools::BackendOrder({GfxApi::Vulkan}, BackendPlatform::Other) == Order{{GfxApi::Vulkan}});
}

TEST_CASE("a backend named for the run has no stand-in", "[backend]") {
    for (const BackendPlatform platform : {BackendPlatform::Windows, BackendPlatform::Apple, BackendPlatform::Other})
        CHECK(tools::BackendOrder({GfxApi::Vulkan, true}, platform) == Order{{GfxApi::Vulkan}});
}

TEST_CASE("the first attempt that opens is the one used", "[backend]") {
    Order tried;
    const auto opened = tools::OpenFirstBackend({GfxApi::Vulkan, true}, [&](const BackendTry& attempt) {
        tried.push_back(attempt);
        return false;
    });
    CHECK_FALSE(opened);
    CHECK(tried == Order{{GfxApi::Vulkan}});

    tried.clear();
    const Order all = tools::BackendOrder({GfxApi::Vulkan});
    const auto last = tools::OpenFirstBackend({GfxApi::Vulkan}, [&](const BackendTry& attempt) {
        tried.push_back(attempt);
        return attempt == all.back();
    });
    REQUIRE(last);
    CHECK(*last == all.back());
    CHECK(tried == all);
}

TEST_CASE("cards of one name are told apart by a number", "[backend]") {
    gfx::AdapterNames names;
    CHECK(names.Next("Card") == "Card");
    CHECK(names.Next("Other") == "Other");
    CHECK(names.Next("Card") == "Card (2)");
    CHECK(names.Next("Card") == "Card (3)");
    for (const GfxApi api : {GfxApi::D3D11, GfxApi::D3D12, GfxApi::Vulkan}) {
        const std::vector<std::string> listed = gfx::EnumerateDevices(api);
        CHECK(std::set<std::string>(listed.begin(), listed.end()).size() == listed.size());
    }
}

#if defined(_WIN32)
TEST_CASE("Windows' software renderer opens without a GPU", "[backend]") {
    CHECK(gfx::BackendAvailable(GfxApi::D3D11));
    const auto device = gfx::CreateDevice(GfxApi::D3D11, /*enableValidation=*/false, /*software=*/true);
    REQUIRE(device);
    CHECK(std::string(device->GetDeviceName()).find("WARP") != std::string::npos);
    // Direct3D 11's alone.
    CHECK_FALSE(gfx::CreateDevice(GfxApi::D3D12, false, true));
}

TEST_CASE("the debug layer missing does not stop Direct3D 11", "[backend]") {
    CHECK(gfx::CreateDevice(GfxApi::D3D11, /*enableValidation=*/true, /*software=*/true));
}
#endif

TEST_CASE("a backend left out of the build has no device", "[backend]") {
    for (const GfxApi api : {GfxApi::D3D11, GfxApi::D3D12, GfxApi::Vulkan, GfxApi::WebGPU, GfxApi::Metal})
        if (!gfx::BackendAvailable(api)) {
            INFO(tools::BackendNameOf(api).label);
            CHECK(gfx::EnumerateDevices(api).empty());
        }
}
