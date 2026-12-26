// SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
#include "testdir.h"
#include "testfrontend_public.h"
#include <algorithm>
#include <fcitx-config/rawconfig.h>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx-utils/testing.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <string>
#include <vector>

using namespace fcitx;

int main() {
    setupTestingEnvironment(
        TESTING_BINARY_DIR, {"bin"},
        {TESTING_SOURCE_DIR "/im", TESTING_BINARY_DIR "/test",
         TESTING_BINARY_DIR "/im", TESTING_BINARY_DIR "/modules",
         TESTING_SOURCE_DIR "/modules",
         StandardPaths::fcitxPath("pkgdatadir")});
    char arg0[] = "symbols";
    char arg1[] = "--disable=all";
    char arg2[] =
        "--enable=testim,testfrontend,pinyin,punctuation,pinyinhelper,"
        "spell,quickphrase";
    char *args[] = {arg0, arg1, arg2};
    Instance instance(FCITX_ARRAY_SIZE(args), args);
    instance.addonManager().registerDefaultLoader(nullptr);
    instance.eventDispatcher().schedule([&] {
        auto *pinyin = instance.addonManager().addon("pinyin", true);
        auto *tf = instance.addonManager().addon("testfrontend");
        FCITX_ASSERT(pinyin && tf);
        auto group = instance.inputMethodManager().currentGroup();
        group.inputMethodList().clear();
        group.inputMethodList().emplace_back("keyboard-us");
        group.inputMethodList().emplace_back("pinyin");
        group.setDefaultInputMethod("");
        instance.inputMethodManager().setGroup(std::move(group));
        auto uuid = tf->call<ITestFrontend::createInputContext>("symbols");
        auto *ic = instance.inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);
        instance.setCurrentInputMethod(ic, "pinyin", true);
        using List = std::vector<std::string>;
        auto type = [&](std::string raw) {
            ic->reset();
            for (char ch : raw) {
                tf->call<ITestFrontend::keyEvent>(uuid, Key(std::string(1, ch)),
                                                  false);
            }
            auto list = ic->inputPanel().candidateList();
            FCITX_ASSERT(list && list->toBulk());
            auto *bulk = list->toBulk();
            List result;
            for (int i = 0; i < bulk->totalSize(); ++i) {
                result.push_back(bulk->candidateFromAll(i).text().toString());
            }
            return result;
        };
        auto select = [&](int index, const std::string &expected) {
            auto list = ic->inputPanel().candidateList();
            const auto &word = list->toBulk()->candidateFromAll(index);
            FCITX_ASSERT(word.text().toString() == expected);
            tf->call<ITestFrontend::pushCommitExpectation>(expected);
            word.select(ic);
        };
        RawConfig cfg;
        cfg.setValueByPath("PageSize", "6");
        cfg.setValueByPath("SymbolsEnabled", "False");
        pinyin->setConfig(cfg);
        // Complete symbols-off list captured on fusion 36b9610d with the shared
        // pins.
        FCITX_ASSERT(type("touxiang") ==
                     List{"投降", "头像", "投向", "头项", "偷香", "头香", "头",
                          "投",   "透",   "偷",   "透析", "偷袭", "钭",   "愉",
                          "骰",   "亠",   "㓱",   "㕻",   "㖣",   "㡏",   "㢏",
                          "㤟",   "㪗",   "㰯",   "㳆",   "㼥",   "䕱",   "䚵",
                          "䞬",   "䟝",   "䡩",   "䱏",   "䵉",   "偸",   "埱",
                          "妵",   "婾",   "媮",   "敨",   "斢",   "紏",   "綉",
                          "緰",   "蘣",   "諭",   "諳",   "鋀",   "鍮",   "頭",
                          "飳",   "黈"});
        cfg.setValueByPath("SymbolsEnabled", "True");
        pinyin->setConfig(cfg);
        const auto phone = type("dianhua");
        FCITX_ASSERT(phone.size() >= 2 && phone[0] == "电话" &&
                     phone[1] == "☎\uFE0F");
        FCITX_ASSERT(std::ranges::count(phone, "☎\uFE0F") == 1 &&
                     std::ranges::count(phone, "☎") == 0);
        select(1, "☎\uFE0F");
        const auto flowers = type("hua");
        const List twoWords{"话", "花", "🌷", "画", "化",
                            "华", "🌹", "🎨", "🖼"};
        FCITX_ASSERT(
            flowers.size() >= twoWords.size() &&
            std::equal(twoWords.begin(), twoWords.end(), flowers.begin()));
        const auto surprise = type("chijing");
        const List firstTen{"吃惊", "😦", "赤经", "赤井", "齿鲸",
                            "赤颈", "😧", "😮",   "😯",   "😲"};
        FCITX_ASSERT(
            surprise.size() >= firstTen.size() &&
            std::equal(firstTen.begin(), firstTen.end(), surprise.begin()));
        select(8, "😯");
        instance.exit();
    });
    instance.exec();
}
