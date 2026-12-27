/*
 * SPDX-FileCopyrightText: 2024-2024 CSSlayer <wengxt@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 */

#include "pinyincandidate.h"
#include "../../modules/cloudpinyin/cloudpinyin_public.h"
#include "mixed/mixedengine.h"
#include "mixed/segmentcomposer.h"
#include "pairedcandidate.h"
#include "pinyin.h"
#include "pinyinhelper_public.h"
#include <algorithm>
#include <boost/container_hash/hash.hpp>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <fcitx-utils/event.h>
#include <fcitx-utils/eventloopinterface.h>
#include <fcitx-utils/i18n.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/candidateaction.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/text.h>
#include <fcitx/userinterface.h>
#include <format>
#include <functional>
#include <libime/core/historybigram.h>
#include <libime/core/lattice.h>
#include <libime/pinyin/pinyincontext.h>
#include <libime/pinyin/pinyindecoder.h>
#include <libime/pinyin/pinyindictionary.h>
#include <libime/pinyin/pinyinencoder.h>
#include <libime/pinyin/shuangpinprofile.h>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fcitx {

namespace {

using PinyinCacheKey = std::tuple<std::string, std::string>;
using PinyinCacheLookupKey = std::tuple<std::string_view, std::string_view>;

struct PinyinCacheKeyHash {
    using is_transparent = void;

    size_t operator()(PinyinCacheLookupKey key) const noexcept {
        const auto &[pinyin, candidatePinyin] = key;
        size_t seed = 0;
        boost::hash_combine(seed, pinyin);
        boost::hash_combine(seed, candidatePinyin);
        return seed;
    }
};

using PinyinCache =
    std::unordered_map<PinyinCacheKey, std::optional<libime::PinyinSyllable>,
                       PinyinCacheKeyHash, std::equal_to<>>;

// Helper function to produce the pinyin that matches the best to
// the encoded candidate pinyin.
std::optional<libime::PinyinSyllable>
bestMatchPinyin(std::string_view pinyin, std::string_view candidatePinyin,
                const libime::PinyinContext &context, PinyinCache &cache) {
    if (candidatePinyin.size() < 2) {
        return std::nullopt;
    }

    // Cache hit rate should be very high since there could be only few pinyin
    // matches, so we can use the cache to avoid repeated computation.
    if (auto it = cache.find(PinyinCacheLookupKey{pinyin, candidatePinyin});
        it != cache.end()) {
        return it->second;
    }

    libime::MatchedPinyinSyllablesWithFuzzyFlags syls;
    syls = context.useShuangpin()
               ? libime::PinyinEncoder::shuangpinToSyllablesWithFuzzyFlags(
                     pinyin, *context.ime()->shuangpinProfile(),
                     context.ime()->fuzzyFlags())
               : libime::PinyinEncoder::stringToSyllablesWithFuzzyFlags(
                     pinyin, context.ime()->correctionProfile().get(),
                     context.ime()->fuzzyFlags());
    std::optional<libime::PinyinSyllable> syl;

    if (!syls.empty() && !syls.front().second.empty()) {
        auto candidateInitial =
            static_cast<libime::PinyinInitial>(candidatePinyin[0]);
        auto candidateFinal =
            static_cast<libime::PinyinFinal>(candidatePinyin[1]);

        for (const auto &initial : syls) {
            for (const auto &[final, fuzzy] : initial.second) {
                if (candidateInitial == initial.first) {
                    if (candidateFinal == final ||
                        (final == libime::PinyinFinal::Invalid && !syl)) {
                        syl.emplace(initial.first, final);
                    }
                }
            }
        }
    }

    cache.try_emplace(
        PinyinCacheKey{std::string(pinyin), std::string(candidatePinyin)}, syl);

    return syl;
}

bool isSinglePinyin(const libime::PinyinContext &context, size_t idx) {
    if (idx >= context.candidatesToCursor().size()) {
        return false;
    }
    const auto &result = context.candidatesToCursor()[idx];
    size_t totalSize = 0;
    for (const auto &node : result.sentence()) {
        totalSize +=
            node->as<libime::PinyinLatticeNode>().encodedPinyin().size();
        if (totalSize > 2) {
            return false;
        }
    }
    return totalSize == 2;
}

} // namespace

PinyinPredictCandidateWord::PinyinPredictCandidateWord(PinyinEngine *engine,
                                                       std::string word)
    : CandidateWord(Text(word)), engine_(engine), word_(std::move(word)) {}

