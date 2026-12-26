/*
 * SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
// R59 Round-2 M4 end-to-end profile matrix:
// Exercises the real PinyinEngine + pinned Fcitx5 core + pinned LibIME across:
//   - Full Pinyin ("pinyin")
//   - Every built-in Shuangpin profile shipped by LibIME (8 profiles):
//     Ziranma, MS, Ziguang, ABC, Zhongwenzhixing, PinyinJiajia, Xiaohe, GB
//   - A custom sp.dat profile ("Custom") loaded through StandardPaths PkgConfig
//
// All per-profile key sequences are derived from LibIME's ShuangpinProfile
// rather than hand-written tables.
#include "../im/pinyin/mixed/placement.h"
#include "../im/pinyin/symboldictionary.h"
#include "referencesymbols.h"
#include "testdir.h"
#include "testfrontend_public.h"

#include <libime/pinyin/pinyinencoder.h>
#include <libime/pinyin/shuangpinprofile.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <fcitx-config/rawconfig.h>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx-utils/testing.h>
#include <fcitx/addonmanager.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputmethodgroup.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>

using namespace fcitx;

namespace {

int totalChecks = 0;
int totalFailures = 0;

void check(bool cond, const std::string &what) {
    ++totalChecks;
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++totalFailures;
    }
}

bool hasAsciiLetter(std::string_view s) {
    return std::any_of(s.begin(), s.end(), [](char ch) {
        const unsigned char c = static_cast<unsigned char>(ch);
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    });
}

bool hasHan(std::string_view s) {
    return std::any_of(s.begin(), s.end(), [](char ch) {
        return (static_cast<unsigned char>(ch) & 0x80U) != 0;
    });
}

bool isFusedCandidate(std::string_view s) {
    return hasHan(s) && hasAsciiLetter(s);
}

// Derive one exact Shuangpin key sequence for a list of canonical pinyin
// syllables using LibIME's ShuangpinProfile.
std::string encodeSyllables(const std::vector<std::string> &syllables,
                            const libime::ShuangpinProfile *sp) {
    if (sp == nullptr) {
        std::string out;
        for (const auto &s : syllables) {
            out += s;
        }
        return out;
    }
    std::map<std::string, std::string> sylToCode;
    for (const auto &[code, mmap] : sp->table()) {
        for (const auto &[syl, flags] : mmap) {
            if (flags == libime::PinyinFuzzyFlag::None) {
                // Prefer ASCII-letter codes when a profile offers multiple
                // spellings for the same syllable (e.g. zero-initial variants).
                auto it = sylToCode.find(syl.toString());
                if (it == sylToCode.end()) {
                    sylToCode.emplace(syl.toString(), code);
                }
            }
        }
    }
    std::string out;
    for (const auto &s : syllables) {
        auto it = sylToCode.find(s);
        FCITX_ASSERT(it != sylToCode.end())
            << "LibIME ShuangpinProfile has no code for syllable: " << s;
        out += it->second;
    }
    return out;
}

std::vector<std::string> getCandidates(InputContext *ic) {
    std::vector<std::string> out;
    auto list = ic->inputPanel().candidateList();
    if (!list || list->empty()) {
        return out;
    }
    if (auto *bulk = list->toBulk()) {
        for (int i = 0; i < bulk->totalSize(); ++i) {
            out.push_back(bulk->candidateFromAll(i).text().toString());
        }
    } else {
        for (int i = 0; i < list->size(); ++i) {
            out.push_back(list->candidate(i).text().toString());
        }
    }
    return out;
}

int indexOf(const std::vector<std::string> &cands, std::string_view needle) {
    for (std::size_t i = 0; i < cands.size(); ++i) {
        if (cands[i] == needle) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void typeRaw(AddonInstance *tf, const ICUUID &uuid, InputContext *ic,
             std::string_view raw) {
    ic->reset();
    for (const char ch : raw) {
        Key key;
        if (ch == ';') {
            key = Key(FcitxKey_semicolon);
        } else if (ch == '\'') {
            key = Key(FcitxKey_apostrophe);
        } else {
            key = Key(std::string(1, ch));
        }
        tf->call<ITestFrontend::keyEvent>(uuid, key, false);
    }
}

// Custom sp.dat profile used for both PinyinEngine ("Custom") and key
// derivation via LibIME. Distinct from every built-in profile (e.g. u->w,
// an->r, ao->q, ong->k, ang->h, ai->m, iang->l, uan->p, ue->t, ia->z).
const char *kCustomSpDat =
    "[方案名称]\n"
    "R59Custom\n"
    "[零声母标识]\n"
    "o\n"
    "[声母]\n"
    "b=b\n"
    "p=p\n"
    "m=m\n"
    "f=f\n"
    "d=d\n"
    "t=t\n"
    "n=n\n"
    "l=l\n"
    "g=g\n"
    "k=k\n"
    "h=h\n"
    "j=j\n"
    "q=q\n"
    "x=x\n"
    "zh=v\n"
    "ch=i\n"
    "sh=u\n"
    "r=r\n"
    "z=z\n"
    "c=c\n"
    "s=s\n"
    "y=y\n"
    "w=w\n"
    "[韵母]\n"
    "a=a\n"
    "o=o\n"
    "e=e\n"
    "i=i\n"
    "u=w\n"
    "v=v\n"
    "ai=m\n"
    "ei=z\n"
    "ui=v\n"
    "ao=q\n"
    "ou=b\n"
    "iu=n\n"
    "ie=x\n"
    "ve=t\n"
    "ue=t\n"
    "an=r\n"
    "en=f\n"
    "in=n\n"
    "un=p\n"
    "ang=h\n"
    "eng=g\n"
    "ing=y\n"
    "ong=k\n"
    "ia=z\n"
    "iao=c\n"
    "ian=m\n"
    "iang=l\n"
    "iong=s\n"
    "ua=w\n"
    "uo=o\n"
    "uai=y\n"
    "uan=p\n"
    "uang=d\n"
    "[零声母音节]\n"
    "a=oa\n"
    "o=oo\n"
    "e=oe\n"
    "ai=om\n"
    "ei=oz\n"
    "ao=oq\n"
    "ou=ob\n"
    "an=or\n"
    "en=of\n"
    "ang=oh\n"
    "eng=og\n"
    "er=or\n";

struct ProfileSpec {
    const char *label;
    const char *imName;       // "pinyin" or "shuangpin"
    const char *configValue;  // ShuangpinProfile config string (ignored for pinyin)
    bool isShuangpin;
    bool isCustom;
    libime::ShuangpinBuiltinProfile builtin;
};

// Exercise the shipped symbols in a separate process so the existing R59
// cases keep their original resource set. Compare the visible prefix against
// the non-symbol list expanded with the actual dictionary, including emoji.
void testCommon(AddonInstance *pinyin, AddonInstance *tf, const ICUUID &uuid,
                InputContext *ic, const ProfileSpec &spec, RawConfig cfg,
                size_t pageSize,
                const std::shared_ptr<libime::ShuangpinProfile> &sp) {
    const std::string tag = std::string(spec.label) + " ";
    std::ifstream file(TESTING_SOURCE_DIR "/im/pinyin/symbols");
    SymbolDict symbols;
    symbols.load(file);
    check(symbols.lookup("爱") != nullptr, tag + "shipped symbols");
    std::map<std::string, std::vector<std::string>> expected;
    std::map<std::string, size_t> ordinaryCounts;
    std::map<std::string, std::string> chineseHeads;
    auto expect = [&](const std::string &raw, const std::string &text,
                      int limit, const std::string &also = "") {
        typeRaw(tf, uuid, ic, raw);
        auto list = getCandidates(ic);
        ordinaryCounts[raw] = list.size();
        int i = indexOf(list, text);
        check(i >= 0 && i < limit,
              tag + raw + " offers " + text + " index=" + std::to_string(i));
        // Only compare the tested prefix. Lower classical alternatives can
        // differ on tied LibIME scores between independent decodes.
        if (!also.empty()) {
            const int other = indexOf(list, also);
            check(other >= 0 && other < 5, tag + raw + " preserves " + also);
            i = std::max(i, other);
        }
        if (i >= 0)
            list.resize(i + 1);
        expected[raw] = list;
        return list;
    };
    cfg.setValueByPath("SymbolsEnabled", "False");
    pinyin->setConfig(cfg);
    const std::string_view name = spec.label;
    const std::string head = name == "Ziguang" ? "吃"
                             : name == "ABC"   ? "之"
                                               : "爱";
    for (const auto &[raw, first, second] :
         std::vector<std::tuple<std::string, std::string, std::string>>{
             {"ai", head, "AI"},
             {"AI", "AI", "A"},
             {"Ai", "AI", "Ai"},
             {"aI", "AI", "aI"}}) {
        const auto list = expect(raw, first, 1, second);
        check(list.size() >= 2 && list[1] == second,
              tag + raw + " second " + second);
    }
    struct Phrase {
        const char *text;
        std::vector<std::string> syllables;
    };
    for (const auto &phrase :
         std::vector<Phrase>{{"AI模型", {"mo", "xing"}},
                             {"AI助手", {"zhu", "shou"}},
                             {"AI工具", {"gong", "ju"}},
                             {"AI技术", {"ji", "shu"}},
                             {"AI生成", {"sheng", "cheng"}},
                             {"AI应用", {"ying", "yong"}},
                             {"AI编程", {"bian", "cheng"}}}) {
        const auto keys = encodeSyllables(phrase.syllables, sp.get());
        expect("ai" + keys, phrase.text, 2);
        for (const std::string prefix : {"Ai", "aI"}) {
            expect(prefix + keys, phrase.text, 1,
                   prefix + std::string(phrase.text).substr(2));
        }
    }
    if (!spec.isCustom) {
        std::ifstream words(TESTING_SOURCE_DIR
                            "/data-licenses/english/common.allow");
        std::string word;
        std::set<std::string> seen;
        while (std::getline(words, word)) {
            if (word.empty() || word.front() == '#')
                continue;
            seen.insert(word);
            const auto list = expect(word, word, 3);
            if (isStrongChinese(word, spec.isShuangpin, sp)) {
                chineseHeads[word] = list.empty() ? "" : list.front();
            }
        }
        check(seen.size() == 169, tag + "169 distinct common words");
    }
    if (!sp || (spec.builtin == libime::ShuangpinBuiltinProfile::Ziranma &&
                !spec.isCustom)) {
        expect("agent", "agent", 3);
        expect(encodeSyllables({"xie"}, sp.get()) + "agent", "写agent", 5);
        expect(encodeSyllables({"yong"}, sp.get()) + "agent", "用agent", 5);
        auto raw = encodeSyllables({"wo"}, sp.get()) + "ai";
        typeRaw(tf, uuid, ic, raw);
        const auto list = getCandidates(ic);
        check(indexOf(list, "我AI") < 0 && indexOf(list, "我ai") < 0,
              tag + "R1 inside " + raw);
    }
    cfg.setValueByPath("SymbolsEnabled", "True");
    pinyin->setConfig(cfg);
    for (const auto &[raw, list] : expected) {
        typeRaw(tf, uuid, ic, raw);
        auto visible = getCandidates(ic);
        // Only the tested ordinary prefix is stable across decodes. Check
        // its symbols separately even when they land beyond that prefix.
        auto expanded = list;
        std::vector<std::string> deferred;
        size_t index = 0;
        bool first = true;
        for (const auto &item : list) {
            ++index;
            if (const auto *extra = symbols.lookup(item)) {
                for (const auto &symbol : referenceSymbols(*extra)) {
                    if (first || index >= pageSize) {
                        expanded.insert(expanded.begin() + index++, symbol);
                        first = false;
                    } else {
                        deferred.push_back(symbol);
                    }
                }
            }
        }
        const auto boundary = std::min(pageSize, ordinaryCounts.at(raw) + 1);
        if (expanded.size() >= boundary) {
            expanded.insert(expanded.begin() + boundary, deferred.begin(),
                            deferred.end());
            deferred.clear();
        }
        check(
            !expanded.empty() && visible.size() >= expanded.size() &&
                std::equal(expanded.begin(), expanded.end(), visible.begin()) &&
                (deferred.empty() ||
                 (visible.size() >= boundary + deferred.size() &&
                  std::equal(deferred.begin(), deferred.end(),
                             visible.begin() + boundary))),
            tag + raw + " visible order with symbols");
    }
    cfg.setValueByPath("SpellEnabled", "False");
    pinyin->setConfig(cfg);
    // The classical decoder can include literal letters even in a strong
    // reading (Xiaohe table -> 他bl恶). Preserve its exact first candidate.
    for (const auto &[word, head] : chineseHeads) {
        typeRaw(tf, uuid, ic, word);
        const auto classical = getCandidates(ic);
        check(!classical.empty() && hasHan(head) && classical.front() == head,
              tag + word + " preserves Chinese first");
    }
    for (const auto &[raw, text] :
         std::vector<std::pair<std::string, std::string>>{
             {"ai", "AI"},
             {"report", "report"},
             {"ai" + encodeSyllables({"mo", "xing"}, sp.get()), "AI模型"}}) {
        typeRaw(tf, uuid, ic, raw);
        check(indexOf(getCandidates(ic), text) < 0,
              tag + raw + " SpellEnabled off");
    }
}

constexpr char seed[] = "#schema=1\nai\t7\t100\t200\tAI\n";

std::string readLearning(const std::filesystem::path &path) {
    std::ifstream in(path);
    return {std::istreambuf_iterator<char>(in), {}};
}

void testLearning(Instance *instance, AddonInstance *tf, const ICUUID &uuid,
                  InputContext *ic, bool seeded) {
    const auto path = std::filesystem::path(std::getenv("FCITX_DATA_HOME")) /
                      "pinyin" / "mixed_english_user.tsv";
    typeRaw(tf, uuid, ic, "aimoxing");
    const auto custom = getCandidates(ic);
    check(indexOf(custom, "我的模型") == 0 && indexOf(custom, "AI模型") == 1,
          "user customphrase precedes system phrase");
    auto select = [tf, uuid, ic](const std::string &raw,
                                 const std::string &text) {
        typeRaw(tf, uuid, ic, raw);
        auto list = getCandidates(ic);
        auto idx = indexOf(list, text);
        check(idx >= 0 && idx < 3, raw + " selection");
        if (raw == "ai")
            check(idx == 1 && list[0] == "爱", "learned ai retains 爱 AI");
        if (idx < 0)
            return;
        tf->call<ITestFrontend::pushCommitExpectation>(text);
        ic->inputPanel()
            .candidateList()
            ->toBulk()
            ->candidateFromAll(idx)
            .select(ic);
    };
    select("ai", "AI");
    // English persistence runs on the dispatcher. Observe each selection
    // after its queued work and before the next selection can write.
    instance->eventDispatcher().schedule([instance, path, seeded, select] {
        check(seeded ? readLearning(path) == seed
                     : !std::filesystem::exists(path),
              "AI does not write English learning");
        select("report", "report");
        instance->eventDispatcher().schedule([instance, path, seeded] {
            const auto data = readLearning(path);
            check(data.starts_with(seeded ? seed : "#schema=1\nreport\t") &&
                      data.find("\nreport\t1\t") != std::string::npos &&
                      data.ends_with("\treport\n"),
                  "report learned and previous ai entry loaded and preserved");
            instance->exit();
        });
    });
}

// Compare mixed top-1 to the classical decoder in the same fresh profile.
// The review also compares these streams to the previous shipped resources.
void testChinese(AddonInstance *pinyin, AddonInstance *tf, const ICUUID &uuid,
                 InputContext *ic, const ProfileSpec &spec, RawConfig cfg,
                 const libime::ShuangpinProfile *sp) {
    const std::string name = spec.label;
    if (name != "FullPinyin" && name != "Ziranma" && name != "Xiaohe" &&
        name != "MS")
        return;
    std::vector<std::string> keys;
    auto encode = [&](std::string reading) {
        std::istringstream in(reading);
        std::vector<std::string> syllables;
        for (std::string s; in >> s;)
            syllables.push_back(s);
        keys.push_back(encodeSyllables(syllables, sp));
    };
    std::ifstream in(TESTING_SOURCE_DIR "/test/r59-readings.txt");
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.front() != '#')
            encode(line);
    }
    check(keys.size() >= 500, "Chinese word coverage");
    const auto words = keys.size();
    for (const char *subject :
         {"wo", "ni", "ta", "wo men", "ta men", "xiao wang", "xiao li",
          "lao shi", "tong shi", "jing li"}) {
        for (const char *predicate :
             {"jin tian shang ban",    "ming tian xiu xi",
              "zheng zai kai hui",     "yi jing dao le",
              "yao qu bei jing",       "xiang he ka fei",
              "gang gang hui lai",     "hai zai gong zuo",
              "zhun bei chu fa",       "zai deng che",
              "xi huan yin yue",       "xu yao bang zhu",
              "zheng zai xie bao gao", "shou dao le you jian",
              "xia wu you kong",       "wan shang jia ban",
              "qu guo shang hai",      "mei you wen ti",
              "ke yi chu fa le",       "xiang mai dian nao"}) {
            encode(std::string(subject) + " " + predicate);
        }
    }
    check(keys.size() - words == 200, "Chinese sentence coverage");
    std::vector<std::string> heads;
    for (const char *setting : {"classical", "False", "True"}) {
        const bool classical = std::string_view(setting) == "classical";
        cfg.setValueByPath("SpellEnabled", classical ? "False" : "True");
        cfg.setValueByPath("SymbolsEnabled", classical ? "False" : setting);
        pinyin->setConfig(cfg);
        for (size_t i = 0; i < keys.size(); ++i) {
            typeRaw(tf, uuid, ic, keys[i]);
            const auto list = ic->inputPanel().candidateList();
            const auto head = list && !list->empty()
                                  ? list->candidate(0).text().toString()
                                  : std::string{};
            if (classical)
                heads.push_back(head);
            else
                check(!head.empty() && head == heads[i],
                      name + " " + keys[i] + " symbols=" + setting +
                          " expected " + heads[i] + " got " + head);
        }
    }
}

void runSuite(Instance *instance, std::string mode) {
    instance->eventDispatcher().schedule([instance, mode]() {
        auto *pinyin = instance->addonManager().addon("pinyin", true);
        FCITX_ASSERT(pinyin);
        auto *tf = instance->addonManager().addon("testfrontend");
        FCITX_ASSERT(tf);

        auto group = instance->inputMethodManager().currentGroup();
        group.inputMethodList().clear();
        group.inputMethodList().push_back(InputMethodGroupItem("keyboard-us"));
        group.inputMethodList().push_back(InputMethodGroupItem("pinyin"));
        group.inputMethodList().push_back(InputMethodGroupItem("shuangpin"));
        group.setDefaultInputMethod("");
        instance->inputMethodManager().setGroup(std::move(group));

        auto uuid = tf->call<ITestFrontend::createInputContext>("r59profiles");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(ic);

        const std::vector<ProfileSpec> profiles = {
            {"FullPinyin", "pinyin", "Ziranma", false, false,
             libime::ShuangpinBuiltinProfile::Ziranma},
            {"Ziranma", "shuangpin", "Ziranma", true, false,
             libime::ShuangpinBuiltinProfile::Ziranma},
            {"MS", "shuangpin", "MS", true, false,
             libime::ShuangpinBuiltinProfile::MS},
            {"Ziguang", "shuangpin", "Ziguang", true, false,
             libime::ShuangpinBuiltinProfile::Ziguang},
            {"ABC", "shuangpin", "ABC", true, false,
             libime::ShuangpinBuiltinProfile::ABC},
            {"Zhongwenzhixing", "shuangpin", "Zhongwenzhixing", true, false,
             libime::ShuangpinBuiltinProfile::Zhongwenzhixing},
            {"PinyinJiajia", "shuangpin", "PinyinJiajia", true, false,
             libime::ShuangpinBuiltinProfile::PinyinJiajia},
            {"Xiaohe", "shuangpin", "Xiaohe", true, false,
             libime::ShuangpinBuiltinProfile::Xiaohe},
            {"GB", "shuangpin", "GB Standard", true, false,
             libime::ShuangpinBuiltinProfile::GB},
            {"Custom(sp.dat)", "shuangpin", "Custom", true, true,
             libime::ShuangpinBuiltinProfile::Ziranma},
        };

        struct OwnerWord {
            const char *word;
            std::vector<std::string> syllables;
        };
        const std::vector<OwnerWord> ownerWords = {
            {"但是", {"dan", "shi"}},
            {"房地产", {"fang", "di", "chan"}},
            {"董事长", {"dong", "shi", "zhang"}},
            {"判决方向", {"pan", "jue", "fang", "xiang"}},
            {"知识产权", {"zhi", "shi", "chan", "quan"}},
            {"非常好", {"fei", "chang", "hao"}},
        };

        // Page size defaults to 5 in Fcitx5 PinyinConfig.
        constexpr int kPageSize = 5;

        for (const auto &spec : profiles) {
            RawConfig cfg;
            cfg.setValueByPath("PageSize", std::to_string(kPageSize));
            cfg.setValueByPath("VAsQuickphrase", "False");
            cfg.setValueByPath("SpellEnabled", "True");
            cfg.setValueByPath("Fuzzy/Correction", "None");
            cfg.setValueByPath("ShuangpinProfile", spec.configValue);
            pinyin->setConfig(cfg);
            instance->setCurrentInputMethod(ic, spec.imName, true);

            std::shared_ptr<libime::ShuangpinProfile> sp;
            if (spec.isShuangpin) {
                if (spec.isCustom) {
                    std::istringstream ss(kCustomSpDat);
                    sp = std::make_shared<libime::ShuangpinProfile>(ss);
                } else {
                    sp = std::make_shared<libime::ShuangpinProfile>(
                        spec.builtin);
                }
            }
            if (mode == "chinese") {
                testChinese(pinyin, tf, uuid, ic, spec, cfg, sp.get());
                continue;
            }
            if (mode == "common") {
                testCommon(pinyin, tf, uuid, ic, spec, cfg, kPageSize, sp);
                continue;
            }
            if (mode == "learning" || mode == "seeded") {
                cfg.setValueByPath("SymbolsEnabled", "False");
                pinyin->setConfig(cfg);
                testLearning(instance, tf, uuid, ic, mode == "seeded");
                return;
            }
            const int checksBeforeProfile = totalChecks;
            const int failuresBeforeProfile = totalFailures;
            const std::string tag = std::string("[") + spec.label + "] ";

            // 0. Basic single-syllable sanity: le -> 了 on page 1.
            {
                const std::string leKeys = encodeSyllables({"le"}, sp.get());
                typeRaw(tf, uuid, ic, leKeys);
                const auto cands = getCandidates(ic);
                const int idx = indexOf(cands, "了");
                check(idx >= 0 && idx < kPageSize,
                      tag + "了 (" + leKeys + ") on page 1 (idx=" +
                          std::to_string(idx) + ")");
            }

            // 1. Owner examples: intended word on page 1, no fused candidate on page 1.
            for (const auto &ow : ownerWords) {
                const std::string keys =
                    encodeSyllables(ow.syllables, sp.get());
                typeRaw(tf, uuid, ic, keys);
                const auto cands = getCandidates(ic);
                const int idx = indexOf(cands, ow.word);
                check(idx >= 0 && idx < kPageSize,
                      tag + ow.word + " (" + keys + ") on page 1 (idx=" +
                          std::to_string(idx) + ")");
                bool fusedOnPage1 = false;
                const int limit =
                    std::min<int>(kPageSize, static_cast<int>(cands.size()));
                for (int i = 0; i < limit; ++i) {
                    if (isFusedCandidate(cands[i])) {
                        fusedOnPage1 = true;
                        std::fprintf(stderr, "  fused on page 1: %s%s [%d]=%s\n",
                                     tag.c_str(), keys.c_str(), i,
                                     cands[i].c_str());
                    }
                }
                check(!fusedOnPage1,
                      tag + ow.word + " (" + keys +
                          ") has no fused candidate on page 1");
            }

            // 2. Uppercase UI inside 董事长's keys offers 东UI章-style fused
            //    output only when typed uppercase; typing 董事长's lowercase
            //    keys (and lowercase dong+ui+zhang when ui is a valid syllable
            //    under the profile) offers no fused candidate on page 1.
            {
                const std::string kDong = encodeSyllables({"dong"}, sp.get());
                const std::string kShi = encodeSyllables({"shi"}, sp.get());
                const std::string kZhang = encodeSyllables({"zhang"}, sp.get());
                const std::string upperKeys = kDong + "UI" + kZhang;
                const std::string lowerKeys = kDong + kShi + kZhang;

                typeRaw(tf, uuid, ic, upperKeys);
                const auto upperCands = getCandidates(ic);
                bool hasUpperFused = false;
                const int upperLimit = std::min<int>(
                    kPageSize, static_cast<int>(upperCands.size()));
                for (int i = 0; i < upperLimit; ++i) {
                    if (isFusedCandidate(upperCands[i]) &&
                        upperCands[i].find("UI") != std::string::npos) {
                        hasUpperFused = true;
                        break;
                    }
                }
                check(hasUpperFused,
                      tag + "uppercase " + upperKeys +
                          " offers UI fused candidate on page 1");

                typeRaw(tf, uuid, ic, lowerKeys);
                const auto lowerCands = getCandidates(ic);
                bool hasLowerFused = false;
                const int lowerLimit = std::min<int>(
                    kPageSize, static_cast<int>(lowerCands.size()));
                for (int i = 0; i < lowerLimit; ++i) {
                    if (isFusedCandidate(lowerCands[i])) {
                        hasLowerFused = true;
                        std::fprintf(stderr, "  lower fused %s%s [%d]=%s\n",
                                     tag.c_str(), lowerKeys.c_str(), i,
                                     lowerCands[i].c_str());
                        break;
                    }
                }
                check(!hasLowerFused,
                      tag + "lowercase " + lowerKeys +
                          " offers no fused candidate on page 1");
            }

            // 3. mac -> Mac, fob -> FOB, etf -> ETF.
            for (const auto &[raw, expected] :
                 std::vector<std::pair<std::string, std::string>>{
                     {"mac", "Mac"}, {"fob", "FOB"}, {"etf", "ETF"}}) {
                typeRaw(tf, uuid, ic, raw);
                const auto cands = getCandidates(ic);
                const int idx = indexOf(cands, expected);
                check(idx >= 0 && idx < kPageSize,
                      tag + raw + " -> " + expected + " on page 1 (idx=" +
                          std::to_string(idx) + ")");
            }

            // 4. 我想买iPhone (wo xiang mai + iphone) keeps a page-1 fused
            //    candidate; partial completion wo xiang mai + ipho gives
            //    我想买iPhone at index <= 1 (R3); wo xiang mai + iph gives no
            //    page-1 fused candidate containing iPhone (R1).
            {
                const std::string prefixKeys =
                    encodeSyllables({"wo", "xiang", "mai"}, sp.get());
                const std::string keys = prefixKeys + "iphone";
                typeRaw(tf, uuid, ic, keys);
                const auto cands = getCandidates(ic);
                bool hasIphoneFused = false;
                const int limit =
                    std::min<int>(kPageSize, static_cast<int>(cands.size()));
                for (int i = 0; i < limit; ++i) {
                    if (isFusedCandidate(cands[i]) &&
                        cands[i].find("iPhone") != std::string::npos) {
                        hasIphoneFused = true;
                        break;
                    }
                }
                check(hasIphoneFused,
                      tag + "我想买iPhone (" + keys +
                          ") keeps a page-1 fused candidate");

                // R3: 4-letter final completion (ipho) -> 我想买iPhone at index <= 1.
                const std::string iphoKeys = prefixKeys + "ipho";
                typeRaw(tf, uuid, ic, iphoKeys);
                const auto iphoCands = getCandidates(ic);
                const int iphoIdx = indexOf(iphoCands, "我想买iPhone");
                if (iphoIdx < 0 || iphoIdx > 1) {
                    std::fprintf(stderr, "  page-1 for %s%s:\n", tag.c_str(),
                                 iphoKeys.c_str());
                    const int lim = std::min<int>(
                        kPageSize, static_cast<int>(iphoCands.size()));
                    for (int i = 0; i < lim; ++i) {
                        std::fprintf(stderr, "    [%d] %s\n", i,
                                     iphoCands[i].c_str());
                    }
                }
                check(iphoIdx >= 0 && iphoIdx <= 1,
                      tag + "我想买iPhone (" + iphoKeys +
                          ") at index <= 1 (idx=" + std::to_string(iphoIdx) +
                          ")");

                // R1: 3-letter lowercase segment (iph) -> no page-1 fused
                // candidate containing iPhone.
                const std::string iphKeys = prefixKeys + "iph";
                typeRaw(tf, uuid, ic, iphKeys);
                const auto iphCands = getCandidates(ic);
                bool iphFusedIphone = false;
                const int iphLimit =
                    std::min<int>(kPageSize, static_cast<int>(iphCands.size()));
                for (int i = 0; i < iphLimit; ++i) {
                    if (isFusedCandidate(iphCands[i]) &&
                        iphCands[i].find("iPhone") != std::string::npos) {
                        iphFusedIphone = true;
                        break;
                    }
                }
                if (iphFusedIphone) {
                    std::fprintf(stderr, "  page-1 for %s%s:\n", tag.c_str(),
                                 iphKeys.c_str());
                    for (int i = 0; i < iphLimit; ++i) {
                        std::fprintf(stderr, "    [%d] %s\n", i,
                                     iphCands[i].c_str());
                    }
                }
                check(!iphFusedIphone,
                      tag + "wo xiang mai + iph (" + iphKeys +
                          ") has no page-1 fused candidate containing iPhone");
            }

            // 5. Non-lexicon lowercase words (interesting, umbrella, vacation):
            //    - Full Pinyin (and Shuangpin profiles where the leading letter
            //      is not a valid initial, e.g. Ziguang 'v', ABC 'i'/'u', where
            //      upstream LowerCaseMatchLetter emits classical single-letter
            //      candidates): complete candidate list with SpellEnabled=True
            //      must be byte-identical to SpellEnabled=False (mixed layer
            //      adds nothing anywhere), and no candidate in the whole list
            //      for `interesting` starts with "Intel" (R2).
            //    - All other Shuangpin profile/word pairs: page 1 contains no
            //      fused candidate (Han + ASCII letter) and no ASCII-only
            //      candidate of any length.
            {
                const std::vector<const char *> nonLexWords = {
                    "interesting", "umbrella", "vacation"};
                for (const char *word : nonLexWords) {
                    const bool classicalLetterFallback =
                        !spec.isShuangpin ||
                        (sp && !sp->validInitial().contains(word[0]));
                    if (classicalLetterFallback) {
                        typeRaw(tf, uuid, ic, word);
                        const auto withSpell = getCandidates(ic);

                        RawConfig offCfg = cfg;
                        offCfg.setValueByPath("SpellEnabled", "False");
                        pinyin->setConfig(offCfg);
                        typeRaw(tf, uuid, ic, word);
                        const auto withoutSpell = getCandidates(ic);

                        // Restore SpellEnabled=True for subsequent checks.
                        pinyin->setConfig(cfg);

                        const bool identical = (withSpell == withoutSpell);
                        if (!identical) {
                            std::fprintf(stderr,
                                         "  MISMATCH %s%s SpellEnabled=True (%zu) vs False (%zu)\n",
                                         tag.c_str(), word, withSpell.size(),
                                         withoutSpell.size());
                            for (std::size_t i = 0; i < withSpell.size(); ++i) {
                                std::fprintf(stderr, "    True [%zu] %s\n", i,
                                             withSpell[i].c_str());
                            }
                            for (std::size_t i = 0; i < withoutSpell.size();
                                 ++i) {
                                std::fprintf(stderr, "    False[%zu] %s\n", i,
                                             withoutSpell[i].c_str());
                            }
                        }
                        check(identical,
                              tag + word +
                                  " SpellEnabled=True is byte-identical to SpellEnabled=False");

                        if (!spec.isShuangpin &&
                            std::string_view(word) == "interesting") {
                            bool hasIntelPrefix = false;
                            for (const auto &c : withSpell) {
                                if (c.rfind("Intel", 0) == 0) {
                                    hasIntelPrefix = true;
                                    std::fprintf(stderr,
                                                 "  unexpected Intel* in %sinteresting: %s\n",
                                                 tag.c_str(), c.c_str());
                                }
                            }
                            check(!hasIntelPrefix,
                                  tag + "interesting has no Intel* candidate anywhere in list");
                        }
                    } else {
                        typeRaw(tf, uuid, ic, word);
                        const auto cands = getCandidates(ic);
                        bool badPage1 = false;
                        const int limit = std::min<int>(
                            kPageSize, static_cast<int>(cands.size()));
                        for (int i = 0; i < limit; ++i) {
                            const bool asciiOnly =
                                !cands[i].empty() && !hasHan(cands[i]) &&
                                hasAsciiLetter(cands[i]);
                            if (isFusedCandidate(cands[i]) || asciiOnly) {
                                badPage1 = true;
                                break;
                            }
                        }
                        if (badPage1) {
                            std::fprintf(stderr, "  page-1 for %s%s:\n",
                                         tag.c_str(), word);
                            for (int i = 0; i < limit; ++i) {
                                std::fprintf(stderr, "    [%d] %s\n", i,
                                             cands[i].c_str());
                            }
                        }
                        check(!badPage1,
                              tag + word +
                                  " has no fused or ASCII-only candidate on page 1");
                    }
                }
            }

            // 6. T恤 is offered; removed term 红Buff is not.
            {
                const std::string tKey =
                    "t" + encodeSyllables({"xu"}, sp.get());
                typeRaw(tf, uuid, ic, tKey);
                const auto cands = getCandidates(ic);
                const int idx = indexOf(cands, "T恤");
                check(idx >= 0 && idx < kPageSize,
                      tag + "T恤 (" + tKey + ") is offered on page 1 (idx=" +
                          std::to_string(idx) + ")");

                const std::string buffKey =
                    encodeSyllables({"hong"}, sp.get()) + "Buff";
                typeRaw(tf, uuid, ic, buffKey);
                const auto buffCands = getCandidates(ic);
                check(indexOf(buffCands, "红Buff") < 0,
                      tag + "removed term 红Buff (" + buffKey +
                          ") is not offered");

                // Separated full-pinyin system phrase lookup (F1): ka'laok and
                // kalaok both give 卡拉OK; mid-token separators do not match.
                if (!spec.isShuangpin) {
                    typeRaw(tf, uuid, ic, "kalaok");
                    check(indexOf(getCandidates(ic), "卡拉OK") >= 0 &&
                              indexOf(getCandidates(ic), "卡拉OK") < kPageSize,
                          tag + "kalaok offers 卡拉OK on page 1");
                    typeRaw(tf, uuid, ic, "ka'laok");
                    check(indexOf(getCandidates(ic), "卡拉OK") >= 0 &&
                              indexOf(getCandidates(ic), "卡拉OK") < kPageSize,
                          tag + "ka'laok offers 卡拉OK on page 1");
                    typeRaw(tf, uuid, ic, "ka'la'ok");
                    check(indexOf(getCandidates(ic), "卡拉OK") >= 0 &&
                              indexOf(getCandidates(ic), "卡拉OK") < kPageSize,
                          tag + "ka'la'ok offers 卡拉OK on page 1");
                    typeRaw(tf, uuid, ic, "dao'an'jia");
                    check(indexOf(getCandidates(ic), "到岸价") >= 0 &&
                              indexOf(getCandidates(ic), "到岸价") < kPageSize,
                          tag + "dao'an'jia offers 到岸价 on page 1");
                    typeRaw(tf, uuid, ic, "k'alaok");
                    check(indexOf(getCandidates(ic), "卡拉OK") < 0,
                          tag + "mid-syllable k'alaok does not offer 卡拉OK");
                    typeRaw(tf, uuid, ic, "kalao'k");
                    check(indexOf(getCandidates(ic), "卡拉OK") < 0,
                          tag + "mid-Latin kalao'k does not offer 卡拉OK");
                } else {
                    // Shuangpin lookup for 卡拉OK remains unaffected.
                    const std::string kalaSp =
                        encodeSyllables({"ka", "la"}, sp.get()) + "ok";
                    typeRaw(tf, uuid, ic, kalaSp);
                    const auto kalaCands = getCandidates(ic);
                    const int kalaIdx = indexOf(kalaCands, "卡拉OK");
                    check(kalaIdx >= 0 && kalaIdx < kPageSize,
                          tag + "卡拉OK (" + kalaSp +
                              ") is offered on page 1 (idx=" +
                              std::to_string(kalaIdx) + ")");
                }
            }

            // 7. R59 round 3 (R5/R6/R7/R8) at the product path.
            // A two-letter abbreviation whose letters are also a complete
            // reading under the active profile yields to Chinese when typed
            // lowercase (R8); the uppercase form still leads.
            auto isCompleteTwoLetter = [&](const std::string &raw) {
                if (!spec.isShuangpin) {
                    // Under full pinyin only "ai" is a complete 2-letter
                    // reading among {ip, ai}.
                    return raw == "ai";
                }
                return sp && sp->table().find(raw) != sp->table().end();
            };
            for (const std::string &raw :
                 {std::string("ip"), std::string("ai")}) {
                if (!isCompleteTwoLetter(raw)) {
                    continue;
                }
                std::string upper = raw;
                for (auto &ch : upper) {
                    ch = static_cast<char>(
                        std::toupper(static_cast<unsigned char>(ch)));
                }
                typeRaw(tf, uuid, ic, raw);
                const auto lowerCands = getCandidates(ic);
                const int lowerIdx = indexOf(lowerCands, raw);
                const int canonIdx = indexOf(lowerCands, upper);
                if (raw == "ai") {
                    check(canonIdx == 1 && hasHan(lowerCands[0]) &&
                              (lowerIdx < 0 || lowerIdx >= kPageSize),
                          tag + "whole-input ai phrase follows Chinese");
                } else {
                    check((lowerIdx < 0 || lowerIdx >= kPageSize) &&
                              (canonIdx < 0 || canonIdx >= kPageSize),
                          tag + "R8 " + raw +
                              " (complete reading) has no English candidate on "
                              "page 1");
                }
                typeRaw(tf, uuid, ic, upper);
                const int upperIdx = indexOf(getCandidates(ic), upper);
                check(upperIdx >= 0 && upperIdx < kPageSize,
                      tag + "R8 uppercase " + upper + " is offered on page 1 (idx=" +
                          std::to_string(upperIdx) + ")");
            }

            // R5: a whole-raw lowercase Completion of >= 4 letters leads;
            // R7: it does not emit a lowercase literal sibling.
            {
                typeRaw(tf, uuid, ic, "ipho");
                const auto cands = getCandidates(ic);
                const int idx = indexOf(cands, "iPhone");
                check(idx >= 0 && idx <= 1,
                      tag + "ipho iPhone at index <= 1 (idx=" +
                          std::to_string(idx) + ")");
                const int literal = indexOf(cands, "iphone");
                check(literal < 0 || literal >= kPageSize,
                      tag + "ipho has no lowercase iphone on page 1 (idx=" +
                          std::to_string(literal) + ")");
            }
            {
                typeRaw(tf, uuid, ic, "iph");
                const auto cands = getCandidates(ic);
                const int idx = indexOf(cands, "iPhone");
                check(idx < 0 || idx == static_cast<int>(cands.size()) - 1,
                      tag + "iph iPhone is Behind every classical candidate "
                            "(idx=" + std::to_string(idx) + ")");
                // A Behind candidate can only be kept off page 1 when the
                // classical list fills a page by itself. Full Pinyin and ABC
                // leave four letter-fallback candidates for "iph", so the
                // Behind iPhone is the fifth visible entry there.
                check(idx < 0 || idx >= kPageSize ||
                          static_cast<int>(cands.size()) <= kPageSize,
                      tag + "iph has no iPhone on page 1 when the page is full "
                            "(idx=" + std::to_string(idx) + ")");
                const int literal = indexOf(cands, "iphone");
                check(literal < 0 || literal >= kPageSize,
                      tag + "iph has no lowercase iphone on page 1 (idx=" +
                          std::to_string(literal) + ")");
            }

            // R7: a Completion does not mirror the typed lowercase literal;
            // an Exact/Canonical word still does (chatgpt below).
            for (const char *raw : {"chat", "chatg", "chatgp"}) {
                typeRaw(tf, uuid, ic, raw);
                const auto cands = getCandidates(ic);
                const int idx = indexOf(cands, "ChatGPT");
                // The exact word chat can also lead with a Han suffix.
                const bool afterChat =
                    idx == 2 && hasHan(cands[0]) &&
                    (std::string_view(raw) == "chat"
                         ? cands[1] == "chat"
                         : cands[1].starts_with("chat") && hasHan(cands[1]));
                check((idx >= 0 && idx <= 1) || afterChat,
                      tag + raw + " ChatGPT leads or follows chat (idx=" +
                          std::to_string(idx) + ")");
                const int literal = indexOf(cands, "chatgpt");
                check(literal < 0 || literal >= kPageSize,
                      tag + raw + " has no lowercase chatgpt on page 1 (idx=" +
                          std::to_string(literal) + ")");
            }
            {
                typeRaw(tf, uuid, ic, "chatgpt");
                const auto cands = getCandidates(ic);
                const int canon = indexOf(cands, "ChatGPT");
                const int literal = indexOf(cands, "chatgpt");
                check(canon >= 0 && canon < kPageSize && literal >= 0 &&
                          literal < kPageSize,
                      tag + "chatgpt keeps ChatGPT and chatgpt on page 1 (idx=" +
                          std::to_string(canon) + "," +
                          std::to_string(literal) + ")");
            }

            // R3/R5/R7 with a Chinese head: 我想买iPhone leads and has no
            // lowercase literal.
            {
                const std::string prefixKeys =
                    encodeSyllables({"wo", "xiang", "mai"}, sp.get());
                typeRaw(tf, uuid, ic, prefixKeys + "ipho");
                const auto cands = getCandidates(ic);
                const int idx = indexOf(cands, "我想买iPhone");
                check(idx >= 0 && idx <= 1,
                      tag + "wo+ipho 我想买iPhone at index <= 1 (idx=" +
                          std::to_string(idx) + ")");
                const int literal = indexOf(cands, "我想买iphone");
                check(literal < 0 || literal >= kPageSize,
                      tag + "wo+ipho has no 我想买iphone on page 1 (idx=" +
                          std::to_string(literal) + ")");
            }

            // A whole-raw capitalized typo is a Correction: it stays Behind
            // under the whole-word rule and must not lead.
            {
                typeRaw(tf, uuid, ic, "Githbu");
                const auto cands = getCandidates(ic);
                const int idx = indexOf(cands, "GitHub");
                check(idx != 0,
                      tag + "whole-raw correction Githbu does not lead (idx=" +
                          std::to_string(idx) + ")");
            }

            // R6: a prefix with two lexicon completions (google/googlebot)
            // leads with only the first; the rest are Behind.
            {
                typeRaw(tf, uuid, ic, "goog");
                const auto cands = getCandidates(ic);
                auto isGoogCompletion = [](const std::string &text) {
                    static constexpr std::string_view prefix = "goog";
                    if (text.size() <= prefix.size() || hasHan(text)) {
                        return false;
                    }
                    for (std::size_t i = 0; i < prefix.size(); ++i) {
                        if (std::tolower(static_cast<unsigned char>(text[i])) !=
                            prefix[i]) {
                            return false;
                        }
                    }
                    return hasAsciiLetter(text);
                };
                int totalCompletions = 0;
                int pageCompletions = 0;
                for (std::size_t i = 0; i < cands.size(); ++i) {
                    if (!isGoogCompletion(cands[i])) {
                        continue;
                    }
                    ++totalCompletions;
                    if (static_cast<int>(i) < kPageSize) {
                        ++pageCompletions;
                    }
                }
                check(totalCompletions >= 2,
                      tag + "goog precondition: at least two completions in the "
                            "list (count=" + std::to_string(totalCompletions) +
                          ")");
                check(pageCompletions <= 1,
                      tag + "goog has at most one completion on page 1 "
                            "(count=" + std::to_string(pageCompletions) + ")");
            }

            // 8. R59 common developer/AI word restoration (v0.1.3-fusion.15):
            // the curated allow-list words are typeable in Ziranma and full
            // Pinyin, and do not surface Latin in the full-pinyin "women"
            // head rows.
            if (std::string_view(spec.label) == "FullPinyin" ||
                std::string_view(spec.label) == "Ziranma") {
                for (const char *word :
                     {"merge", "server", "deploy", "commit", "prompt"}) {
                    typeRaw(tf, uuid, ic, word);
                    const auto cands = getCandidates(ic);
                    const int idx = indexOf(cands, word);
                    check(idx >= 0 && idx < 3,
                          tag + word + " is in the top 3 (idx=" +
                              std::to_string(idx) + ")");
                }
            }
            if (std::string_view(spec.label) == "FullPinyin") {
                typeRaw(tf, uuid, ic, "women");
                const auto cands = getCandidates(ic);
                bool latinInHead = false;
                const int limit =
                    std::min<int>(kPageSize, static_cast<int>(cands.size()));
                for (int i = 0; i < limit; ++i) {
                    if (hasAsciiLetter(cands[i])) {
                        latinInHead = true;
                        break;
                    }
                }
                check(!latinInHead,
                      tag + "women keeps no Latin candidate in its head rows");
            }

            std::fprintf(stderr, "R59PROFILE %-16s checks=%d failures=%d\n",
                         spec.label, totalChecks - checksBeforeProfile,
                         totalFailures - failuresBeforeProfile);
        }

        if (mode == "common" || mode == "chinese") {
            instance->exit();
            return;
        }
        // 7. System phrase lookup does not misfire across profiles:
        //    到岸价 under Ziranma vs Xiaohe (keys differ; each profile offers
        //    到岸价 for its own key and NOT for the other profile's key).
        {
            libime::ShuangpinProfile zrm(
                libime::ShuangpinBuiltinProfile::Ziranma);
            libime::ShuangpinProfile xh(
                libime::ShuangpinBuiltinProfile::Xiaohe);
            const std::string zrmKey =
                encodeSyllables({"dao", "an", "jia"}, &zrm);
            const std::string xhKey =
                encodeSyllables({"dao", "an", "jia"}, &xh);
            check(zrmKey != xhKey,
                  "misfire precondition: Ziranma and Xiaohe keys for 到岸价 differ");

            // Under Xiaohe, typing Ziranma's key must NOT offer 到岸价.
            RawConfig cfg;
            cfg.setValueByPath("PageSize", "5");
            cfg.setValueByPath("VAsQuickphrase", "False");
            cfg.setValueByPath("Fuzzy/Correction", "None");
            cfg.setValueByPath("ShuangpinProfile", "Xiaohe");
            pinyin->setConfig(cfg);
            instance->setCurrentInputMethod(ic, "shuangpin", true);

            typeRaw(tf, uuid, ic, xhKey);
            check(indexOf(getCandidates(ic), "到岸价") >= 0,
                  "Xiaohe key (" + xhKey + ") offers 到岸价 under Xiaohe");
            typeRaw(tf, uuid, ic, zrmKey);
            check(indexOf(getCandidates(ic), "到岸价") < 0,
                  "Ziranma key (" + zrmKey + ") does not misfire 到岸价 under Xiaohe");

            // Under Ziranma, typing Xiaohe's key must NOT offer 到岸价.
            cfg.setValueByPath("ShuangpinProfile", "Ziranma");
            pinyin->setConfig(cfg);
            typeRaw(tf, uuid, ic, zrmKey);
            check(indexOf(getCandidates(ic), "到岸价") >= 0,
                  "Ziranma key (" + zrmKey + ") offers 到岸价 under Ziranma");
            typeRaw(tf, uuid, ic, xhKey);
            check(indexOf(getCandidates(ic), "到岸价") < 0,
                  "Xiaohe key (" + xhKey + ") does not misfire 到岸价 under Ziranma");
        }

        std::fprintf(stderr, "R59PROFILES SUMMARY checks=%d failures=%d\n",
                     totalChecks, totalFailures);
        instance->exit();
    });
}

} // namespace

int main(int argc, char **argvIn) {
    const std::string mode = argc == 2 ? argvIn[1] : "";
    if (!mode.empty() && mode != "chinese" && mode != "common" &&
        mode != "learning" && mode != "seeded")
        return 2;
    // Stage the custom sp.dat in a test-local config home and configure
    // Fcitx5's standard environment variables BEFORE StandardPaths::global()
    // is constructed, so StandardPaths PkgConfig resolves "pinyin/sp.dat"
    // without touching user or system directories.
    const std::filesystem::path cfgRoot =
        std::filesystem::path(TESTING_BINARY_DIR) / "test" /
        ("r59-custom-cfg" + mode);
    const auto dataRoot = cfgRoot / "data";
    if (!mode.empty()) {
        const auto dir = dataRoot / "pinyin";
        std::filesystem::create_directories(dir);
        std::filesystem::copy_file(
            TESTING_SOURCE_DIR "/im/pinyin/symbols", dir / "symbols",
            std::filesystem::copy_options::overwrite_existing);
        if (mode == "learning" || mode == "seeded") {
            std::ofstream(dir / "customphrase") << "aimoxing,1=我的模型\n";
            const auto path = dir / "mixed_english_user.tsv";
            if (mode == "seeded")
                std::ofstream(path) << seed;
            else
                std::filesystem::remove(path);
        }
    }
    std::filesystem::create_directories(cfgRoot / "pinyin");
    {
        std::ofstream out(cfgRoot / "pinyin" / "sp.dat", std::ios::binary);
        out << kCustomSpDat;
    }
    const std::string addonDirs =
        std::string(TESTING_BINARY_DIR) + "/bin:" +
        StandardPaths::fcitxPath("addondir").string();
    const std::string dataDirs =
        std::string(TESTING_BINARY_DIR) + "/test:" +
        TESTING_BINARY_DIR + "/im:" +
        TESTING_BINARY_DIR + "/modules:" +
        TESTING_SOURCE_DIR + "/modules:" +
        StandardPaths::fcitxPath("pkgdatadir").string() + ":" +
        StandardPaths::fcitxPath("pkgdatadir", "testing").string();
    setenv("SKIP_FCITX_PATH", "1", 1);
    setenv("FCITX_ADDON_DIRS", addonDirs.c_str(), 1);
    setenv("FCITX_DATA_DIRS", dataDirs.c_str(), 1);
    setenv("FCITX_DATA_HOME",
           mode.empty() ? "/Invalid/Path" : dataRoot.string().c_str(), 1);
    setenv("FCITX_CONFIG_HOME", cfgRoot.c_str(), 1);

    char arg0[] = "testr59profiles";
    char arg1[] = "--disable=all";
    char arg2[] = "--enable=testim,testfrontend,pinyin,punctuation,"
                  "pinyinhelper,spell,quickphrase";
    char *argv[] = {arg0, arg1, arg2};
    fcitx::Log::setLogRule("default=3,pinyin=3");
    Instance instance(FCITX_ARRAY_SIZE(argv), argv);
    instance.addonManager().registerDefaultLoader(nullptr);
    runSuite(&instance, mode);
    instance.exec();
    if (!mode.empty())
        std::fprintf(stderr, "R59 %s checks=%d failures=%d\n", mode.c_str(),
                     totalChecks, totalFailures);
    return totalFailures == 0 ? 0 : 1;
}
