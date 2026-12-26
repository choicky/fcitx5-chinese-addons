// SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
#include "symbolplacement.h"
#include <algorithm>
#include <iterator>
#include <string_view>

namespace pinyin {
namespace {
constexpr std::string_view textForms[] = {"↔", "↕", "↖", "↗",  "↘", "↙",
                                          "▶", "☑", "✖", "㊗", "㊙"};

std::string baseText(std::string value) {
    for (std::string_view selector : {"\uFE0E", "\uFE0F"}) {
        for (auto i = value.find(selector); i != std::string::npos;
             i = value.find(selector, i)) {
            value.erase(i, selector.size());
        }
    }
    return value;
}
} // namespace

std::vector<std::string> displaySymbols(std::vector<std::string> symbols) {
    // At most five entries per word in the shipped table.
    for (auto first = symbols.begin(); first != symbols.end(); ++first) {
        if (std::next(first) == symbols.end()) {
            break;
        }
        const auto base = baseText(*first);
        if (std::ranges::find(textForms, base) != std::end(textForms)) {
            continue;
        }
        for (auto other = std::next(first); other != symbols.end();) {
            if (*other == *first || baseText(*other) != base) {
                ++other;
                continue;
            }
            if (other->find("\uFE0F") != std::string::npos) {
                first->swap(*other);
            } else if (first->find("\uFE0F") == std::string::npos) {
                ++other;
                continue;
            }
            other = symbols.erase(other);
        }
    }
    return symbols;
}

bool deferSymbol(int size, int pageSize, bool seenSymbol) noexcept {
    return seenSymbol && size <= pageSize;
}

int waitingPosition(int size, int pageSize, bool pendingCloud) noexcept {
    return std::min(size, pageSize + (pendingCloud ? 1 : 0));
}

} // namespace pinyin
