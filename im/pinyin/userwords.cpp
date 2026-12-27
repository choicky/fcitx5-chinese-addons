// SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
#include "pinyin.h"
#include "pinyincandidate.h"
#include <algorithm>
#include <fcitx-utils/fdstreambuf.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx-utils/stringutils.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputpanel.h>
#include <filesystem>
#include <libime/core/userlanguagemodel.h>
#include <libime/pinyin/pinyindictionary.h>
#include <libime/pinyin/pinyinencoder.h>
#include <sstream>
#include <stdexcept>
#include <utility>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace fcitx {
namespace {
using Result = PinyinUserWordResult;
using Dictionary = libime::PinyinDictionary;
using Encoder = libime::PinyinEncoder;
constexpr auto user = Dictionary::UserDict;
constexpr int maxSyllables = 35;
constexpr size_t maxCharacters = 128;
namespace fsys = std::filesystem;

// Both prediction classes own their text. Check every page in case another
// component replaced or extended the list while prediction was active.
bool predictionsOnly(const CandidateList &list) {
    const auto *bulk = list.toBulk();
    const int count = bulk ? bulk->totalSize() : 0;
    for (int i = 0; i < count; ++i) {
        const auto &word = bulk->candidateFromAll(i);
        if (!dynamic_cast<const PinyinPredictCandidateWord *>(&word) &&
            !dynamic_cast<const PinyinPredictDictCandidateWord *>(&word)) {
            return false;
        }
    }
    return count > 0;
}

bool idle(PinyinEngine &engine) {
    return engine.instance()->inputContextManager().foreach(
        [&](InputContext *ic) {
            const auto &panel = ic->inputPanel();
            const auto list = panel.candidateList();
            const auto *state = ic->propertyFor(&engine.factory());
            return state->context_.empty() && panel.preedit().empty() &&
                   panel.clientPreedit().empty() &&
                   (!list || list->empty() ||
                    (state->predictWords_ && predictionsOnly(*list)));
        });
}

struct Reading {
    std::string spelling;
    std::string code;
};

Reading encode(const std::string &reading) {
    if (reading.empty() || reading.size() > maxSyllables * 7 ||
        reading.front() == '\'' || reading.back() == '\'' ||
        reading.find("''") != std::string::npos ||
        std::count(reading.begin(), reading.end(), '\'') >= maxSyllables) {
        return {};
    }
    try {
        auto bytes = Encoder::encodeFullPinyinWithFlags(
            stringutils::replaceAll(reading, "ü", "v"),
            libime::PinyinFuzzyFlag::VE_UE);
        // Use the spelling that listUserWords returns for all dictionary calls.
        return {Encoder::decodeFullPinyin(bytes.data(), bytes.size()),
                std::string(bytes.begin(), bytes.end())};
    } catch (const std::invalid_argument &) {
        return {};
    }
}

// Keep the pinned LibIME trie layout local to this adapter. lookupWord
// returns raw bits rather than the float cost at this revision.
constexpr char separator = '!';

template <class Write>
bool save(const fsys::path &path, Write write) {
    try {
        return StandardPaths::global().safeSave(
            StandardPathsType::PkgData, path, [&](int fd) {
                try {
                    OFDStreamBuf buffer(fd);
                    std::ostream out(&buffer);
                    write(out);
                // safeSave does not propagate its own sync result.
#ifdef _WIN32
                    return out.flush() && _commit(fd) == 0;
#else
                    return out.flush() && fsync(fd) == 0;
#endif
                } catch (...) {
                    return false;
                }
            });
    } catch (...) {
        return false;
    }
}

// One engine writer. Keep the actual prior file (which may lag live learning)
// only for the duration of the two replacements. This handles reported I/O
// failures, not a process or machine crash between renames.
Result persist(Dictionary &dict, libime::HistoryBigram &history) {
    const auto &root =
        StandardPaths::global().userDirectory(StandardPathsType::PkgData);
    if (root.empty()) {
        return Result::DictionarySaveFailed;
    }
    const auto dir = root / "pinyin";
    const auto file = dir / "user.dict";
    const auto backup = dir / "user.dict.rollback";
    const auto hist = dir / "user.history";
    std::error_code ec;
    auto status = fsys::symlink_status(file, ec);
    const bool hadFile = fsys::is_regular_file(status);
    if (!hadFile && status.type() != fsys::file_type::not_found) {
        return Result::DictionarySaveFailed;
    }
    // A rollback file belongs to one attempt. After restart we loaded the
    // canonical file, and after a failed restore we still have the live trie.
    const auto prior = fsys::symlink_status(backup, ec);
    if (prior.type() != fsys::file_type::not_found &&
        (!fsys::is_regular_file(prior) || !fsys::remove(backup, ec))) {
        return Result::DictionarySaveFailed;
    }
    if (hadFile && !fsys::copy_file(file, backup, ec)) {
        // A short copy can leave a partial rollback file.
        if (ec != std::errc::file_exists) {
            fsys::remove(backup, ec);
        }
        return Result::DictionarySaveFailed;
    }
    if (!save(file, [&](auto &out) {
            dict.save(user, out, libime::PinyinDictFormat::Binary);
        })) {
        if (hadFile) {
            fsys::remove(backup, ec);
        }
        return Result::DictionarySaveFailed;
    }
    if (fsys::is_symlink(fsys::symlink_status(hist, ec)) ||
        !save(hist, [&](auto &out) { history.save(out); })) {
        if (hadFile) {
            fsys::rename(backup, file, ec);
        } else {
            fsys::remove(file, ec);
        }
        return ec ? Result::RollbackFailed : Result::HistorySaveFailed;
    }
    if (hadFile) {
        fsys::remove(backup, ec);
    }
    return Result::Ok;
}

enum class Edit { Add, Remove, Change };

Result edit(PinyinEngine &engine, Edit op, const std::string &reading,
            const std::string &word, const std::string &replacement = {}) try {
    if (!idle(engine)) {
        return Result::Busy;
    }
    if (word.empty() || word.size() > maxCharacters * 4 ||
        utf8::lengthValidated(word) > maxCharacters ||
        std::any_of(word.begin(), word.end(),
                    [](unsigned char c) { return c < 32 || c == 127; })) {
        return Result::InvalidWord;
    }
    const auto source = encode(reading);
    const auto target = op == Edit::Change ? encode(replacement) : Reading{};
    if (source.code.empty() || (op == Edit::Change && target.code.empty())) {
        return Result::InvalidReading;
    }
    auto &dict = *engine.ime()->dict();
    auto &history = engine.ime()->model()->history();
    if (op != Edit::Remove &&
        dict.lookupWord(
            user, op == Edit::Add ? source.spelling : target.spelling, word)) {
        return Result::AlreadyExists;
    }
    Dictionary::TrieType::position_type pos = 0;
    const auto original =
        dict.trie(user)->traverse(source.code + separator + word, pos);
    if (op != Edit::Add && !Dictionary::TrieType::isValid(original)) {
        return Result::NotFound;
    }

    // Prepare both objects before the first write. HistoryBigram is move-only.
    Dictionary next;
    next.setTrie(user, *dict.trie(user));
    libime::HistoryBigram nextHistory;
    if (op == Edit::Add) {
        next.addWord(user, source.spelling, word);
    } else {
        if (op == Edit::Change) {
            next.addWord(user, target.spelling, word, original);
        }
        if (!next.removeWord(user, source.spelling, word)) {
            return Result::InternalError;
        }
        std::stringstream snapshot;
        history.save(snapshot);
        nextHistory.load(snapshot);
        nextHistory.setUnknownPenalty(history.unknownPenalty());
        nextHistory.setUseOnlyUnigram(history.useOnlyUnigram());
        nextHistory.forget(word, source.code);
    }
    auto ready = *next.trie(user);
    auto result = persist(next, op == Edit::Add ? history : nextHistory);
    if (result == Result::Ok) {
        dict.setTrie(user, std::move(ready));
        if (op != Edit::Add) {
            history = std::move(nextHistory);
        }
    }
    return result;
} catch (...) {
    return Result::InternalError;
}

} // namespace

PinyinUserWordList PinyinEngine::listUserWords() try {
    PinyinUserWordList result{Result::Ok, {}};
    const auto &trie = *ime_->dict()->trie(user);
    result.words.reserve(trie.size());
    std::string key;
    trie.foreach([&](float cost, size_t length, auto pos) {
        trie.suffix(key, length, pos);
        const auto split = key.find(separator);
        if (split == std::string::npos) {
            throw std::runtime_error("Invalid dictionary key");
        }
        result.words.push_back({Encoder::decodeFullPinyin(key.data(), split),
                                key.substr(split + 1), cost});
        return true;
    });
    return result;
} catch (...) {
    return {Result::InternalError, {}};
}

Result PinyinEngine::addUserWord(const std::string &reading,
                                 const std::string &word) {
    return edit(*this, Edit::Add, reading, word);
}

Result PinyinEngine::removeUserWord(const std::string &reading,
                                    const std::string &word) {
    return edit(*this, Edit::Remove, reading, word);
}

Result PinyinEngine::changeUserWordReading(const std::string &reading,
                                           const std::string &word,
                                           const std::string &newReading) {
    return edit(*this, Edit::Change, reading, word, newReading);
}
} // namespace fcitx
