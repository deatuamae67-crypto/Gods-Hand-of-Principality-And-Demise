#pragma once
#include <vector>
#include <string>
#include <string_view>
#include <cstddef>

namespace ghx::research {
// Tag 40 is available for ordinary GHX reads. Encoder selection remains opt-in.
// Empty encode result means the block does not have exactly two keys.
std::string encode_binary_entropy(std::string_view raw);
// All eligible unwrapped models, for index-aware selection.
std::vector<std::string> binary_entropy_stored_candidates(std::string_view raw);
std::string decode_binary_entropy(std::string_view payload,std::size_t expected);
}
