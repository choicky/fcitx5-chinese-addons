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
#include <utility>
#include <vector>

namespace pinyin {

// One token in a profile-independent Chinese-English phrase key.
//   * Latin: lowercase ASCII letters matched case-insensitively against raw
//     user input (e.g. `l:t` matches `t` or `T`).
//   * Pinyin: canonical lowercase LibIME pinyin syllable matched by decoding
//     the raw user input through the active profile (full pinyin, built-in
//     Shuangpin, or custom sp.dat).
struct PhraseToken {
    enum class Kind { Latin, Pinyin };
    Kind kind = Kind::Latin;
    std::string value;
};

// Profile-aware syllable decoder seam so PhraseTable stays std-only and
// reuses the mixed pipeline's existing LibIME syllable resolution
// (LibIMEChineseArcOracle).
class IPhraseSyllableDecoder {
public:
    virtual ~IPhraseSyllableDecoder() = default;

    // Decodes every complete, exact canonical pinyin syllable starting at byte
    // offset `pos` in `raw` under the active input profile.
    // Input: `raw` (full uncommitted input), `pos` (< raw.size()), `out`
    // (cleared by the implementation before appending).
    // Output: `(endPos, canonicalSyllable)` pairs with `pos < endPos <= raw.size()`.
    // Failure: leaves `out` empty when no complete syllable starts at `pos` or
    // when no active Shuangpin profile is configured.
    virtual void decodeSyllablesAt(
        std::string_view raw, std::size_t pos,
        std::vector<std::pair<std::size_t, std::string>> &out) const = 0;
};

// System Chinese-English phrase table (R59), generated from the pinned Rime
// Ice cn_en.txt list by tools/prepare_english_lexicon.sh. It is read-only
// package data: it never touches the user's customphrase file, which keeps
// its own path and precedence.
//
// Format, one profile-independent row per line:
//   tokens <TAB> text
// where `tokens` is a space-separated sequence of `l:<latin>` and `p:<pinyin>`
// tokens (lowercase ASCII letters), and `text` is the phrase to offer.
// Lines starting with '#' and blank lines are skipped.
class PhraseTable {
public:
    struct Entry {
        std::vector<PhraseToken> tokens;
        std::string text;
    };

    PhraseTable();

    // Replaces the table with the rows in `in`.
    // Input: TSV stream in `tokens<TAB>text` format.
    // Output: returns true on success.
    // Failure: returns false when any data row is malformed (missing tab,
    // empty tokens/text, unknown token prefix, or non-lowercase-ASCII token
    // value) and clears the table so a partial resource is never used.
    bool load(std::istream &in);

    void clear();
    bool empty() const { return entries_.empty(); }
    std::size_t size() const { return entries_.size(); }
    const std::vector<Entry> &entries() const { return entries_; }

    // Exact whole-raw lookup by matching `raw` against stored token sequences
    // using `decoder` to resolve pinyin syllables under the active profile.
    // LibIME's pinyin syllable separator (`'`) is accepted between tokens only
    // (never leading, trailing, or inside a token).
    // Input: `raw` (uncommitted input), `decoder` (nullable; when null, only
    // Latin-only entries can match).
    // Output: pointer to the matched phrase text (valid until the next load or
    // clear), or nullptr when no phrase matches.
    const std::string *lookup(std::string_view raw,
                              const IPhraseSyllableDecoder *decoder) const;

private:
    struct TrieNode {
        std::vector<std::pair<std::string, std::size_t>> latinChildren;
        std::unordered_map<std::string, std::size_t> pinyinChildren;
        std::string text;
    };

    const std::string *matchFrom(
        std::size_t nodeIdx, std::string_view raw, std::size_t pos,
        const IPhraseSyllableDecoder *decoder,
        std::vector<std::pair<std::size_t, std::string>> &scratch) const;

    std::vector<TrieNode> nodes_;
    std::vector<Entry> entries_;
};

} // namespace pinyin

#endif
