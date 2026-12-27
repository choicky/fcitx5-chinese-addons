// SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
#include "pinyin_public.h"
#include "testdir.h"
#include "testfrontend_public.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fcitx-config/rawconfig.h>
#include <fcitx-utils/environ.h>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <filesystem>
#include <fstream>
#include <libime/core/historybigram.h>
#include <libime/pinyin/pinyindictionary.h>
#include <libime/pinyin/pinyinencoder.h>
#include <sstream>
#include <string>
#include <vector>

namespace {
using namespace fcitx;
namespace fsys = std::filesystem;
namespace api = fcitx::IPinyinEngine;
using Result = PinyinUserWordResult;
using Dict = libime::PinyinDictionary;
constexpr auto binary = libime::PinyinDictFormat::Binary;
constexpr auto user = Dict::UserDict;
const std::string term = "紫岚珂", reading = "zi'lan'ke", revised = "zi'lan'ge";

std::string code(const std::string &input) {
    auto v = libime::PinyinEncoder::encodeFullPinyin(input);
    return {v.begin(), v.end()};
}

void seed(const fsys::path &dir, bool large, bool predictions) {
    Dict dict;
    libime::HistoryBigram history;
    if (predictions) {
        dict.addWord(user, reading, term);
        // One history prediction and enough dictionary suffixes for paging.
        history.addWithCode(
            {{term, code(reading)}, {"电瓮", code("dian'weng")}});
        for (const auto &suffix : {"甲", "乙", "丙", "丁", "戊"}) {
            dict.addWord(user, reading + "'jia", term + suffix);
        }
    } else if (large) {
        const std::string digits[] = {"一", "二", "三", "四", "五",
                                      "六", "七", "八", "九", "十"};
        const std::string py[] = {"yi",  "er", "san", "si",  "wu",
                                  "liu", "qi", "ba",  "jiu", "shi"};
        for (int i = 0; i < 100000; ++i) {
            std::string s, y;
            for (int j = 0, n = i; j < 5; ++j, n /= 10) {
                s += digits[n % 10];
                if (j) {
                    y += "'";
                }
                y += py[n % 10];
            }
            dict.addWord(user, y, s, -0.125F);
        }
    } else {
        for (const auto &y : {"xing", "hang"}) {
            dict.addWord(user, y, "行", -1.25F);
            history.addWithCode({{"行", code(y)}});
        }
        history.addWithCode({{term, code(reading)}});
        history.addWithCode({{"A8", code(reading)}});
        history.addWithCode({{"A8", code(revised)}});
    }
    dict.save(user, (dir / "user.dict").string().c_str(), binary);
    std::ofstream out(dir / "user.history", std::ios::binary);
    history.save(out);
}

void measure(AddonInstance &addon) {
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now();
    auto rows = addon.call<api::listUserWords>();
    auto mid = Clock::now();
    FCITX_ASSERT(rows.result == Result::Ok && rows.words.size() == 100000);
    const auto &last = rows.words.back();
    auto status = addon.call<api::changeUserWordReading>(last.reading,
                                                         last.word, reading);
    auto end = Clock::now();
    FCITX_ASSERT(status == Result::Ok);
    using Ms = std::chrono::duration<double, std::milli>;
    fprintf(stderr, "100000 list=%.3f ms change=%.3f ms\n",
            Ms(mid - start).count(), Ms(end - mid).count());
    auto now = addon.call<api::listUserWords>();
    FCITX_ASSERT(now.result == Result::Ok && now.words.size() == 100000);
    FCITX_ASSERT(
        std::any_of(now.words.begin(), now.words.end(), [&](const auto &item) {
            return item.reading == reading && item.word == last.word &&
                   item.cost == -0.125F;
        }));
}

std::string bytes(const fsys::path &file) {
    std::ifstream input(file, std::ios::binary);
    FCITX_ASSERT(input);
    std::ostringstream out;
    out << input.rdbuf();
    return out.str();
}

void checkHistory(const fsys::path &dir, bool first, bool second, bool original,
                  bool extra = false) {
    libime::HistoryBigram h;
    std::ifstream in(dir / "user.history", std::ios::binary);
    h.load(in);
    std::ostringstream out;
    h.dump(out);
    auto has = [&](const std::string &word, const std::string &y) {
        return out.str().find(word + "\t" + code(y) + "\n") !=
               std::string::npos;
    };
    FCITX_ASSERT(has("A8", reading) == extra && has("A8", revised));
    FCITX_ASSERT(has("行", "xing") == first);
    FCITX_ASSERT(has("行", "hang") == second);
    FCITX_ASSERT(has(term, reading) == original);
    FCITX_ASSERT(!has(term, revised) && !has("行", "heng"));
}

void exercise(Instance &instance, AddonInstance &addon, const fsys::path &dir,
              const std::string &mode, const std::string &stage) {
    auto *tf = instance.addonManager().addon("testfrontend");
    FCITX_ASSERT(tf);
    auto group = instance.inputMethodManager().currentGroup();
    group.inputMethodList().clear();
    group.inputMethodList().emplace_back("keyboard-us");
    group.inputMethodList().emplace_back(mode);
    group.setDefaultInputMethod("");
    instance.inputMethodManager().setGroup(std::move(group));
    auto uuid = tf->call<ITestFrontend::createInputContext>("userwords");
    auto *ic = instance.inputContextManager().findByUUID(uuid);
    FCITX_ASSERT(ic);
    instance.setCurrentInputMethod(ic, mode, true);
    FCITX_ASSERT(instance.inputMethod(ic) == mode);
    const bool sp = mode == "shuangpin";
    auto type = [&](const std::string &raw) {
        ic->reset();
        for (char c : raw) {
            tf->call<ITestFrontend::keyEvent>(uuid, Key(std::string(1, c)),
                                              false);
        }
    };
    auto find = [&](const std::string &text) {
        auto list = ic->inputPanel().candidateList();
        FCITX_ASSERT(list && list->toBulk());
        auto *bulk = list->toBulk();
        for (int i = 0; i < bulk->totalSize(); ++i) {
            if (bulk->candidateFromAll(i).text().toString() == text) {
                return i;
            }
        }
        return -1;
    };
    auto list = [&] {
        auto snapshot = addon.call<api::listUserWords>();
        FCITX_ASSERT(snapshot.result == Result::Ok);
        return snapshot.words;
    };
    auto contains = [](const auto &rows, const std::string &y,
                       const std::string &s, float cost) {
        return std::count_if(rows.begin(), rows.end(), [&](const auto &item) {
                   return item.reading == y && item.word == s &&
                          item.cost == cost;
               }) == 1;
    };
    const auto dict = dir / "user.dict";
    const auto hist = dir / "user.history";
    const auto backup = dir / "user.dict.rollback";
    auto onDisk = [&](const std::string &y, const std::string &s) {
        Dict saved;
        saved.load(user, dict.string().c_str(), binary);
        return saved.lookupWord(user, y, s).has_value();
    };
    if (stage == "predict") {
        RawConfig config;
        config.setValueByPath("Prediction", "True");
        config.setValueByPath("PageSize", "3");
        addon.setConfig(config);
        for (bool second : {false, true}) {
            // Pick a model prediction locally and a dictionary suffix while
            // another context is active. Both equal the word being edited.
            const std::string target = second ? "甲" : "电瓮";
            const std::string oldCode = second ? "jia" : "dian'wen";
            const std::string newCode = second ? "ga" : "dian'weng";
            for (const std::string op : {"add", "change", "remove"}) {
                type(sp ? "ziljke" : "zilanke");
                const int prefix = find(term);
                FCITX_ASSERT(prefix >= 0);
                tf->call<ITestFrontend::pushCommitExpectation>(term);
                ic->inputPanel()
                    .candidateList()
                    ->toBulk()
                    ->candidateFromAll(prefix)
                    .select(ic);
                auto &panel = ic->inputPanel();
                const auto predictions = panel.candidateList();
                const int index = find(target);
                FCITX_ASSERT(index >= 0 && panel.preedit().empty() &&
                             panel.clientPreedit().empty());
                auto *pages = predictions->toPageable();
                FCITX_ASSERT(pages && pages->hasNext());
                pages->next();
                auto *bulk = predictions->toModifiable();
                FCITX_ASSERT(bulk);
                std::vector<std::string> before;
                for (int i = 0; i < bulk->totalSize(); ++i) {
                    before.push_back(
                        bulk->candidateFromAll(i).text().toString());
                }
                auto busy = [&] {
                    FCITX_ASSERT(addon.call<api::addUserWord>(reading, "A8") ==
                                 Result::Busy);
                };
                panel.setPreedit(Text("x"));
                busy();
                panel.setPreedit(Text());
                panel.setClientPreedit(Text("x"));
                busy();
                panel.setClientPreedit(Text());
                bulk->append<DisplayOnlyCandidateWord>(Text("1"));
                busy();
                bulk->remove(bulk->totalSize() - 1);
                if (second) {
                    // Like a Host switching documents, leave the first binding
                    // intact while a second client types and then resets.
                    auto other =
                        tf->call<ITestFrontend::createInputContext>("active");
                    auto *client =
                        instance.inputContextManager().findByUUID(other);
                    FCITX_ASSERT(client);
                    instance.setCurrentInputMethod(client, mode, true);
                    tf->call<ITestFrontend::keyEvent>(other, Key("z"), false);
                    busy();
                    client->reset();
                }
                const int page = pages->currentPage();
                FCITX_ASSERT(page == 1);
                auto result =
                    op == "add" ? addon.call<api::addUserWord>(oldCode, target)
                    : op == "change"
                        ? addon.call<api::changeUserWordReading>(
                              oldCode, target, newCode)
                        : addon.call<api::removeUserWord>(newCode, target);
                FCITX_ASSERT(result == Result::Ok);
                FCITX_ASSERT(predictions == panel.candidateList() &&
                             pages->currentPage() == page);
                FCITX_ASSERT(bulk->totalSize() ==
                             static_cast<int>(before.size()));
                for (int i = 0; i < bulk->totalSize(); ++i) {
                    FCITX_ASSERT(bulk->candidateFromAll(i).text().toString() ==
                                 before[i]);
                }
                pages->prev();
                pages->setPage(index / 3);
                tf->call<ITestFrontend::pushCommitExpectation>(target);
                predictions->candidate(index % 3).select(ic);
                const auto after = list();
                FCITX_ASSERT(contains(after, oldCode, target, 0) ==
                             (op == "add"));
                FCITX_ASSERT(contains(after, newCode, target, 0) ==
                             (op == "change"));
                if (op == "remove") {
                    FCITX_ASSERT(std::none_of(
                        after.begin(), after.end(),
                        [&](const auto &item) { return item.word == target; }));
                    FCITX_ASSERT(!onDisk(newCode, target));
                }
                ic->reset();
            }
        }
        return;
    }
    const auto initial = list();
    if (stage == "add") {
        FCITX_ASSERT(initial.size() == 2 &&
                     contains(initial, "xing", "行", -1.25F) &&
                     contains(initial, "hang", "行", -1.25F));
        const auto before = bytes(dict), prior = bytes(hist);
        for (const auto &invalid :
             {"", "z1", "zi''ke", "'zi", "zi'", "zilanke", "zz"}) {
            FCITX_ASSERT(addon.call<api::addUserWord>(invalid, term) ==
                         Result::InvalidReading);
        }
        for (const auto &invalid :
             {std::string(), std::string("\xFF"), std::string(129, 'a'),
              std::string("x\0y", 3)}) {
            FCITX_ASSERT(addon.call<api::addUserWord>(reading, invalid) ==
                         Result::InvalidWord);
        }
        std::string longReading = "yi";
        for (int i = 1; i < 35; ++i) {
            longReading += "'yi";
        }
        FCITX_ASSERT(addon.call<api::addUserWord>(longReading + "'yi", term) ==
                     Result::InvalidReading);
        FCITX_ASSERT(addon.call<api::addUserWord>("xing", "行") ==
                     Result::AlreadyExists);
        FCITX_ASSERT(addon.call<api::changeUserWordReading>(
                         "xing", "行", "hang") == Result::AlreadyExists);
        FCITX_ASSERT(addon.call<api::changeUserWordReading>("xing", "行", "") ==
                     Result::InvalidReading);
        FCITX_ASSERT(addon.call<api::removeUserWord>(reading, term) ==
                     Result::NotFound);
        FCITX_ASSERT(addon.call<api::changeUserWordReading>(
                         reading, term, revised) == Result::NotFound);
        FCITX_ASSERT(before == bytes(dict) && prior == bytes(hist));
        fsys::create_directory(backup);
        FCITX_ASSERT(addon.call<api::addUserWord>(reading, term) ==
                     Result::DictionarySaveFailed);
        FCITX_ASSERT(fsys::is_directory(backup) && bytes(dict) == before &&
                     bytes(hist) == prior);
        fsys::remove(backup);
        // A directory cannot be replaced by a file. Block each destination in
        // turn and verify the other file and both live objects survive.
        for (const auto &file : {dict, hist}) {
            auto held = dir / "held";
            fsys::rename(file, held);
            fsys::create_directory(file);
            auto error = addon.call<api::removeUserWord>("xing", "行");
            FCITX_ASSERT(error == (file == dict ? Result::DictionarySaveFailed
                                                : Result::HistorySaveFailed));
            FCITX_ASSERT(fsys::is_empty(file));
            fsys::remove(file);
            fsys::rename(held, file);
            FCITX_ASSERT(before == bytes(dict) && prior == bytes(hist));
            FCITX_ASSERT(contains(list(), "xing", "行", -1.25F));
        }
        // Also roll back to a missing dictionary, preserving unsaved memory.
        fsys::rename(dict, dir / "old");
        fsys::rename(hist, dir / "saved");
        fsys::create_directory(hist);
        FCITX_ASSERT(addon.call<api::addUserWord>(reading, term) ==
                     Result::HistorySaveFailed);
        FCITX_ASSERT(!fsys::exists(dict) && list().size() == 2);
        fsys::remove(hist);
        fsys::rename(dir / "saved", hist);
        // Simulate a failed restore: the attempted dictionary reached disk,
        // the old one remains beside it and the running engine kept its trie.
        fsys::rename(dir / "old", backup);
        Dict attempted;
        attempted.addWord(user, reading, term);
        attempted.save(user, dict.string().c_str(), binary);
        FCITX_ASSERT(addon.call<api::addUserWord>(reading, "A8") == Result::Ok);
        FCITX_ASSERT(!fsys::exists(backup) && onDisk("xing", "行") &&
                     onDisk(reading, "A8") && !onDisk(reading, term));
        checkHistory(dir, true, true, true, true);
        FCITX_ASSERT(addon.call<api::removeUserWord>(reading, "A8") ==
                     Result::Ok);
        FCITX_ASSERT(addon.call<api::addUserWord>(
                         longReading, std::string(128, 'a')) == Result::Ok);
        FCITX_ASSERT(addon.call<api::removeUserWord>(
                         longReading, std::string(128, 'a')) == Result::Ok);
        auto listed = [&](const std::string &expected) {
            const auto rows = list();
            FCITX_ASSERT(rows.size() == 3 && contains(rows, expected, term, 0));
            return std::find_if(
                       rows.begin(), rows.end(),
                       [](const auto &item) { return item.word == term; })
                ->reading;
        };
        for (const auto &alias : {"lue", "lve", "lüe"}) {
            FCITX_ASSERT(addon.call<api::addUserWord>(alias, term) ==
                         Result::Ok);
            FCITX_ASSERT(addon.call<api::addUserWord>(listed("lve"), term) ==
                         Result::AlreadyExists);
            FCITX_ASSERT(addon.call<api::changeUserWordReading>(
                             "lüe", term, "lue") == Result::AlreadyExists);
            FCITX_ASSERT(addon.call<api::changeUserWordReading>(
                             listed("lve"), term, "nv") == Result::Ok);
            FCITX_ASSERT(addon.call<api::addUserWord>("nü", term) ==
                         Result::AlreadyExists);
            FCITX_ASSERT(addon.call<api::changeUserWordReading>(
                             listed("nv"), term, alias) == Result::Ok);
            FCITX_ASSERT(addon.call<api::removeUserWord>(alias, term) ==
                         Result::Ok);
        }
        FCITX_ASSERT(addon.call<api::addUserWord>("nv", term) == Result::Ok);
        FCITX_ASSERT(addon.call<api::removeUserWord>(listed("nv"), term) ==
                     Result::Ok);
        FCITX_ASSERT(addon.call<api::addUserWord>(reading, term) == Result::Ok);
        FCITX_ASSERT(initial.size() == 2 && list().size() == 3 &&
                     onDisk(reading, term));
        type(sp ? "ziljke" : "zilanke");
        FCITX_ASSERT(find(term) >= 0);
        auto busy = [&]() {
            auto old = ic->inputPanel().candidateList();
            FCITX_ASSERT(addon.call<api::addUserWord>(reading, "A8") ==
                         Result::Busy);
            FCITX_ASSERT(addon.call<api::removeUserWord>(reading, term) ==
                         Result::Busy);
            FCITX_ASSERT(addon.call<api::changeUserWordReading>(
                             reading, term, revised) == Result::Busy);
            FCITX_ASSERT(contains(list(), reading, term, 0) &&
                         old == ic->inputPanel().candidateList());
        };
        busy();
        auto old = ic->inputPanel().candidateList();
        int pos = find("紫");
        FCITX_ASSERT(pos >= 0);
        old->toBulk()->candidateFromAll(pos).select(ic);
        busy();
        FCITX_ASSERT(find("岚") >= 0);
        ic->inputPanel().reset();
        busy(); // Composition only.
        ic->reset();
        auto other = tf->call<ITestFrontend::createInputContext>("other");
        auto *ic2 = instance.inputContextManager().findByUUID(other);
        FCITX_ASSERT(ic2);
        auto choices = std::make_unique<CommonCandidateList>();
        choices->append<DisplayOnlyCandidateWord>(Text("1"));
        ic2->inputPanel().setCandidateList(std::move(choices));
        busy(); // Only a different context has candidates.
        ic2->inputPanel().reset();
        checkHistory(dir, true, true, true);
        // Leave the previous dictionary beside the current one for restart.
        std::ofstream(backup, std::ios::binary) << before;
    } else if (stage == "change") {
        FCITX_ASSERT(fsys::is_regular_file(backup) &&
                     bytes(backup) != bytes(dict));
        FCITX_ASSERT(initial.size() == 3 &&
                     contains(initial, reading, term, 0));
        FCITX_ASSERT(addon.call<api::changeUserWordReading>(
                         reading, term, revised) == Result::Ok);
        FCITX_ASSERT(!fsys::exists(backup) && !onDisk(reading, term) &&
                     onDisk(revised, term));
        FCITX_ASSERT(addon.call<api::changeUserWordReading>(
                         "xing", "行", "heng") == Result::Ok);
        FCITX_ASSERT(contains(list(), "heng", "行", -1.25F) &&
                     contains(initial, "xing", "行", -1.25F));
        checkHistory(dir, false, true, false);
        type(sp ? "ziljge" : "zilange");
        FCITX_ASSERT(find(term) >= 0);
        ic->reset();
    } else if (stage == "remove") {
        FCITX_ASSERT(initial.size() == 3 &&
                     contains(initial, revised, term, 0) &&
                     contains(initial, "heng", "行", -1.25F));
        checkHistory(dir, false, true, false);
        FCITX_ASSERT(addon.call<api::removeUserWord>(revised, term) ==
                     Result::Ok);
        FCITX_ASSERT(addon.call<api::removeUserWord>("hang", "行") ==
                     Result::Ok);
        FCITX_ASSERT(!onDisk(revised, term) && !onDisk("hang", "行") &&
                     onDisk("heng", "行"));
        checkHistory(dir, false, false, false);
        type(sp ? "hh" : "hang");
        FCITX_ASSERT(find("行") >= 0);
        ic->reset();
    } else {
        FCITX_ASSERT(stage == "check" && initial.size() == 1 &&
                     contains(initial, "heng", "行", -1.25F));
        type(sp ? "ziljge" : "zilange");
        FCITX_ASSERT(find(term) < 0);
        ic->reset();
        checkHistory(dir, false, false, false);
    }
}
} // namespace

