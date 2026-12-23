#pragma once

#include <vector>

namespace Loader {
struct Program;
// Demon's Souls' section manager, which holds a world's scenery shown and hidden, noted as the game makes it (KYTY_HIDDEN_AHEAD,
// src/local/section-lists.h; demonsSoulsSections.cpp).
namespace DemonsSoulsSections {
// (The programs loaded, the game's first.)
void Install(const std::vector<Program*>& programs);
} // namespace DemonsSoulsSections
} // namespace Loader
