// SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
#include "punctuation_public.h"
#include "testdir.h"
#include "testfrontend_public.h"
#include <fcitx-config/rawconfig.h>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx-utils/testing.h>
#include <fcitx/addonmanager.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/instance.h>
#include <fcitx/surroundingtext.h>
#include <map>
#include <string>
#include <utility>

using namespace fcitx;

int main(int argc, char **argv) {
    FCITX_ASSERT(argc == 2);
    const std::string im = argv[1];
    setupTestingEnvironment(
        TESTING_BINARY_DIR, {"bin"},
        {TESTING_BINARY_DIR "/test", TESTING_BINARY_DIR "/im",
         TESTING_BINARY_DIR "/modules", TESTING_SOURCE_DIR "/modules",
         StandardPaths::fcitxPath("pkgdatadir")});
    // Leave QuickPhrase disabled so semicolon reaches the punctuation map.
    char arg0[] = "testpunctuationengine";
    char arg1[] = "--disable=all";
    char arg2[] = "--enable=testim,testfrontend,pinyin,table,punctuation,"
                  "pinyinhelper,spell";
    char *args[] = {arg0, arg1, arg2};
    Instance instance(FCITX_ARRAY_SIZE(args), args);
    instance.addonManager().registerDefaultLoader(nullptr);
    int failures = 0;
    std::string committed;
    std::map<InputContext *, std::string> undo;
    ScopedConnection connection = instance.connect<Instance::CommitFilter>(
        [&](InputContext *ic, const std::string &text) {
            auto it = undo.find(ic);
            if (it == undo.end()) {
                committed += text;
                return;
            }
            FCITX_ASSERT(text == it->second) << text;
            undo.erase(it);
            if (undo.empty()) {
                instance.exit();
            }
        });
    instance.eventDispatcher().schedule([&] {
        auto *tf = instance.addonManager().addon("testfrontend");
        auto *punc = instance.addonManager().addon("punctuation", true);
        FCITX_ASSERT(tf && punc);
        FCITX_ASSERT(instance.addonManager().addon(
            im == "pinyin" ? "pinyin" : "table", true));
        auto group = instance.inputMethodManager().currentGroup();
        group.inputMethodList().clear();
        group.inputMethodList().emplace_back("keyboard-us");
        group.inputMethodList().emplace_back(im);
        group.setDefaultInputMethod("");
        instance.inputMethodManager().setGroup(std::move(group));
        auto context = [&] {
            auto uuid =
                tf->call<ITestFrontend::createInputContext>("punctuation");
            auto *ic = instance.inputContextManager().findByUUID(uuid);
            FCITX_ASSERT(ic);
            ic->focusIn();
            instance.setCurrentInputMethod(ic, im, true);
            FCITX_ASSERT(instance.inputMethod(ic) == im);
            return ic;
        };
        auto *ic = context();
        auto send = [&](const Key &key, bool release = false) {
            return tf->call<ITestFrontend::sendKeyEvent>(ic->uuid(), key,
                                                         release);
        };
        // Shift_L is the default shortcut for switching input methods.
        auto shift = [&] {
            send(Key(FcitxKey_Shift_R));
            send(Key(FcitxKey_Shift_R, KeyState::Shift), true);
        };
        auto mark = [&](const char *key, const char *expected,
                        const char *after) {
            committed.clear();
            const bool accepted = send(Key(key));
            // A declined key inserts its ASCII character in the application.
            auto actual = committed + (accepted ? "" : key);
            const bool expectCommit = std::string(key) != expected;
            if (actual != expected || accepted != expectCommit) {
                FCITX_ERROR() << im << " after " << after << " key " << key
                              << " expected " << expected << " got " << actual;
                ++failures;
            }
        };
        const std::pair<const char *, const char *> marks[] = {
            {".", "。"}, {",", "，"}, {":", "："}};
        for (const auto &[ascii, chinese] : marks) {
            for (bool shifted : {false, true}) {
                FCITX_ASSERT(!send(Key("1")));
                if (shifted) {
                    shift();
                }
                mark(ascii, ascii, shifted ? "digit + Shift" : "digit");
                ic->commitString("iPhone");
                if (shifted) {
                    shift();
                }
                mark(ascii, *ascii == ':' ? chinese : ascii,
                     shifted ? "letter + Shift" : "letter");
            }
        }
        FCITX_ASSERT(!send(Key(FcitxKey_KP_2)));
        mark(":", ":", "keypad");
        ic->commitString("第3");
        mark(":", ":", "commit");
        ic->commitString("中");
        mark(":", "：", "Chinese");
        send(Key("4"));
        mark(";", "；", "digit");
        for (const auto &[ascii, chinese] : marks) {
            send(Key("5"));
            FCITX_ASSERT(!send(Key("Control+a")));
            mark(ascii, chinese, "Ctrl+A");
            ic->forwardKey(Key("a"));
            mark(ascii, *ascii == ':' ? chinese : ascii, "forwarded letter");
        }
        // Keep the upstream alternating-quote regression with pairing off.
        RawConfig legacy;
        legacy["TypePairedPunctuationsTogether"] = "False";
        punc->setConfig(legacy);
        mark("\"", "“", "open");
        shift();
        mark("\"", "”", "close");

        ic->forwardKey(Key("6"));
        mark(":", ":", "forwarded digit");
        ic->setCapabilityFlags(CapabilityFlag::SurroundingText);
        for (const auto &text : {"7", "a"}) {
            ic->reset();
            ic->surroundingText().setText(text, 1, 1);
            ic->updateSurroundingText();
            mark(":", *text == '7' ? ":" : "：", "surrounding text");
        }
        if (failures) {
            instance.exit();
            return;
        }
        // Both engines use V2. Check the original public push as well.
        ic->commitString("8");
        FCITX_ASSERT(punc->call<IPunctuation::pushPunctuation>("zh_CN", ic, ':')
                         .empty());
        FCITX_ASSERT(punc->call<IPunctuation::cancelLast>("zh_CN", ic) == "：");
        RawConfig cfg;
        cfg["HalfWidthPuncAfterLetterOrNumber"] = "False";
        punc->setConfig(cfg);
        for (const auto &[ascii, chinese] : marks) {
            send(Key("9"));
            mark(ascii, chinese, "option off");
            ic->commitString("a");
            mark(ascii, chinese, "option off after letter");
        }
        cfg["HalfWidthPuncAfterLetterOrNumber"] = "True";
        punc->setConfig(cfg);
        // Each engine schedules the replacement on a timer. Use one context
        // per mark and wait for all three real commits, in any order.
        for (const auto &[ascii, chinese] : marks) {
            ic = context();
            send(Key("1"));
            mark(ascii, ascii, "before Backspace");
            undo.emplace(ic, chinese);
            FCITX_ASSERT(!send(Key(FcitxKey_BackSpace)));
        }
    });
    instance.exec();
    return failures || !undo.empty();
}
