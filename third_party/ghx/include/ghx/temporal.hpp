#pragma once
// Pulseforge Rewrite: trimmed to the block bounds the reader checks (see UPSTREAM.md).
#include <array>
#include <string>
#include <string_view>

namespace ghx {
// Exact min start, max start, max endpoint for a raw record block.
std::array<std::string,3> temporal_bounds(std::string_view raw);
void validate_temporal_bounds(const std::array<std::string,3>& bounds);
void compare_temporal_bounds(const std::array<std::string,3>& expected,const std::array<std::string,3>& actual);
}
