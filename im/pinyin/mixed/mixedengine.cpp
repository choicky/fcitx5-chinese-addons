/*
 * SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "mixedengine.h"

#include "phrase_table.h"

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>

namespace pinyin {

namespace {

// Owns the English arcs admitted for one raw string: every well-formed arc the
// source oracles produce at each begin position, cached so the segmentation
// search and the M2+ pass read one consistent arc set.
class CachedEnglish final : public IEnglishArcOracle {
public:
    CachedEnglish(std::string_view raw, const IEnglishArcOracle &source)
        : raw_(raw), arcs_(raw.size() + 1) {
        const size_t n = raw.size();
        for (size_t i = 0; i < n; ++i) {
            for (auto &arc : source.arcsAt(raw, i, n - i)) {
                if (arc.source != SegmentSource::English || arc.rawBegin != i ||
                    arc.rawEnd <= i || arc.rawEnd > n) {
                    continue;
                }
                arcs_[i].push_back(std::move(arc));
            }
        }
    }
    std::vector<SegmentationArc> arcsAt(std::string_view raw, size_t begin,
                                        size_t) const override {
        if (raw != raw_ || begin >= arcs_.size()) {
            return {};
        }
        return arcs_[begin];
    }

    bool empty() const {
        return std::none_of(arcs_.begin(), arcs_.end(),
                            [](const auto &arcs) { return !arcs.empty(); });
    }

private:
    std::string raw_;
    std::vector<std::vector<SegmentationArc>> arcs_;
};

} // namespace

void CompositeEnglishArcOracle::addSource(const IEnglishArcOracle *oracle) {
    if (oracle == nullptr) {
        return;
    }
    sources_.push_back(oracle);
}

std::vector<SegmentationArc>
CompositeEnglishArcOracle::arcsAt(std::string_view raw, size_t begin,
                                  size_t maxSpan) const {
    std::vector<SegmentationArc> out;
    for (const auto *s : sources_) {
        if (s == nullptr) {
            continue;
        }
        auto part = s->arcsAt(raw, begin, maxSpan);
        for (auto &a : part) {
            out.push_back(std::move(a));
        }
    }
    return out;
}

MixedEngine::MixedEngine() : MixedEngine(Config{}) {}

MixedEngine::MixedEngine(Config config)
    : config_(config), search_(config_.search), ranker_(config_.ranker),
      rewriter_(config_.rewriter) {}

std::vector<UnifiedCandidate>
MixedEngine::compute(std::string_view raw, const IChineseArcOracle &chinese,
                     const IEnglishArcOracle &english,
                     const ArcResolver &hanResolver,
                     const MixedLmStateSearchHook *m2p,
                     const PhraseTable *phrases, bool shuangpin) const {
    auto ranked = computeEnglish(raw, chinese, english, hanResolver, m2p);
    if (phrases == nullptr || raw.empty()) {
        return ranked;
    }
    const auto *text = phrases->lookup(raw, shuangpin);
    if (text == nullptr) {
        return ranked;
    }
    // A whole-raw system phrase is a single resolved segment. It leads the
    // mixed pool (the seam places it after the Chinese head when the raw is
    // also a Chinese reading); it never enters the user customphrase file.
    SegmentationPath phrasePath;
    SegmentationArc phraseArc;
    phraseArc.rawBegin = 0;
    phraseArc.rawEnd = raw.size();
    phraseArc.source = SegmentSource::Chinese;
    phraseArc.provenance = CandidateProvenance::Phrase;
    phraseArc.resolvedOutput = *text;
    phraseArc.confidence = 1.0F;
    phraseArc.boundaryConfidence = 1.0F;
    phrasePath.arcs = {phraseArc};
    UnifiedCandidate phraseCandidate;
    if (!composer_.compose(phrasePath, phraseCandidate)) {
        return ranked;
    }
    ranked.insert(ranked.begin(), std::move(phraseCandidate));
    return ranked;
}

std::vector<UnifiedCandidate>
MixedEngine::computeEnglish(std::string_view raw, const IChineseArcOracle &chinese,
                     const IEnglishArcOracle &english,
                     const ArcResolver &hanResolver,
                     const MixedLmStateSearchHook *m2p) const {
    if (raw.empty()) {
        return {};
    }
    CachedEnglish cachedEnglish(raw, english);
    if (cachedEnglish.empty()) {
        return {};
    }
    // M2+: one LM-state-aware bounded pass over the whole raw, supplied by the
    // fusion seam through the hook. Without the hook the pipeline runs the std
    // bounded cost search, which is also what the LibIME-free unit fixtures
    // drive.
    const bool useM2P = m2p != nullptr;
    std::vector<SegmentationPath> paths;
    if (useM2P) {
        paths = m2p->search(raw, cachedEnglish, config_.search.topK);
    } else {
        paths = search_.searchFrom(raw, 0, chinese, cachedEnglish);
    }
    if (paths.empty()) {
        return {};
    }
    // §9 pure-Chinese fast path (exact, not a heuristic): when none of the
    // surviving paths carries an English arc, every candidate that compose +
    // rank + rewrite could produce is Chinese-only, and the fusion seam
    // drops Chinese-only mixed candidates by contract (the classical LibIME
    // decoder already produces them). Skipping the tail is therefore
    // behaviour-identical while keeping pure-Chinese composition on the
    // classical cost profile. The beam search above is the English-evidence
    // probe itself, so there is no recall loss: the moment an English arc
    // survives in any path, the full mixed pipeline runs. The probe only
    // ever reports "no evidence" when no English-arc path survived at all.
    // Phase 3A-2 classed retention subsumes the earlier widening re-probe:
    // an English-bearing path that survives any bounded window is reserved
    // into the terminal selection (highest non-empty English class), so the
    // false-negative shape the re-probe compensated for cannot recur.
    const auto englishEvidence = [](const std::vector<SegmentationPath> &ps) {
        return std::any_of(ps.begin(), ps.end(), [](const SegmentationPath &p) {
            return std::any_of(p.arcs.begin(), p.arcs.end(),
                               [](const SegmentationArc &a) {
                                   return a.source == SegmentSource::English;
                               });
        });
    };
    if (!englishEvidence(paths)) {
        return {};
    }
    const std::size_t cap = config_.pool.maxSize;
    auto composed = composer_.composeAll(paths, hanResolver, cap);
    if (composed.empty()) {
        // Production-scale finding (closure §6): the cheapest surviving
        // readings are not always the composable ones. Long Chinese arcs that
        // are parser-valid but have no dictionary word (e.g. the single arc
        // "woxiangmai" spanning 10 bytes) have low segmentation cost yet can
        // never resolve, so a wide raw can end with every top-K survivor
        // rejected by the resolver and an empty pool. Widening the survivor
        // set once (bounded, deterministic — same beam, more paths, the
        // original survivors stay in the set) lets the resolvable readings
        // compose instead of silently dropping the whole mixed layer.
        const size_t wideTopK =
            std::min<std::size_t>(config_.search.topK * 8, 64);
        if (useM2P) {
            paths = m2p->search(raw, cachedEnglish, wideTopK);
        } else {
            auto wider = config_.search;
            wider.topK = wideTopK;
            const MixedSegmentationSearch wideSearch(wider);
            paths = wideSearch.searchFrom(raw, 0, chinese, cachedEnglish);
        }
        composed = composer_.composeAll(paths, hanResolver, cap);
        if (composed.empty()) {
            return {};
        }
    }
    CandidatePool pool(config_.pool);
    for (auto &c : composed) {
        pool.insert(std::move(c));
    }
    pool.evictToCap();
    auto ranked = ranker_.rank(pool.items());
    auto rewritten = rewriter_.rewritePool(ranked);
    return rewritten;
}

std::vector<MixedEngine::CommitTransaction>
MixedEngine::planCommit(const UnifiedCandidate &candidate) {
    std::vector<CommitTransaction> out;
    out.reserve(candidate.segments.size());
    for (const auto &seg : candidate.segments) {
        CommitTransaction t;
        t.rawBegin = seg.rawBegin;
        t.rawEnd = seg.rawEnd;
        t.output = seg.output;
        t.source = seg.source;
        t.provenance = seg.provenance;
        out.push_back(std::move(t));
    }
    return out;
}

bool MixedEngine::applyToState(MixedCompositionState &state,
                               const UnifiedCandidate &candidate) {
    if (candidate.segments.empty()) {
        return false;
    }
    const std::string_view remaining = state.remainingRaw();
    const std::size_t frontier = state.selectionFrontier();
    // Candidate must tile the uncommitted suffix contiguously.
    std::size_t cursor = frontier;
    for (const auto &seg : candidate.segments) {
        if (seg.rawBegin != cursor) {
            return false;
        }
        if (seg.rawEnd > frontier + remaining.size()) {
            return false;
        }
        cursor = seg.rawEnd;
    }
    if (cursor != frontier + remaining.size()) {
        return false;
    }
    // Rebase the candidate's segment list to be relative to the suffix
    // (MixedCompositionState::setSegments expects segments covering only
    // [selectionFrontier, rawLen), which the candidate already satisfies
    // because rawBegin/rawEnd are absolute offsets into the same raw string
    // the state owns).
    auto copy = candidate.segments;
    if (!state.setSegments(std::move(copy))) {
        return false;
    }
    return state.consumeSelection(frontier + remaining.size());
}

} // namespace pinyin
