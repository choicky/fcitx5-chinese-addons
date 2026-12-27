// SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include <fcitx/addoninstance.h>
#include <string>
#include <vector>

namespace fcitx {

struct PinyinUserWord {
    std::string reading;
    std::string word;
    float cost;
};

enum class PinyinUserWordResult {
    Ok,
    Busy,
    InvalidReading,
    InvalidWord,
    AlreadyExists,
    NotFound,
    DictionarySaveFailed,
    HistorySaveFailed,
    RollbackFailed,
    InternalError,
};

struct PinyinUserWordList {
    PinyinUserWordResult result;
    std::vector<PinyinUserWord> words;
};
} // namespace fcitx

/// Call on the engine thread. Returns an owned snapshot of just the live
/// user dictionary, or InternalError with no partial results. Safe while busy.
FCITX_ADDON_DECLARE_FUNCTION(PinyinEngine, listUserWords,
                             fcitx::PinyinUserWordList())

/// All edits run on the engine thread.
/// A composition, preedit or non-prediction candidate returns Busy, while
/// predictions alone remain selectable and do not block edits.
/// Supply 1..35 full lowercase LibIME syllables separated by apostrophes
/// (also for Shuangpin), and 1..128 UTF-8 characters without ASCII controls.
/// Use v or ü for the umlaut. LibIME's equivalent spellings (such as lue
/// and lve) identify one pair. Listed readings use the canonical spelling
/// and can be submitted unchanged.
/// Counts need not match. InvalidReading and InvalidWord distinguish bad input.
/// Ok means both files were saved. A failed save keeps the live state and
/// restores the previous files. RollbackFailed signals a separate I/O failure
/// restoring the dictionary. InternalError means preparation failed.
///
/// Add at cost zero. An existing user pair returns AlreadyExists unchanged.
FCITX_ADDON_DECLARE_FUNCTION(
    PinyinEngine, addUserWord,
    fcitx::PinyinUserWordResult(const std::string &reading,
                                const std::string &word))

/// Remove this user pair and history records containing it, or return NotFound.
/// Other readings are not forgotten. System entries are never removed.
FCITX_ADDON_DECLARE_FUNCTION(
    PinyinEngine, removeUserWord,
    fcitx::PinyinUserWordResult(const std::string &reading,
                                const std::string &word))

/// Move an existing pair (otherwise NotFound), keeping its cost. An occupied
/// destination, including the same pair, returns AlreadyExists. History for
/// the old reading is forgotten and never transferred to the new reading.
FCITX_ADDON_DECLARE_FUNCTION(
    PinyinEngine, changeUserWordReading,
    fcitx::PinyinUserWordResult(const std::string &reading,
                                const std::string &word,
                                const std::string &newReading))
