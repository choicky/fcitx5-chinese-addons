// SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
#include "../im/pinyin/symbolplacement.h"
#include "referencesymbols.h"
#include "testdir.h"
#include <fcitx-utils/log.h>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using namespace pinyin;
using Symbols = std::vector<std::string>;

// Lowercase letters are symbols. Other characters each occupy one slot,
// including '?' for an unfilled cloud candidate.
std::string place(std::string input, int page) {
    std::string list, waiting;
    bool seen = false;
    for (char c : input) {
        const bool symbol = c >= 'a' && c <= 'z';
        if (symbol && deferSymbol(list.size(), page, seen)) {
            waiting += c;
        } else {
            list += c;
        }
        seen |= symbol;
    }
    return list.insert(
        waitingPosition(list.size(), page,
                        list.find('?') < static_cast<size_t>(page)),
        waiting);
}

int main() {
    FCITX_ASSERT(place("ABC", 3) == "ABC");
    FCITX_ASSERT(place("ABaCD", 3) == "ABaCD");
    FCITX_ASSERT(place("ABCabD", 3) == "ABCabD");
    FCITX_ASSERT(place("AabcdeBCDEFGh", 7) == "AaBCDEFbcdeGh");
    FCITX_ASSERT(place("AabBcCdD", 3) == "AaBbcCdD");
    FCITX_ASSERT(place("AabBcCdDEFGHIJk", 10) == "AaBCDEFGHIbcdJk");
    FCITX_ASSERT(place("AabBc", 7) == "AaBbc");
    FCITX_ASSERT(place("Aab?BC", 3) == "Aa?BbC");
    FCITX_ASSERT(place("?AaBbC", 3) == "?AaBbC");
    FCITX_ASSERT(place("?AabBC", 3) == "?AaBbC");
    FCITX_ASSERT(place("AabB?C", 3) == "AaBb?C");

    FCITX_ASSERT(displaySymbols({}).empty());
    FCITX_ASSERT(displaySymbols({"🏳"}) == Symbols{"🏳"});
    for (const std::string plain : {"☎", "☎\uFE0E"}) {
        FCITX_ASSERT(displaySymbols({plain, "X", "☎\uFE0F"}) ==
                     Symbols{"☎\uFE0F", "X"});
        FCITX_ASSERT(displaySymbols({"☎\uFE0F", "X", plain}) ==
                     Symbols{"☎\uFE0F", "X"});
    }
    for (const std::string text :
         {"↔", "↕", "↖", "↗", "↘", "↙", "▶", "☑", "✖", "㊗", "㊙"}) {
        for (const auto &plain : {text, text + "\uFE0E"}) {
            const Symbols both{plain, text + "\uFE0F"};
            FCITX_ASSERT(displaySymbols(both) == both);
        }
    }
    std::ifstream file(TESTING_SOURCE_DIR "/im/pinyin/symbols");
    std::map<std::string, Symbols> table;
    for (std::string word, symbol; file >> word >> symbol;) {
        table[word].push_back(symbol);
    }
    FCITX_ASSERT(table.size() == 5354);
    for (const auto &[word, entries] : table) {
        FCITX_ASSERT(displaySymbols(entries) == referenceSymbols(entries))
            << word;
    }
}