void PinyinPredictCandidateWord::select(InputContext *inputContext) const {
    inputContext->commitString(word_);
    auto *state = inputContext->propertyFor(&engine_->factory());
    if (!state->predictWords_) {
        state->predictWords_.emplace();
    }
    auto &predictWords = *state->predictWords_;
    predictWords.push_back({word_, ""});
    // Max history size.
    constexpr size_t maxHistorySize = 5;
    if (predictWords.size() > maxHistorySize) {
        predictWords.erase(predictWords.begin(), predictWords.begin() +
                                                     predictWords.size() -
                                                     maxHistorySize);
    }
    engine_->updatePredict(inputContext);
}

PinyinPredictDictCandidateWord::PinyinPredictDictCandidateWord(
    PinyinEngine *engine, std::string word)
    : CandidateWord(Text(word)), engine_(engine), word_(std::move(word)) {}

void PinyinPredictDictCandidateWord::select(InputContext *inputContext) const {
    inputContext->commitString(word_);
    auto *state = inputContext->propertyFor(&engine_->factory());
    if (!state->predictWords_) {
        state->predictWords_.emplace();
    }
    // Append to last word, instead of push back.
    if (!state->predictWords_->empty()) {
        state->predictWords_->back().first.append(word_);
        state->predictWords_->back().second.clear();
    }
    engine_->updatePredict(inputContext);
}

InsertableAsCustomPhraseInterface::~InsertableAsCustomPhraseInterface() =
    default;

PinyinCandidateIndexInterface::~PinyinCandidateIndexInterface() = default;

PinyinAbstractCandidateWord::PinyinAbstractCandidateWord(size_t selectLength,
                                                         CandidateOrder order)
    : selectLength_(selectLength), order_(std::move(order)) {}

PinyinAbstractCandidateWord::~PinyinAbstractCandidateWord() = default;

StrokeCandidateWord::StrokeCandidateWord(PinyinEngine *engine, std::string hz,
                                         const std::string &py,
                                         size_t selectLength,
                                         CandidateOrder order)
    : PinyinAbstractCandidateWord(selectLength, order), engine_(engine),
      hz_(std::move(hz)) {
    setText(Text(hz_));
    if (!py.empty()) {
        setComment(Text(std::format("({})", py)));
    }
}

void StrokeCandidateWord::select(InputContext *inputContext) const {
    inputContext->commitString(hz_);
    engine_->doReset(inputContext);
}

CustomPhraseCandidateWord::CustomPhraseCandidateWord(
    PinyinEngine *engine, size_t selectLength, CandidateOrder order,
    std::string value, std::string customPhraseString)
    : PinyinAbstractCandidateWord(selectLength, order), engine_(engine),
      customPhraseString_(std::move(customPhraseString)) {
    setText(Text(std::move(value)));
}

void CustomPhraseCandidateWord::select(InputContext *inputContext) const {
    auto *state = inputContext->propertyFor(&engine_->factory());
    auto &context = state->context_;
    context.selectCustom(selectLength_, text().toString());
    engine_->updateUI(inputContext);
}

PinyinPunctuationCandidateWord::PinyinPunctuationCandidateWord(
    const PinyinEngine *engine, std::string word, bool isHalf)
    : engine_(engine), word_(std::move(word)) {
    setText(Text(word_));
    if (isHalf) {
        setComment(Text(_("(Half)")));
    }
}

void PinyinPunctuationCandidateWord::select(InputContext *inputContext) const {
    commitPunctuationCandidate(engine_->instance(), inputContext, word_);
    engine_->doReset(inputContext);
}

ForgetCandidateWord::ForgetCandidateWord(PinyinEngine *engine, Text text,
                                         size_t index)
    : engine_(engine), index_(index) {
    setText(std::move(text));
}

void ForgetCandidateWord::select(InputContext *inputContext) const {
    engine_->forgetCandidate(inputContext, index_);
}

LuaCandidateWord::LuaCandidateWord(PinyinEngine *engine, size_t selectLength,
                                   std::string word)
    : engine_(engine), selectLength_(selectLength), word_(std::move(word)) {
    setText(Text(word_));
}

void LuaCandidateWord::select(InputContext *inputContext) const {
    auto *state = inputContext->propertyFor(&engine_->factory());
    auto segmentLength =
        state->context_.size() - state->context_.selectedLength();
    segmentLength = std::min(segmentLength, selectLength_);
    state->context_.selectCustom(segmentLength, word_);
    engine_->updateUI(inputContext);
}

