#pragma once

#include "baseline/BoggleBoard/BoggleBoard.h"
#include "baseline/Dictionary/Dictionary.h"

#include <set>
#include <string>

namespace baseline {

std::set<std::string> Solve(const Board &board, const Dictionary &dictionary);

} // namespace baseline
