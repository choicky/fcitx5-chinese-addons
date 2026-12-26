// SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include <algorithm>
#include <set>
#include <string>
#include <vector>

// Independent oracle for the shipped table. A text entry is replaced only
// when its explicit emoji counterpart is also in this word's entries.
inline std::vector<std::string>
referenceSymbols(const std::vector<std::string> &entries) {
    static const std::set<std::string> exceptions = {
        "↔", "↕", "↖", "↗", "↘", "↙", "▶", "☑", "✖", "㊗", "㊙"};
    std::vector<std::string> result;
    for (auto value : entries) {
        auto plain = value;
        if (plain.ends_with("\uFE0E") || plain.ends_with("\uFE0F")) {
            plain.resize(plain.size() - 3);
        }
        const auto emoji = plain + "\uFE0F";
        if (!exceptions.contains(plain) &&
            std::ranges::find(entries, emoji) != entries.end()) {
            value = emoji;
        }
        if (std::ranges::find(result, value) == result.end()) {
            result.push_back(value);
        }
    }
    return result;
}