SymbolCandidateWord::SymbolCandidateWord(PinyinEngine *engine,
                                         std::string symbol,
                                         std::string encodedPinyin,
                                         size_t selectLength, bool isFull,
                                         int pinyinCandidateIndex)
    : engine_(engine), symbol_(std::move(symbol)),
      candidateSegmentLength_(selectLength), isFull_(isFull),
      encodedPinyin_(std::move(encodedPinyin)),
      pinyinCandidateIndex_(pinyinCandidateIndex) {
    setText(Text(symbol_));
}

std::string SymbolCandidateWord::customPhraseString() const {
    if (isFull_) {
        return symbol_;
    }
    return "";
}

void SymbolCandidateWord::select(InputContext *inputContext) const {
    auto *state = inputContext->propertyFor(&engine_->factory());
    auto segmentLength =
        state->context_.size() - state->context_.selectedLength();
    segmentLength = std::min(segmentLength, candidateSegmentLength_);
    state->context_.selectCustom(segmentLength, symbol_, encodedPinyin_);
    engine_->updateUI(inputContext);
}

SpellCandidateWord::SpellCandidateWord(PinyinEngine *engine, std::string word,
                                       size_t inputLength, CandidateOrder order)
    : PinyinAbstractCandidateWord(inputLength, order), engine_(engine),
      word_(std::move(word)) {
    setText(Text(word_));
}

void SpellCandidateWord::select(InputContext *inputContext) const {
    auto *state = inputContext->propertyFor(&engine_->factory());
    auto &context = state->context_;
    context.selectCustom(selectLength_, word_);
    engine_->updateUI(inputContext);
}

MixedCandidateWord::MixedCandidateWord(
    PinyinEngine *engine, std::string composed, size_t inputLength,
    std::string raw, CandidateOrder order,
    std::unique_ptr<pinyin::UnifiedCandidate> candidate)
    : PinyinAbstractCandidateWord(inputLength, order), engine_(engine),
      composed_(std::move(composed)), raw_(std::move(raw)),
      candidate_(std::move(candidate)) {
    setText(Text(composed_));
}

MixedCandidateWord::~MixedCandidateWord() = default;

void MixedCandidateWord::select(InputContext *inputContext) const {
    if (candidate_) {
        engine_->noteMixedEnglishSelection(*candidate_, raw_, inputContext,
                                           candidate_->segments.size());
    }
    auto *state = inputContext->propertyFor(&engine_->factory());
    auto &context = state->context_;
    context.selectCustom(selectLength_, composed_);
    engine_->updateUI(inputContext);
}

size_t MixedCandidateWord::segmentCount() const {
    if (!candidate_) {
        return 0;
    }
    return candidate_->segments.size();
}

bool MixedCandidateWord::selectUpToSegment(size_t k,
                                           InputContext *inputContext) const {
    if (!candidate_ || k == 0 || k >= candidate_->segments.size()) {
        return false;
    }
    const auto txns = pinyin::MixedEngine::planCommit(*candidate_);
    if (txns.empty()) {
        return false;
    }
    // Compute the frozen raw prefix by summing transaction spans up to the
    // k-th segment boundary. planCommit emits one transaction per arc, so
    // `k` segments corresponds to the first k transactions.
    std::size_t rawLen = 0;
    std::string prefix;
    for (size_t i = 0; i < k && i < txns.size(); ++i) {
        const auto &t = txns[i];
        if (t.rawEnd < rawLen) {
            return false; // malformed tiling
        }
        rawLen = t.rawEnd;
        prefix += t.output;
    }
    if (rawLen == 0 || prefix.empty()) {
        return false;
    }
    auto *state = inputContext->propertyFor(&engine_->factory());
    auto &context = state->context_;
    if (rawLen > context.size() - context.selectedLength()) {
        return false; // beyond current raw suffix
    }
    // The frozen prefix is a confirmed selection just like a full commit:
    // train the English frontier for the first k segments only.
    engine_->noteMixedEnglishSelection(*candidate_, raw_, inputContext, k);
    // selectCustom consumes `rawLen` raw bytes from the pending suffix and
    // injects `prefix` as a custom selection; the remaining raw range stays
    // active for continued decoding on the next keystroke.
    context.selectCustom(rawLen, prefix);
    engine_->updateUI(inputContext);
    return true;
}

