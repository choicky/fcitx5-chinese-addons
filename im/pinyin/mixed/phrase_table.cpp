/*
 * SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "phrase_table.h"

#include <string>

namespace pinyin {

bool PhraseTable::load(std::istream &in) {
    clear();
    bool ok = true;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const auto first = line.find('\t');
        if (first == std::string::npos) {
            ok = false;
            break;
        }
        const auto second = line.find('\t', first + 1);
        if (second == std::string::npos) {
            ok = false;
            break;
        }
        const std::string mode = line.substr(0, first);
        const std::string code = line.substr(first + 1, second - first - 1);
        const std::string text = line.substr(second + 1);
        if (code.empty() || text.empty()) {
            ok = false;
            break;
        }
        if (mode == "s") {
            shuangpin_.emplace(code, text);
        } else if (mode == "p") {
            pinyin_.emplace(code, text);
        } else {
            ok = false;
            break;
        }
    }
    if (!ok) {
        clear();
    }
    return ok;
}

void PhraseTable::clear() {
    shuangpin_.clear();
    pinyin_.clear();
}

const std::string *PhraseTable::lookup(std::string_view code,
                                       bool shuangpin) const {
    const auto &table = shuangpin ? shuangpin_ : pinyin_;
    auto it = table.find(std::string(code));
    return it == table.end() ? nullptr : &it->second;
}

} // namespace pinyin
