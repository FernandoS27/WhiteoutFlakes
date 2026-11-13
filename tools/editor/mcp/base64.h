#pragma once

// Base64 (RFC 4648, padded) for image blocks. WhiteoutLib only decodes it
// (gltf::DecodeBase64), for data: URIs.

#include "whiteout/flakes/types.h"

#include <span>
#include <string>

namespace whiteout::flakes::mcp {

std::string EncodeBase64(std::span<const u8> bytes);

} // namespace whiteout::flakes::mcp