PinyinCandidateWord::PinyinCandidateWord(PinyinEngine *engine,
                                         InputContext *inputContext, Text text,
                                         size_t selectLength, size_t idx,
                                         CandidateOrder order)
    : PinyinAbstractCandidateWord(selectLength, order), engine_(engine),
      inputContext_(inputContext), idx_(idx) {
    setText(std::move(text));
}

void PinyinCandidateWord::select(InputContext *inputContext) const {
    if (inputContext != inputContext_) {
        return;
    }
    auto *state = inputContext->propertyFor(&engine_->factory());
    auto &context = state->context_;
    if (idx_ >= context.candidatesToCursor().size()) {
        return;
    }
    context.selectCandidatesToCursor(idx_);
    engine_->updateUI(inputContext);
}

std::string PinyinCandidateWord::customPhraseString() const {
    auto *state = inputContext_->propertyFor(&engine_->factory());
    auto &context = state->context_;
    if (idx_ >= context.candidatesToCursor().size()) {
        return "";
    }
    const auto candidatePyLength =
        context.candidatesToCursor()[idx_].sentence().back()->to()->index();
    const auto selectedLength = state->context_.selectedLength();
    const auto currentSearch = (state->context_.cursor() == selectedLength)
                                   ? state->context_.size()
                                   : state->context_.cursor();
    if (currentSearch == candidatePyLength + selectedLength) {
        return text().toString();
    }
    return "";
}

void PinyinCandidateWord::setPinyinInComment() {
    auto *state = inputContext_->propertyFor(&engine_->factory());
    auto &context = state->context_;
    if (idx_ >= context.candidatesToCursor().size()) {
        return;
    }
    const auto &result = context.candidatesToCursor()[idx_];
    auto fullPinyin = context.candidateFullPinyin(result);
    if (!fullPinyin.empty()) {
        setComment(Text(std::format("({})", fullPinyin)));
    }
}

CustomCloudPinyinCandidateWord::CustomCloudPinyinCandidateWord(
    PinyinEngine *engine, const std::string &pinyin,
    const std::string &selectedSentence, InputContext *inputContext,
    CloudPinyinSelectedCallback callback, CandidateOrder order)
    : CloudPinyinCandidateWord(engine->cloudpinyin(), pinyin, selectedSentence,
                               *engine->config().keepCloudPinyinPlaceHolder,
                               inputContext, std::move(callback)),
      PinyinAbstractCandidateWord(pinyin.size(), order) {
    if (filled() || !*engine->config().cloudPinyinAnimation) {
        return;
    }
    setText(Text(std::string(ProgerssString[tick_])));
    // This should be high accuracy since it's per 120ms.
    timeEvent_ = engine->instance()->eventLoop().addTimeEvent(
        CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + TickPeriod, 1000,
        [this, ref = this->watch()](EventSourceTime *, uint64_t time) {
            if (!ref.isValid()) {
                return true;
            }
            if (filled()) {
                timeEvent_.reset();
                return true;
            }
            tick_ = (time / TickPeriod) % ProgerssString.size();
            setText(Text(std::string(ProgerssString[tick_])));
            this->inputContext()->updateUserInterface(
                UserInterfaceComponent::InputPanel);
            timeEvent_->setTime(timeEvent_->time() + TickPeriod);
            timeEvent_->setOneShot();
            return true;
        });
}

void CustomCloudPinyinCandidateWord::select(InputContext *inputContext) const {
    if ((!filled() || word().empty()) && order() == 0) {
        auto candidateList = inputContext->inputPanel().candidateList();
        for (int i = 0; i < candidateList->size(); i++) {
            if (&candidateList->candidate(i) != this) {
                candidateList->candidate(i).select(inputContext);
                return;
            }
        }
    }
    CloudPinyinCandidateWord::select(inputContext);
}

enum { PINYIN_FORGET, PINYIN_CUSTOMPHRASE, PINYIN_DELETE_CUSTOMPHRASE };

PinyinActionableCandidateList::PinyinActionableCandidateList(
    PinyinEngine *engine, InputContext *inputContext)
    : engine_(engine), inputContext_(inputContext) {}

bool PinyinActionableCandidateList::hasAction(
    const CandidateWord &candidate) const {
    return isPinyinCandidate(candidate) ||
           canBeInsertedAsCustomPhrase(candidate);
}

