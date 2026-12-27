// SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include "punctuation_public.h"
#include <fcitx-utils/capabilityflags.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/instance.h>
#include <string>

namespace fcitx {

inline std::string candidateClosingMark(Instance *instance,
                                        const std::string &word) {
    auto *module = instance->addonManager().addon("punctuation");
    return module ? module->call<IPunctuation::closingMark>(word)
                  : std::string();
}

// A following key normally also goes to the application. Do not insert a
// space inside a pair when Space itself selected the highlighted mark.
template <typename Candidate>
bool selectsPairWithSpace(Instance *instance, const CandidateWord &word,
                          const Key &key) {
    if (!key.check(FcitxKey_space) && !key.check(FcitxKey_KP_Space)) {
        return false;
    }
    const auto *candidate = dynamic_cast<const Candidate *>(&word);
    return candidate &&
           !candidateClosingMark(instance, candidate->word()).empty();
}

// Both marks are single code points. Match the engine's key path for
// frontends that need a forwarded Left instead of a cursor position.
inline void commitPunctuationCandidate(Instance *instance, InputContext *ic,
                                       const std::string &word) {
    auto close = candidateClosingMark(instance, word);
    if (close.empty()) {
        ic->commitString(word);
    } else if (ic->capabilityFlags().test(
                   CapabilityFlag::CommitStringWithCursor)) {
        ic->commitStringWithCursor(word + close, 1);
    } else {
        ic->commitString(word + close);
        ic->forwardKey(Key(FcitxKey_Left));
    }
}

} // namespace fcitx
