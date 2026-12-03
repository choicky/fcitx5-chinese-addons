/*
 * SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef _FCITX_PINYIN_MIXED_PHRASE_TABLE_H_
#define _FCITX_PINYIN_MIXED_PHRASE_TABLE_H_

#include <cstddef>
#include <istream>
#include <string>
#include <string_view>
#include <unordered_map>

namespace pinyin {

// System Chinese-English phrase table (R59), generated from the pinned Rime
// Ice cn_en lists by tools/prepare_english_lexicon.sh. It is read-only
// package data: it never touches the user's customphrase file, which keeps
// its own path and precedence.
//
// Format, one row per line:
//   mode <TAB> code <TAB> text
// where mode is `s` (Ziranma shuangpin input) or `p` (full pinyin input),
// code is the raw spelling a user types, and text is the phrase to offer.
// Lines starting with '#' and blank lines are skipped.
class PhraseTable {
public:
    // Replaces the table with the rows in `in`. Returns false when a data
    // row is malformed; the table is then cleared so a partial resource is
    // never used.
    bool load(std::istream &in);

    void clear();
    bool empty() const { return shuangpin_.empty() && pinyin_.empty(); }
    std::size_t size() const { return shuangpin_.size() + pinyin_.size(); }

    // Exact lookup by the raw user input for the active input mode. Returns
    // nullptr when no phrase matches.
    const std::string *lookup(std::string_view code, bool shuangpin) const;

private:
    std::unordered_map<std::string, std::string> shuangpin_;
    std::unordered_map<std::string, std::string> pinyin_;
};

} // namespace pinyin

#endif