std::vector<CandidateAction> PinyinActionableCandidateList::candidateActions(
    const CandidateWord &candidate) const {
    std::vector<CandidateAction> result;
    if (isPinyinCandidate(candidate)) {
        CandidateAction action;
        action.setId(PINYIN_FORGET);
        action.setText(_("Forget candidate"));
        result.push_back(std::move(action));
    }
    // If it's not custom phrase, or order is not at the top.
    const auto *customPhrase =
        dynamic_cast<const PinyinAbstractCandidateWord *>(&candidate);
    if (canBeInsertedAsCustomPhrase(candidate) &&
        (!customPhrase || !customPhrase->isCustomPhrase() ||
         customPhrase->order() != 0)) {
        CandidateAction action;
        action.setId(PINYIN_CUSTOMPHRASE);
        action.setText(_("Pin to top as custom phrase"));
        result.push_back(std::move(action));
    }
    if (isCustomPhrase(candidate)) {
        CandidateAction action;
        action.setId(PINYIN_DELETE_CUSTOMPHRASE);
        action.setText(_("Delete from custom phrase"));
        result.push_back(std::move(action));
    }

    return result;
}

void PinyinActionableCandidateList::triggerAction(
    const CandidateWord &candidate, int id) {
    switch (id) {
    case PINYIN_FORGET: {
        if (const auto *pinyinCandidate =
                dynamic_cast<const PinyinCandidateWord *>(&candidate)) {
            engine_->forgetCandidate(inputContext_,
                                     pinyinCandidate->candidateIndex());
        }
    } break;
    case PINYIN_CUSTOMPHRASE: {
        if (const auto *insertable =
                dynamic_cast<const InsertableAsCustomPhraseInterface *>(
                    &candidate)) {
            auto customPhraseString = insertable->customPhraseString();
            if (!customPhraseString.empty()) {
                engine_->pinCustomPhrase(inputContext_, customPhraseString);
            }
        }
    } break;
    case PINYIN_DELETE_CUSTOMPHRASE: {
        if (const auto *customPhrase =
                dynamic_cast<const PinyinAbstractCandidateWord *>(&candidate);
            customPhrase && customPhrase->isCustomPhrase()) {
            if (const auto *insertable =
                    dynamic_cast<const InsertableAsCustomPhraseInterface *>(
                        &candidate)) {
                auto customPhraseString = insertable->customPhraseString();
                if (!customPhraseString.empty()) {
                    engine_->deleteCustomPhrase(inputContext_,
                                                customPhraseString);
                }
            }
        }
    } break;
    default:
        break;
    }
}

PinyinTabbedCandidateList::PinyinTabbedCandidateList(
    PinyinEngine *engine, InputContext *inputContext,
    CommonCandidateList *candidateList)
    : engine_(engine), inputContext_(inputContext),
      candidateList_(candidateList) {}

std::span<const CandidateAction> PinyinTabbedCandidateList::tabActions() {
    if (auxiliaryFilterMode_ == AuxiliaryFilterMode::Stroke) {
        return strokeActions_;
    }
    if (auxiliaryFilterMode_ == AuxiliaryFilterMode::MoQi) {
        return moqiActions_;
    }
    if (!actions_) {
        buildTabActions();
    }
    return *actions_;
}

