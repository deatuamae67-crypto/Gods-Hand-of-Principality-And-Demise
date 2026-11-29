// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The tests' own .thr writer: the game reads threadripper's charts but no
// longer makes them (issue #36), so the reader's tests make theirs here, laid
// out as threadripper writes them (its "tbl" format 1: deflated, filtered,
// sections with Psych's fields).
#pragma once

#include <string>

#include "chart.hpp"

namespace gh {

// The chart as .thr: each counted note listed, up to 2^31 notes in all.
bool writeThrChart(const std::string& path, const Chart& chart, std::string& err);

}  // namespace gh
