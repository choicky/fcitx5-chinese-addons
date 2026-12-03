/*
 * SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "phrase_table.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>

namespace pinyin {

namespace {

bool isLowerAsciiAlpha(std::string_view s) {
    return !s.empty() &&
           std::all_of(s.begin(), s.end(),
                       [](unsigned char c) { return c >= 'a' && c <= 'z'; });
}

bool asciiEqualIgnoreCase(std::string_view raw, std::string_view lowerTarget) {
    if (raw.size() != lowerTarget.size()) {
        return false;
    }
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        const char folded =
            (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a')
                                   : static_cast<char>(c);
        if (folded != lowerTarget[i]) {
            return false;
        }
    }
    return true;
}

bool parseTokens(std::string_view field, std::vector<PhraseToken> &out) {
    out.clear();
    std::size_t pos = 0;
    while (pos < field.size()) {
        while (pos < field.size() && field[pos] == ' ') {
            ++pos;
        }
        if (pos >= field.size()) {
            break;
        }
        std::size_t end = field.find(' ', pos);
        if (end == std::string_view::npos) {
            end = field.size();
        }
        const std::string_view tok = field.substr(pos, end - pos);
        pos = end;
        if (tok.size() < 3 || tok[1] != ':') {
            return false;
        }
        PhraseToken parsed;
        if (tok[0] == 'l') {
            parsed.kind = PhraseToken::Kind::Latin;
        } else if (tok[0] == 'p') {
            parsed.kind = PhraseToken::Kind::Pinyin;
        } else {
            return false;
        }
        const std::string_view value = tok.substr(2);
        if (!isLowerAsciiAlpha(value)) {
            return false;
        }
        parsed.value.assign(value);
        out.push_back(std::move(parsed));
    }
    return !out.empty();
}

} // namespace

PhraseTable::PhraseTable() { nodes_.emplace_back(); }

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
        const auto tab = line.find('\t');
        if (tab == std::string::npos ||
            line.find('\t', tab + 1) != std::string::npos) {
            ok = false;
            break;
        }
        const std::string_view tokenField(line.data(), tab);
        const std::string text = line.substr(tab + 1);
        if (tokenField.empty() || text.empty()) {
            ok = false;
            break;
        }
        std::vector<PhraseToken> tokens;
        if (!parseTokens(tokenField, tokens)) {
            ok = false;
            break;
        }
        std::size_t cur = 0;
        for (const auto &tok : tokens) {
            if (tok.kind == PhraseToken::Kind::Latin) {
                auto &children = nodes_[cur].latinChildren;
                auto it = std::find_if(
                    children.begin(), children.end(),
                    [&](const auto &p) { return p.first == tok.value; });
                if (it != children.end()) {
                    cur = it->second;
                } else {
                    const std::size_t next = nodes_.size();
                    children.emplace_back(tok.value, next);
                    nodes_.emplace_back();
                    cur = next;
                }
            } else {
                auto &children = nodes_[cur].pinyinChildren;
                auto it = children.find(tok.value);
                if (it != children.end()) {
                    cur = it->second;
                } else {
                    const std::size_t next = nodes_.size();
                    children.emplace(tok.value, next);
                    nodes_.emplace_back();
                    cur = next;
                }
            }
        }
        if (nodes_[cur].text.empty()) {
            nodes_[cur].text = text;
            entries_.push_back(Entry{std::move(tokens), text});
        }
    }
    if (!ok) {
        clear();
    }
    return ok;
}

void PhraseTable::clear() {
    nodes_.clear();
    nodes_.emplace_back();
    entries_.clear();
}

const std::string *
PhraseTable::lookup(std::string_view raw,
                    const IPhraseSyllableDecoder *decoder) const {
    if (raw.empty() || entries_.empty() || nodes_.empty()) {
        return nullptr;
    }
    std::vector<std::pair<std::size_t, std::string>> scratch;
    return matchFrom(0, raw, 0, decoder, scratch);
}

const std::string *PhraseTable::matchFrom(
    std::size_t nodeIdx, std::string_view raw, std::size_t pos,
    const IPhraseSyllableDecoder *decoder,
    std::vector<std::pair<std::size_t, std::string>> &scratch) const {
    const auto &node = nodes_[nodeIdx];
    if (pos == raw.size()) {
        return node.text.empty() ? nullptr : &node.text;
    }
    // Accept LibIME's pinyin syllable separator (`'`) at token boundaries only
    // (between two tokens, never leading, trailing, or mid-token).
    if (nodeIdx != 0 && raw[pos] == '\'') {
        std::size_t nextPos = pos;
        while (nextPos < raw.size() && raw[nextPos] == '\'') {
            ++nextPos;
        }
        if (nextPos == raw.size()) {
            return nullptr;
        }
        pos = nextPos;
    }
    for (const auto &[lit, child] : node.latinChildren) {
        if (pos + lit.size() <= raw.size() &&
            asciiEqualIgnoreCase(raw.substr(pos, lit.size()), lit)) {
            if (const auto *hit =
                    matchFrom(child, raw, pos + lit.size(), decoder, scratch)) {
                return hit;
            }
        }
    }
    if (!node.pinyinChildren.empty() && decoder != nullptr) {
        decoder->decodeSyllablesAt(raw, pos, scratch);
        // Copy matched (child, endPos) pairs before recursing because recursive
        // calls reuse `scratch`.
        std::vector<std::pair<std::size_t, std::size_t>> nextSteps;
        for (const auto &[endPos, syl] : scratch) {
            if (endPos <= pos || endPos > raw.size()) {
                continue;
            }
            auto it = node.pinyinChildren.find(syl);
            if (it != node.pinyinChildren.end()) {
                nextSteps.emplace_back(it->second, endPos);
            }
        }
        for (const auto &[child, endPos] : nextSteps) {
            if (const auto *hit =
                    matchFrom(child, raw, endPos, decoder, scratch)) {
                return hit;
            }
        }
    }
    return nullptr;
}

} // namespace pinyin