void PinyinTabbedCandidateList::buildTabActions() {
    if (actions_) {
        return;
    }
    std::vector<CandidateAction> actions;
    actionIdToCandidates_.clear();

    auto *state = inputContext_->propertyFor(&engine_->factory());
    auto &context = state->context_;
    auto selectedLen = context.selectedLength();
    std::string_view fullInput = context.userInput();

    std::map<std::tuple<std::string, std::optional<libime::PinyinSyllable>>,
             int, std::less<>>
        syllableToId;

    if (!candidateList_) {
        actions_ = std::move(actions);
        return;
    }

    PinyinCache cache;

    for (size_t i = 0; i < candidateList_->originSize(); i++) {
        const auto *candidate = &candidateList_->originCandidate(i);
        const auto *pinyinCandidate =
            dynamic_cast<const PinyinCandidateWord *>(candidate);
        if (!pinyinCandidate || !pinyinCandidate->isPinyinCandidate()) {
            continue;
        }
        if (static_cast<size_t>(pinyinCandidate->candidateIndex()) >=
            context.candidatesToCursor().size()) {
            continue;
        }
        const auto &result =
            context.candidatesToCursor()[pinyinCandidate->candidateIndex()];
        const auto &sentence = result.sentence();
        if (sentence.empty()) {
            continue;
        }
        const auto &path = sentence[0]->path();
        if (path.size() < 2) {
            continue;
        }
        std::string_view syllable;
        for (size_t i = 1; i < path.size(); i++) {
            auto start = selectedLen + path[i - 1]->index();
            auto n = path[i]->index() - path[i - 1]->index();
            auto segment = fullInput.substr(start, n);
            if (!segment.starts_with('\'')) {
                syllable = segment;
                break;
            }
        }
        if (syllable.empty()) {
            continue;
        }
        auto actualPinyin = bestMatchPinyin(
            syllable,
            std::string_view(
                sentence[0]->as<libime::PinyinLatticeNode>().encodedPinyin())
                .substr(0, 2),
            context, cache);

        auto it = syllableToId.find(std::tuple{syllable, actualPinyin});
        if (it == syllableToId.end()) {
            it = syllableToId
                     .emplace(std::make_tuple(syllable, actualPinyin),
                              actions.size())
                     .first;
            CandidateAction action;
            action.setId(actions.size());
            action.setText(
                actualPinyin
                    ? libime::PinyinEncoder::initialFinalToPinyinString(
                          actualPinyin->initial(), actualPinyin->final())
                    : std::string(syllable));
            action.setCheckable(true);
            action.setChecked(checkedPinyinActionId_ == action.id());
            actions.push_back(std::move(action));
            actionIdToCandidates_.emplace_back();
        }
        actionIdToCandidates_[it->second].insert(
            pinyinCandidate->candidateIndex());
    }

    CandidateAction separator;
    separator.setId(SEPARATOR_ACTION);
    separator.setSeparator(true);
    actions.push_back(separator);

    CandidateAction action;
    action.setId(SINGLE_ACTION);
    action.setText("单字");
    action.setCheckable(true);
    action.setChecked(checkedSingleAction_);
    actions.push_back(std::move(action));

    actions.push_back(std::move(separator));

    switch (*engine_->config().auxiliaryFilter) {
    case AuxiliaryFilter::Stroke: {
        CandidateAction stroke;
        stroke.setId(STROKE_ACTION);
        stroke.setText("笔画");
        actions.push_back(std::move(stroke));
        break;
    }
    case AuxiliaryFilter::MoQi: {
        CandidateAction moqi;
        moqi.setId(MOQI_ACTION);
        moqi.setText("墨奇");
        actions.push_back(std::move(moqi));
        break;
    }
    case AuxiliaryFilter::Disabled:
        break;
    }

    actions_ = std::move(actions);

    strokeActions_.clear();
    strokeActions_.emplace_back();
    strokeActions_.back().setId(STROKE_SUB_ACTION_H);
    strokeActions_.back().setText("一");
    strokeActions_.emplace_back();
    strokeActions_.back().setId(STROKE_SUB_ACTION_S);
    strokeActions_.back().setText("丨");
    strokeActions_.emplace_back();
    strokeActions_.back().setId(STROKE_SUB_ACTION_P);
    strokeActions_.back().setText("ノ");
    strokeActions_.emplace_back();
    strokeActions_.back().setId(STROKE_SUB_ACTION_N);
    strokeActions_.back().setText("㇏");
    strokeActions_.emplace_back();
    strokeActions_.back().setId(STROKE_SUB_ACTION_Z);
    strokeActions_.back().setText("𠃍");
    strokeActions_.emplace_back();
    strokeActions_.back().setId(SEPARATOR_ACTION);
    strokeActions_.back().setSeparator(true);
    strokeActions_.emplace_back();
    strokeActions_.back().setId(STROKE_SUB_ACTION_RETURN);
    strokeActions_.back().setText("返回");

    moqiActions_.clear();
    for (char code = 'a'; code <= 'z'; ++code) {
        moqiActions_.emplace_back();
        moqiActions_.back().setId(MOQI_SUB_ACTION_A - (code - 'a'));
        moqiActions_.back().setText(std::string(1, code));
    }
    moqiActions_.emplace_back();
    moqiActions_.back().setId(SEPARATOR_ACTION);
    moqiActions_.back().setSeparator(true);
    moqiActions_.emplace_back();
    moqiActions_.back().setId(MOQI_SUB_ACTION_RETURN);
    moqiActions_.back().setText("返回");
}

