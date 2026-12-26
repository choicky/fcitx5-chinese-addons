// SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include <string>
#include <vector>

namespace pinyin {

// One word's UTF-8 table entries in display order. Keep the supplied emoji
// spelling at the first matching position. Never synthesize a missing form.
// Empty and unmatched entries pass through. Allocation errors propagate.
std::vector<std::string> displaySymbols(std::vector<std::string> symbols);

// size counts all candidates already appended, excluding waiting symbols.
// Hold later symbols through the boundary until cloud status is known.
// Both placement functions require nonnegative counts and pageSize in [3,10]
// and cannot fail.
bool deferSymbol(int size, int pageSize, bool seenSymbol) noexcept;

// Index for inserting the whole waiting group in the completed list, before
// insertion. A pending cloud entry on page one can vanish after publication.
int waitingPosition(int size, int pageSize, bool pendingCloud) noexcept;

} // namespace pinyin
