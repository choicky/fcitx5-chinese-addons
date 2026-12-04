/*
 * SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "placement.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <libime/pinyin/pinyinencoder.h>

namespace fcitx {

namespace {

enum class StrongPart { Complete, Prefix, Separator, Invalid };

// LibIME defines a Shuangpin syllable as at most two keys; a longer span is
// not a syllable, which release builds already conclude from the lookup miss.
constexpr std::size_t kMaxShuangpinSyllableLength = 2;

StrongPart classifyStrongPart(std::string_view part,
                              const libime::ShuangpinProfile *profile) {
    if (!part.empty() && part.front() == '\'') {
        return StrongPart::Separator;
    }
    if (profile && part.size() > kMaxShuangpinSyllableLength) {
        return StrongPart::Invalid;
    }
    const auto syllables =
        profile ? libime::PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
                      part, *profile, libime::PinyinFuzzyFlag::None)
                : libime::PinyinEncoder::stringToSyllablesWithFuzzyFlags(
                      part, nullptr, libime::PinyinFuzzyFlag::None);
    bool complete = false;
    bool prefix = false;
    for (const auto &[initial, finals] : syllables) {
        for (const auto &[final, flags] : finals) {
            if (flags != libime::PinyinFuzzyFlag::None) {
                continue;
            }
            if (final != libime::PinyinFinal::Invalid) {
                complete = true;
            } else if (initial != libime::PinyinInitial::Invalid) {
                prefix = true;
            }
        }
    }
    if (!profile && (part == "m" || part == "n" || part == "r")) {
        return StrongPart::Prefix;
    }
    if (std::any_of(part.begin(), part.end(),
                    [](char c) { return c >= 'A' && c <= 'Z'; })) {
        return StrongPart::Invalid;
    }
    return complete ? StrongPart::Complete
                    : (prefix ? StrongPart::Prefix : StrongPart::Invalid);
}

// True when raw[0, end) parses into complete syllables (and optional
// apostrophe separators) with no trailing partial syllable under the active
// profile (full pinyin has variable-length syllables; Shuangpin uses the
// active ShuangpinProfile in Shuangpin). This is the boundary an English
// segment must start on for classifyMixedPlacement's lowercase lead rule.
bool isCompletePinyinPrefix(
    std::string_view raw, std::size_t end, bool shuangpin,
    const std::shared_ptr<const libime::ShuangpinProfile> &profile) {
    if (end == 0) {
        return true;
    }
    if (end > raw.size() || (shuangpin && !profile)) {
        return false;
    }
    const std::string prefix(raw.substr(0, end));
    const auto graph =
        shuangpin
            ? libime::PinyinEncoder::parseUserShuangpin(
                  prefix, *profile, libime::PinyinFuzzyFlag::None)
            : libime::PinyinEncoder::parseUserPinyin(
                  prefix, libime::PinyinFuzzyFlag::None);
    std::function<bool(const libime::SegmentGraphNode *)> visit =
        [&](const libime::SegmentGraphNode *node) {
            if (node == &graph.end()) {
                return true;
            }
            for (const auto &next : node->nexts()) {
                const auto part = graph.segment(node->index(), next.index());
                const auto kind = classifyStrongPart(
                    part, shuangpin ? profile.get() : nullptr);
                if ((kind == StrongPart::Complete ||
                     kind == StrongPart::Separator) &&
                    visit(&next)) {
                    return true;
                }
            }
            return false;
        };
    return visit(&graph.start());
}

bool spanHasUppercase(std::string_view raw, std::size_t begin,
                      std::size_t end) {
    if (end > raw.size() || begin > end) {
        return false;
    }
    for (std::size_t i = begin; i < end; ++i) {
        if (raw[i] >= 'A' && raw[i] <= 'Z') {
            return true;
        }
    }
    return false;
}

} // namespace

bool isStrongChinese(
    std::string_view raw, bool shuangpin,
    const std::shared_ptr<const libime::ShuangpinProfile> &profile) {
    if (raw.empty() || (shuangpin && !profile)) {
        return false;
    }
    const auto graph =
        shuangpin
            ? libime::PinyinEncoder::parseUserShuangpin(
                  std::string(raw), *profile, libime::PinyinFuzzyFlag::None)
            : libime::PinyinEncoder::parseUserPinyin(
                  std::string(raw), libime::PinyinFuzzyFlag::None);
    std::function<bool(const libime::SegmentGraphNode *)> visit =
        [&](const libime::SegmentGraphNode *node) {
            if (node == &graph.end()) {
                return true;
            }
            for (const auto &next : node->nexts()) {
                const auto part = graph.segment(node->index(), next.index());
                const auto kind = classifyStrongPart(
                    part, shuangpin ? profile.get() : nullptr);
                const bool last = &next == &graph.end();
                if ((kind == StrongPart::Complete ||
                     kind == StrongPart::Separator ||
                     (last && kind == StrongPart::Prefix)) &&
                    visit(&next)) {
                    return true;
                }
            }
            return false;
        };
    return visit(&graph.start());
}

MixedPlacement classifyMixedPlacement(
    const pinyin::UnifiedCandidate &cand, std::string_view raw,
    bool shuangpin,
    const std::shared_ptr<const libime::ShuangpinProfile> &profile) {
    const auto pairs = std::min(cand.sources.size(), cand.alignment.size());
    std::size_t englishCount = 0;
    std::size_t englishIndex = 0;
    for (std::size_t i = 0; i < pairs; ++i) {
        if (cand.sources[i] == pinyin::SegmentSource::English) {
            ++englishCount;
            englishIndex = i;
        }
    }
    // A system phrase explains the whole raw and is always a lead candidate.
    for (std::size_t i = 0; i < cand.provenances.size(); ++i) {
        if (cand.provenances[i] == pinyin::CandidateProvenance::Phrase) {
            return MixedPlacement::Lead;
        }
    }
    if (englishCount == 0) {
        return MixedPlacement::Behind;
    }
    // A raw that is exactly one English word.
    if (cand.arcCount == 1 && englishCount == 1 && cand.sources.size() == 1 &&
        cand.provenances.size() == 1 && cand.alignment.size() == 1 &&
        cand.alignment[0].rawBegin == 0 &&
        cand.alignment[0].rawEnd == raw.size()) {
        const auto provenance = cand.provenances[0];
        if (provenance == pinyin::CandidateProvenance::Exact ||
            provenance == pinyin::CandidateProvenance::Canonical) {
            // R8: a lowercase 2–3 letter abbreviation the active profile reads
            // as exactly one complete pinyin syllable yields to Chinese.
            const bool lowercaseAbbrev =
                raw.size() >= 2 && raw.size() <= 3 &&
                !spanHasUppercase(raw, 0, raw.size());
            if (lowercaseAbbrev &&
                classifyStrongPart(raw,
                                   shuangpin ? profile.get() : nullptr) ==
                    StrongPart::Complete) {
                return MixedPlacement::Behind;
            }
            return MixedPlacement::Lead;
        }
        if (provenance != pinyin::CandidateProvenance::Completion) {
            // A whole-raw Correction (and anything else) stays Behind, as the
            // rule states; only a Completion falls through to R3 below.
            return MixedPlacement::Behind;
        }
        // R5: a whole-raw Completion is R3 with an empty Chinese head; fall
        // through to the shared R3 predicate below rather than deciding here.
    }
    for (std::size_t i = 0; i < pairs; ++i) {
        if (cand.sources[i] != pinyin::SegmentSource::English) {
            continue;
        }
        const auto begin = cand.alignment[i].rawBegin;
        const auto end = cand.alignment[i].rawEnd;
        if (end < begin) {
            continue;
        }
        const auto length = end - begin;
        const bool hasUpper = spanHasUppercase(raw, begin, end);
        if (length >= 1 && length <= 3 && raw.size() > length && !hasUpper) {
            return MixedPlacement::Drop;
        }
        if (i < cand.provenances.size()) {
            const auto provenance = cand.provenances[i];
            if (provenance == pinyin::CandidateProvenance::Completion &&
                end != raw.size()) {
                return MixedPlacement::Drop;
            }
            if (provenance == pinyin::CandidateProvenance::Correction &&
                end != raw.size() && !hasUpper) {
                return MixedPlacement::Drop;
            }
        }
    }
    for (std::size_t i = 0; i < pairs; ++i) {
        if (cand.sources[i] != pinyin::SegmentSource::English) {
            continue;
        }
        if (spanHasUppercase(raw, cand.alignment[i].rawBegin,
                             cand.alignment[i].rawEnd)) {
            return MixedPlacement::Lead;
        }
    }
    if (englishCount == 1 && englishIndex < cand.provenances.size()) {
        const auto begin = cand.alignment[englishIndex].rawBegin;
        const auto end = cand.alignment[englishIndex].rawEnd;
        const auto provenance = cand.provenances[englishIndex];
        const bool isExactOrCanonical =
            provenance == pinyin::CandidateProvenance::Exact ||
            provenance == pinyin::CandidateProvenance::Canonical;
        const bool isFinalCompletion =
            provenance == pinyin::CandidateProvenance::Completion &&
            end == raw.size() && englishIndex + 1 == pairs &&
            classifyStrongPart(raw.substr(begin, end - begin),
                               shuangpin ? profile.get() : nullptr) !=
                StrongPart::Complete;
        if (end >= begin && end - begin >= 4 &&
            (isExactOrCanonical || isFinalCompletion) &&
            isCompletePinyinPrefix(raw, begin, shuangpin, profile)) {
            return MixedPlacement::Lead;
        }
    }
    return MixedPlacement::Behind;
}

bool hasCompletionEnglish(const pinyin::UnifiedCandidate &cand) {
    const auto pairs = std::min(cand.sources.size(), cand.provenances.size());
    for (std::size_t i = 0; i < pairs; ++i) {
        if (cand.sources[i] == pinyin::SegmentSource::English &&
            cand.provenances[i] == pinyin::CandidateProvenance::Completion) {
            return true;
        }
    }
    return false;
}

} // namespace fcitx