void PinyinTabbedCandidateList::triggerTabAction(int id) {

    auto currentCandidateList = inputContext_->inputPanel().candidateList();
    if (!currentCandidateList || currentCandidateList.get() != candidateList_) {
        return;
    }

    if (inAuxiliaryFilterMode()) {
        triggerAuxiliaryFilterAction(id);
    } else {
        triggerMainAction(id);
    }
}

void PinyinTabbedCandidateList::triggerAuxiliaryFilterAction(int id) {
    assert(inAuxiliaryFilterMode());

    if (auxiliaryFilterMode_ == AuxiliaryFilterMode::Stroke) {
        switch (id) {
        case STROKE_SUB_ACTION_H:
        case STROKE_SUB_ACTION_S:
        case STROKE_SUB_ACTION_P:
        case STROKE_SUB_ACTION_N:
        case STROKE_SUB_ACTION_Z:
            pushAuxiliaryFilter(STROKE_SUB_ACTION_H - id + '1');
            break;
        case STROKE_SUB_ACTION_RETURN:
            resetAuxiliaryFilterMode();
            break;
        default:
            return;
        }
        return;
    }

    if (auxiliaryFilterMode_ == AuxiliaryFilterMode::MoQi) {
        if (id <= MOQI_SUB_ACTION_A && id > MOQI_SUB_ACTION_RETURN) {
            pushAuxiliaryFilter(MOQI_SUB_ACTION_A - id + 'a');
        } else if (id == MOQI_SUB_ACTION_RETURN) {
            resetAuxiliaryFilterMode();
        }
    }
}

void PinyinTabbedCandidateList::pushAuxiliaryFilter(char code) {
    if (auxiliaryFilterMode_ == AuxiliaryFilterMode::MoQi &&
        auxiliaryFilterBuffer_.size() >= 2) {
        return;
    }
    auxiliaryFilterBuffer_.type(code);
    engine_->updateFilter(inputContext_);
}

bool PinyinTabbedCandidateList::popAuxiliaryFilter() {
    if (auxiliaryFilterBuffer_.backspace()) {
        engine_->updateFilter(inputContext_);
        return true;
    }
    return false;
}

std::optional<int> PinyinTabbedCandidateList::idToActionIndex(int id) const {
    assert(actions_.has_value() && actions_->size() >= 2);
    if (id < 0) {
        if (id == SINGLE_ACTION) {
            return actionIdToCandidates_.size() + 1;
        }
    } else if (id >= 0 && id < static_cast<int>(actionIdToCandidates_.size())) {
        return id;
    }
    return std::nullopt;
}

void PinyinTabbedCandidateList::triggerMainAction(int id) {
    if (!actions_) {
        return;
    }
    std::optional<int> checkableActionIndex;
    // negative id is special action.
    if (id == STROKE_ACTION) {
        setAuxiliaryFilterMode(AuxiliaryFilterMode::Stroke);
    } else if (id == MOQI_ACTION) {
        setAuxiliaryFilterMode(AuxiliaryFilterMode::MoQi);
    } else if (checkableActionIndex = idToActionIndex(id);
               !checkableActionIndex) {
        return;
    }

    // If triggered action is checkable, update the action checked state
    // correspondingly.
    if (checkableActionIndex) {
        if (id == SINGLE_ACTION) {
            checkedSingleAction_ = !checkedSingleAction_;
            (*actions_)[*checkableActionIndex].setChecked(checkedSingleAction_);
        } else {
            if (checkedPinyinActionId_) {
                if (auto oldIndex = idToActionIndex(*checkedPinyinActionId_)) {
                    (*actions_)[*oldIndex].setChecked(false);
                }
            }

            if (checkedPinyinActionId_ == id) {
                // If the same action is triggered, uncheck it.
                checkedPinyinActionId_.reset();
            } else {
                checkedPinyinActionId_ = id;
                (*actions_)[*checkableActionIndex].setChecked(true);
            }
        }
    }
    engine_->updateFilter(inputContext_);
}

bool PinyinTabbedCandidateList::filterByCheckedAction(
    const CandidateWord &candidate) const {
    if (!checked()) {
        return true;
    }

    const auto *pinyinCandidate =
        dynamic_cast<const PinyinCandidateIndexInterface *>(&candidate);
    if (!pinyinCandidate) {
        return false;
    }

    if (checkedSingleAction_) {
        auto *state = inputContext_->propertyFor(&engine_->factory());
        auto &context = state->context_;
        if (!isSinglePinyin(context, pinyinCandidate->candidateIndex())) {
            return false;
        }
    }

    if (checkedPinyinActionId_) {
        const auto id = checkedPinyinActionId_.value();
        if (id < 0 || id >= static_cast<int>(actionIdToCandidates_.size())) {
            return false;
        }
        const auto &candidateSet = actionIdToCandidates_[id];
        if (!candidateSet.contains(pinyinCandidate->candidateIndex())) {
            return false;
        }
    }

    return true;
}