int main(int argc, char **argv) {
    using namespace fcitx;
    FCITX_ASSERT(argc == 3);
    const std::string mode = argv[1], stage = argv[2];
    FCITX_ASSERT(mode == "pinyin" || mode == "shuangpin");
    const bool large = stage == "measure";
    auto root = fsys::path(TESTING_BINARY_DIR) / "test" /
                ("words-" + mode + (large ? "-large" : ""));
    auto dir = root / "data" / "pinyin";
    if (stage == "add" || stage == "predict" || large) {
        fsys::remove_all(root);
        fsys::create_directories(dir);
        seed(dir, large, stage == "predict");
    }
    std::string addonDirs = std::string(TESTING_BINARY_DIR) + "/bin:" +
                            StandardPaths::fcitxPath("addondir").string();
    std::string dataDirs =
        std::string(TESTING_BINARY_DIR) +
        "/test:" TESTING_BINARY_DIR "/im:" TESTING_BINARY_DIR
        "/modules:" TESTING_SOURCE_DIR "/modules:" +
        StandardPaths::fcitxPath("pkgdatadir").string() + ":" +
        StandardPaths::fcitxPath("pkgdatadir", "testing").string();
    setEnvironment("SKIP_FCITX_PATH", "1");
    setEnvironment("SKIP_FCITX_USER_PATH", "0");
    setEnvironment("FCITX_ADDON_DIRS", addonDirs.c_str());
    setEnvironment("FCITX_DATA_DIRS", dataDirs.c_str());
    setEnvironment("FCITX_DATA_HOME", dir.parent_path().string().c_str());
    setEnvironment("FCITX_CONFIG_HOME", root.string().c_str());
    FCITX_ASSERT(StandardPaths::global().userDirectory(
                     StandardPathsType::PkgData) == dir.parent_path());
    Log::setLogRule("default=3,pinyin=3");
    char name[] = "testuserwords", disable[] = "--disable=all",
         enable[] = "--enable=testim,testfrontend,pinyin,punctuation,"
                    "pinyinhelper,spell,quickphrase";
    char *args[] = {name, disable, enable};
    Instance instance(FCITX_ARRAY_SIZE(args), args);
    instance.addonManager().registerDefaultLoader(nullptr);
    instance.eventDispatcher().schedule([&] {
        auto *addon = instance.addonManager().addon("pinyin", true);
        FCITX_ASSERT(addon);
        if (large) {
            measure(*addon);
        } else {
            exercise(instance, *addon, dir, mode, stage);
        }
        instance.exit();
    });
    return instance.exec();
}
