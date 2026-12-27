// SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
// SPDX-License-Identifier: LGPL-2.1-or-later
#include "punctuation_public.h"
#include "testdir.h"
#include <fcitx-utils/environ.h>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx/action.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <fcitx/userinterfacemanager.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace fcitx;

namespace {
// Observe delivery to the client, including ordering after the queue drains.
class Client : public InputContextV2 {
public:
    explicit Client(Instance &instance)
        : InputContextV2(instance.inputContextManager()) {
        created();
        setCapabilityFlags(CapabilityFlag::CommitStringWithCursor);
        focusIn();
    }
    ~Client() override { destroy(); }
    const char *frontend() const override { return "testfrontend"; }
    void commitStringImpl(const std::string &text) override {
        events.emplace_back(text, -1);
    }
    void commitStringWithCursorImpl(const std::string &text,
                                    size_t cursor) override {
        events.emplace_back(text, cursor);
    }
    void forwardKeyImpl(const ForwardKeyEvent &event) override {
        FCITX_ASSERT(event.key().check(FcitxKey_Left));
        events.emplace_back("Left", -1);
    }
    void deleteSurroundingTextImpl(int, unsigned int) override {
        FCITX_ASSERT(false);
    }
    void updatePreeditImpl() override {}
    bool send(const std::string &key) {
        KeyEvent event(this, Key(key), false);
        return keyEvent(event);
    }
    using Events = std::vector<std::pair<std::string, int>>;
    void expect(const Events &expected) {
        FCITX_ASSERT(events == expected) << events << expected;
        events.clear();
    }
    void mark(const std::string &key, const std::string &text, int cursor = 1) {
        FCITX_ASSERT(send(key)) << key;
        expect({{text, cursor}});
    }

private:
    Events events;
};

void exercise(Instance &instance, const std::string &mode,
              const std::filesystem::path &root) {
    auto *punc = instance.addonManager().addon("punctuation", true);
    FCITX_ASSERT(punc);
    auto group = instance.inputMethodManager().currentGroup();
    group.inputMethodList().clear();
    group.inputMethodList().emplace_back("keyboard-us");
    group.inputMethodList().emplace_back(mode);
    group.setDefaultInputMethod("");
    instance.inputMethodManager().setGroup(std::move(group));
    Client ic(instance);
    instance.setCurrentInputMethod(&ic, mode, true);
    FCITX_ASSERT(instance.inputMethod(&ic) == mode);
    auto close = [&](const std::string &text) {
        return punc->call<IPunctuation::closingMark>(text);
    };
    auto skip = [&](const std::string &text) {
        return punc->call<IPunctuation::passOverMark>(text);
    };
    auto stored = [&](const char *value) {
        std::ofstream(root / "conf/punctuation.conf")
            << "TypePairedPunctuationsTogether=" << value << "\n";
        punc->reloadConfig();
    };
    auto choose = [&](const std::string &key, const std::string &selection,
                      const std::string &expected, int cursor,
                      bool consumed = true) {
        FCITX_ASSERT(ic.send(key));
        auto list = ic.inputPanel().candidateList();
        FCITX_ASSERT(list && !list->empty());
        ic.expect({});
        if (selection == "click") {
            list->candidate(0).select(&ic);
        } else {
            FCITX_ASSERT(ic.send(selection) == consumed) << key << selection;
        }
        ic.expect({{expected, cursor}});
        if (selection == "n") {
            FCITX_ASSERT(ic.inputPanel().candidateList());
            ic.reset();
        }
    };
    // No saved value. Table has its own candidate callback.
    choose("[", "1", "【】", 1);
    for (auto space : {"space", "KP_Space"}) {
        choose("[", space, "【】", 1);
        choose("{", space, "{", -1, false);
    }
    stored("False");
    for (auto space : {"space", "KP_Space"}) {
        choose("[", space, "【", -1, false);
    }
    if (mode == "wbx") {
        choose("[", "1", "【", -1);
        return;
    }
    for (auto c : {U'«', U'‹'}) {
        FCITX_ASSERT(
            punc->call<IPunctuation::getPunctuationCandidates>("zh_CN", c)
                .empty());
    }
    // Previously shipped key sequences with the option explicitly disabled.
    FCITX_ASSERT(close("（").empty() && skip("）").empty() &&
                 skip("“”").empty());
    for (int i = 0; i < 2; ++i) {
        ic.mark("(", "（");
        ic.mark(")", "）");
    }
    for (int i = 0; i < 2; ++i) {
        ic.mark("<", "《");
        ic.mark(">", "》");
    }
    ic.mark("\"", "“");
    ic.mark("\"", "”");
    ic.mark("'", "‘");
    ic.mark("'", "’");
    choose("[", "1", "【", -1);
    choose("[", "2", "「", -1);
    choose("{", "2", "｛", -1);
    stored("True");
    for (int i = 0; i < 2; ++i) {
        ic.mark("(", "（）");
        ic.mark(")", "）");
    }
    for (int i = 0; i < 2; ++i) {
        ic.mark("<", "《》");
        ic.mark(">", "》");
    }
    ic.mark("(", "（）");
    ic.mark("<", "《》");
    ic.mark(">", "》");
    ic.mark(")", "）");
    for (const auto &key : {"\"", "'"}) {
        const std::string pair = *key == '"' ? "“”" : "‘’";
        ic.mark(key, pair);
        ic.mark(key, pair);
        FCITX_ASSERT(skip(pair) == (*key == '"' ? "”" : "’"));
    }
    choose("[", "2", "「」", 1);
    choose("[", "3", "『』", 1);
    choose("[", "4", "❲", -1);
    choose("[", "5", "［］", 1);
    choose("{", "2", "｛｝", 1);
    choose("]", "1", "】", -1);
    for (const auto &prior : {"a", "2"}) {
        ic.commitString(prior);
        ic.expect({{prior, -1}});
        ic.mark("(", "（）");
        ic.commitString(prior);
        ic.expect({{prior, -1}});
        if (*prior == '2') {
            FCITX_ASSERT(!ic.send(":"));
            ic.expect({});
        } else {
            ic.mark(":", "：");
        }
    }
    FCITX_ASSERT(ic.send("n") && ic.send("i"));
    auto list = ic.inputPanel().candidateList();
    FCITX_ASSERT(list && !list->empty());
    auto first = list->candidate(0).text().toString();
    FCITX_ASSERT(!first.empty());
    {
        InputContextEventBlocker blocker(&ic);
        FCITX_ASSERT(ic.send("("));
        ic.expect({});
    }
    ic.expect({{first, -1}, {"（）", 1}});
    ic.setCapabilityFlags(CapabilityFlags{});
    for (const auto &key : {"(", "["}) {
        FCITX_ASSERT(ic.send(key));
        if (*key == '[') {
            FCITX_ASSERT(ic.send("1"));
        }
        ic.expect({{*key == '(' ? "（）" : "【】", -1}, {"Left", -1}});
    }
    ic.setCapabilityFlags(CapabilityFlag::CommitStringWithCursor);
    for (auto name : {"chttrans", "fullwidth"}) {
        auto *action = instance.userInterfaceManager().lookupAction(name);
        FCITX_ASSERT(action && action->isParent(&ic.statusArea()));
        action->activate(&ic);
        if (std::string_view(name) == "chttrans") {
            ic.commitString("书");
            ic.expect({{"書", -1}});
        } else {
            ic.commitString("a");
            ic.expect({{"ａ", -1}});
        }
        ic.mark("(", "（）");
        action->activate(&ic);
    }
    FCITX_ASSERT(ic.send(";"));
    ic.expect({});
    ic.mark(";", "；", -1);

    RawConfig disabled;
    disabled["Enabled"] = "False";
    punc->setConfig(disabled);
    FCITX_ASSERT(close("（").empty() && skip("）").empty());
    disabled["Enabled"] = "True";
    punc->setConfig(disabled);
    for (auto text : {"", "(", ")", "[", "]", "{", "}", "<", ">", "\"", "'",
                      "（（", "XX", "❲"}) {
        FCITX_ASSERT(close(text).empty() && skip(text).empty());
    }
    auto map = [&](const std::string &key, const std::string &mark,
                   const std::string &alt, bool multiple) {
        RawConfig cfg;
        auto &entries = cfg["Entries"];
        entries["0"]["Key"] = key;
        entries["0"]["Mapping"] = mark;
        entries["0"]["AltMapping"] = alt;
        if (multiple) {
            entries["1"]["Key"] = key;
            entries["1"]["Mapping"] = "!";
        }
        punc->setSubConfig("punctuationmap/zh_CN", cfg);
    };
    map("(", "〈", "", false);
    ic.mark("(", "〈〉");
    map("(", "(", "", false);
    ic.mark("(", "(");
    map("(", "《", "！」", false);
    ic.mark("(", "《！」");
    map("[", "《", "「", true);
    choose("[", "2", "「」", 1);
    map("!", "！", "", false);
    FCITX_ASSERT(!ic.send("("));
    ic.expect({});
    const std::pair<std::string, std::string> pairs[] = {
        {"“", "”"},   {"‘", "’"},   {"（", "）"}, {"《", "》"}, {"〈", "〉"},
        {"【", "】"}, {"「", "」"}, {"『", "』"}, {"〔", "〕"}, {"〖", "〗"},
        {"｛", "｝"}, {"［", "］"}, {"«", "»"},   {"‹", "›"}};
    for (const auto &[open, end] : pairs) {
        FCITX_ASSERT(close(open) == end && skip(end) == end &&
                     close(end).empty());
        if (open != "“" && open != "‘") {
            FCITX_ASSERT(skip(open + end).empty());
        }
        // Force each opening mark to be the highlighted candidate.
        map("[", open, "", true);
        for (auto selection : {"1", "space", "click", "n"}) {
            choose("[", selection, open + end, 1);
        }
        map("]", end, "", false);
        ic.mark("]", end);
    }
}
} // namespace

int main(int argc, char **argv) {
    FCITX_ASSERT(argc == 2);
    const std::string mode = argv[1];
    auto root =
        std::filesystem::path(TESTING_BINARY_DIR) / "test" / ("paired-" + mode);
    FCITX_ASSERT(mode == "pinyin" || mode == "shuangpin" || mode == "wbx");
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "conf");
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
    setEnvironment("FCITX_DATA_HOME", (root / "data").string().c_str());
    setEnvironment("FCITX_CONFIG_HOME", root.string().c_str());
    FCITX_ASSERT(StandardPaths::global().userDirectory(
                     StandardPathsType::PkgConfig) == root);
    char name[] = "testpairedmarks", disable[] = "--disable=all",
         enable[] = "--enable=pinyin,table,punctuation,pinyinhelper,spell,"
                    "quickphrase,fullwidth,chttrans";
    char *args[] = {name, disable, enable};
    Instance instance(FCITX_ARRAY_SIZE(args), args);
    instance.addonManager().registerDefaultLoader(nullptr);
    instance.eventDispatcher().schedule([&] {
        exercise(instance, mode, root);
        instance.exit();
    });
    return instance.exec();
}