bool PinyinTabbedCandidateList::filterByStroke(
    const CandidateWord &candidate) const {
    if (!engine_->pinyinhelper()) {
        return true;
    }

    if (auxiliaryFilterMode_ != AuxiliaryFilterMode::Stroke ||
        auxiliaryFilterBuffer_.empty()) {
        return true;
    }

    // For stroke candidates, skip if we are doing stroke filter.
    if (dynamic_cast<const StrokeCandidateWord *>(&candidate)) {
        return false;
    }

    auto str = candidate.text().toStringForCommit();
    if (auto length = utf8::lengthValidated(str);
        length != utf8::INVALID_LENGTH && length >= 1) {
        auto charRange = utf8::MakeUTF8CharRange(str);
        for (auto iter = std::begin(charRange), end = std::end(charRange);
             iter != end; ++iter) {
            std::string chr(iter.charRange().first, iter.charRange().second);
            auto stroke = engine_->pinyinhelper()
                              ->call<IPinyinHelper::reverseLookupStroke>(chr);
            // The auxiliary filter matches the composition frontier. The
            // first character without a stroke mapping (English surface,
            // digit, punctuation) ends the matchable run: a mixed candidate
            // can never skip past the English frontier to match later Han,
            // and an English-frontier candidate has no matchable run at all.
            // Pure-Han candidates keep the original any-character match.
            if (stroke.empty()) {
                break;
            }
            if (stroke.starts_with(auxiliaryFilterBuffer_.userInput())) {
                return true;
            }
        }
    }
    return false;
}

bool PinyinTabbedCandidateList::filterByMoQi(
    const CandidateWord &candidate) const {
    if (!engine_->pinyinhelper() ||
        auxiliaryFilterMode_ != AuxiliaryFilterMode::MoQi ||
        auxiliaryFilterBuffer_.empty()) {
        return true;
    }

    // Only the first character after the selection frontier is constrained: a
    // candidate is kept when that character's MoQi code starts with the
    // buffer. Except for stroke candidates, which belong to the other filter,
    // no candidate type is exempt, so prediction, cloud and non-Chinese
    // candidates follow the same rule and are dropped when their first
    // character carries no matching code.
    if (dynamic_cast<const StrokeCandidateWord *>(&candidate)) {
        return false;
    }

    auto str = candidate.text().toStringForCommit();
    auto length = utf8::lengthValidated(str);
    if (length == utf8::INVALID_LENGTH || length < 1) {
        return false;
    }

    auto charRange = utf8::MakeUTF8CharRange(str);
    auto iter = std::begin(charRange);
    std::string chr(iter.charRange().first, iter.charRange().second);
    auto code =
        engine_->pinyinhelper()->call<IPinyinHelper::reverseLookupMoQi>(chr);
    return code.starts_with(auxiliaryFilterBuffer_.userInput());
}

bool PinyinTabbedCandidateList::filter(const CandidateWord &candidate) const {
    return filterByCheckedAction(candidate) && filterByStroke(candidate) &&
           filterByMoQi(candidate);
}

void PinyinTabbedCandidateList::setAuxiliaryFilterMode(
    AuxiliaryFilterMode mode) {
    auxiliaryFilterBuffer_.clear();
    auxiliaryFilterMode_ = mode;
    // Every entry and exit point of filtering passes through here, so the
    // session flag is maintained in this one place: a MoQi session outlives
    // the candidate-list rebuilds that partial selections cause, while Stroke
    // and mode changes do not start or keep one.
    inputContext_->propertyFor(&engine_->factory())->moqiFilterSession_ =
        mode == AuxiliaryFilterMode::MoQi;
    engine_->updateFilter(inputContext_);
}

void PinyinTabbedCandidateList::resetAuxiliaryFilterMode() {
    auxiliaryFilterBuffer_.clear();
    auxiliaryFilterMode_ = AuxiliaryFilterMode::None;
    inputContext_->propertyFor(&engine_->factory())->moqiFilterSession_ = false;
    engine_->updateFilter(inputContext_);
}

} // namespace fcitx
