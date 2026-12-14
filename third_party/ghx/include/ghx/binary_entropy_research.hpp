#pragma once
#include <string>
#include <string_view>
#include <cstddef>

namespace ghx::research {
// Tag 40 development production codec; exact binary symbols (decoder only here).
std::string decode_binary_entropy(std::string_view payload,std::size_t expected);
}
