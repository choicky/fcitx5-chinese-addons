/*
 * SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "chinesearcoracle.h"
#include "phrase_table.h"

#include <libime/pinyin/pinyinencoder.h>
#include <libime/pinyin/shuangpinprofile.h>

#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace pinyin;

namespace {

int failures = 0;

void check(bool cond, const char *what) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

// Derive one valid Shuangpin key for a token sequence directly from LibIME's
// ShuangpinProfile (never hand-written per-profile tables).
std::string encodeTokensForProfile(const std::vector<PhraseToken> &tokens,
                                   const libime::ShuangpinProfile *profile) {
    if (profile == nullptr) {
        std::string out;
        for (const auto &tok : tokens) {
            out += tok.value;
        }
        return out;
    }
    std::map<std::string, std::string> sylToCode;
    for (const auto &[code, mmap] : profile->table()) {
        for (const auto &[syl, flags] : mmap) {
            if (flags == libime::PinyinFuzzyFlag::None) {
                sylToCode.try_emplace(syl.toString(), code);
            }
        }
    }
    std::string out;
    for (const auto &tok : tokens) {
        if (tok.kind == PhraseToken::Kind::Latin) {
            out += tok.value;
        } else {
            auto it = sylToCode.find(tok.value);
            if (it == sylToCode.end()) {
                return {};
            }
            out += it->second;
        }
    }
    return out;
}

bool isValidLibimeSyllable(const std::string &syl) {
    const auto matches = libime::PinyinEncoder::stringToSyllablesWithFuzzyFlags(
        syl, nullptr, libime::PinyinFuzzyFlag::None);
    for (const auto &[init, finals] : matches) {
        if (init == libime::PinyinInitial::Invalid) {
            continue;
        }
        for (const auto &[fin, flags] : finals) {
            if (flags == libime::PinyinFuzzyFlag::None &&
                fin != libime::PinyinFinal::Invalid &&
                !libime::PinyinEncoder::isFinalLetter(fin) &&
                libime::PinyinSyllable(init, fin).toString() == syl) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

int main() {
    // 1. Unit tests for PhraseTable parser and failure behaviour.
    {
        PhraseTable table;
        std::istringstream input(
            "# profile-independent system phrases\n"
            "l:t p:xu\tT恤\n"
            "p:qi p:quan\t期权\n"
            "p:dao p:an p:jia\t到岸价\n"
            "l:st p:gu\tST股\n");
        check(table.load(input), "well-formed token table loads");
        check(table.size() == 4, "all four entries are kept");

        LibIMEChineseArcOracle pyOracle(ChineseInputMode::Pinyin);
        const auto *tFull = table.lookup("txu", &pyOracle);
        check(tFull != nullptr && *tFull == "T恤",
              "full-pinyin txu resolves to T恤");
        const auto *tUpper = table.lookup("Txu", &pyOracle);
        check(tUpper != nullptr && *tUpper == "T恤",
              "Latin token matches case-insensitively (Txu -> T恤)");
        const auto *daoFull = table.lookup("daoanjia", &pyOracle);
        check(daoFull != nullptr && *daoFull == "到岸价",
              "full-pinyin daoanjia resolves to 到岸价");
        check(table.lookup("daanjia", &pyOracle) == nullptr,
              "typo daanjia does not match 到岸价");
        check(table.lookup("nope", &pyOracle) == nullptr,
              "unknown key is absent");

        // Legacy Ziranma-keyed 3-column format is retired outright.
        std::istringstream legacy("s\ttxu\tT恤\n");
        check(!table.load(legacy),
              "retired 3-column Ziranma format is rejected");
        check(table.empty(), "failed load clears table");

        std::istringstream badToken("x:foo\tBad\n");
        check(!table.load(badToken), "unknown token prefix fails load");
        check(table.empty(), "failed load leaves table empty");

        std::istringstream upperToken("l:T p:xu\tT恤\n");
        check(!table.load(upperToken), "non-lowercase token fails load");
    }

    // 2. Shipped im/pinyin/cn_en_phrases.tsv integrity + LibIME validation
    //    across full pinyin and all 8 built-in LibIME Shuangpin profiles.
    PhraseTable shipped;
    {
        std::ifstream in(FUSION_CN_EN_PHRASES_PATH);
        check(in.is_open(), "shipped cn_en_phrases.tsv opens");
        check(shipped.load(in), "shipped cn_en_phrases.tsv loads cleanly");
        check(shipped.size() > 250, "shipped phrase table is non-trivial");

        bool allSyllablesValid = true;
        bool hasRemovedBuff = false;
        bool hasRemovedAdult = false;
        for (const auto &entry : shipped.entries()) {
            if (entry.text == "红Buff") {
                hasRemovedBuff = true;
            }
            if (entry.text == "A片" || entry.text == "H罩杯") {
                hasRemovedAdult = true;
            }
            for (const auto &tok : entry.tokens) {
                if (tok.kind == PhraseToken::Kind::Pinyin &&
                    !isValidLibimeSyllable(tok.value)) {
                    std::fprintf(stderr,
                                 "FAIL: invalid LibIME syllable '%s' in '%s'\n",
                                 tok.value.c_str(), entry.text.c_str());
                    allSyllablesValid = false;
                }
            }
        }
        check(allSyllablesValid,
              "every pinyin syllable in shipped cn_en_phrases.tsv is valid LibIME pinyin");
        check(!hasRemovedBuff, "removed term 红Buff is absent");
        check(!hasRemovedAdult, "removed adult terms A片/H罩杯 are absent");
    }

    const std::pair<const char *, libime::ShuangpinBuiltinProfile> builtins[] =
        {
            {"Ziranma", libime::ShuangpinBuiltinProfile::Ziranma},
            {"MS", libime::ShuangpinBuiltinProfile::MS},
            {"Ziguang", libime::ShuangpinBuiltinProfile::Ziguang},
            {"ABC", libime::ShuangpinBuiltinProfile::ABC},
            {"Zhongwenzhixing", libime::ShuangpinBuiltinProfile::Zhongwenzhixing},
            {"PinyinJiajia", libime::ShuangpinBuiltinProfile::PinyinJiajia},
            {"Xiaohe", libime::ShuangpinBuiltinProfile::Xiaohe},
            {"GB", libime::ShuangpinBuiltinProfile::GB},
        };

    const std::vector<PhraseToken> tShirtTokens = {
        {PhraseToken::Kind::Latin, "t"}, {PhraseToken::Kind::Pinyin, "xu"}};
    const std::vector<PhraseToken> daoAnJiaTokens = {
        {PhraseToken::Kind::Pinyin, "dao"},
        {PhraseToken::Kind::Pinyin, "an"},
        {PhraseToken::Kind::Pinyin, "jia"}};

    // Full pinyin checks on shipped table, including explicit pinyin syllable
    // separators (`'`) at token boundaries only.
    {
        LibIMEChineseArcOracle pyOracle(ChineseInputMode::Pinyin);
        const auto *t = shipped.lookup("txu", &pyOracle);
        check(t != nullptr && *t == "T恤", "shipped full-pinyin txu -> T恤");
        const auto *tSep = shipped.lookup("t'xu", &pyOracle);
        check(tSep != nullptr && *tSep == "T恤",
              "shipped full-pinyin t'xu -> T恤");
        const auto *d = shipped.lookup("daoanjia", &pyOracle);
        check(d != nullptr && *d == "到岸价",
              "shipped full-pinyin daoanjia -> 到岸价");
        const auto *dSep = shipped.lookup("dao'an'jia", &pyOracle);
        check(dSep != nullptr && *dSep == "到岸价",
              "shipped full-pinyin dao'an'jia -> 到岸价");

        const auto *kala = shipped.lookup("kalaok", &pyOracle);
        check(kala != nullptr && *kala == "卡拉OK",
              "shipped full-pinyin kalaok -> 卡拉OK");
        const auto *kalaSep1 = shipped.lookup("ka'laok", &pyOracle);
        check(kalaSep1 != nullptr && *kalaSep1 == "卡拉OK",
              "shipped full-pinyin ka'laok -> 卡拉OK");
        const auto *kalaSep2 = shipped.lookup("ka'la'ok", &pyOracle);
        check(kalaSep2 != nullptr && *kalaSep2 == "卡拉OK",
              "shipped full-pinyin ka'la'ok -> 卡拉OK");

        // Separators are rejected when leading, trailing, or mid-token.
        check(shipped.lookup("'kalaok", &pyOracle) == nullptr,
              "leading separator 'kalaok does not match");
        check(shipped.lookup("kalaok'", &pyOracle) == nullptr,
              "trailing separator kalaok' does not match");
        check(shipped.lookup("k'alaok", &pyOracle) == nullptr,
              "mid-syllable separator k'alaok does not match");
        check(shipped.lookup("kalao'k", &pyOracle) == nullptr,
              "mid-Latin separator kalao'k does not match");
        check(shipped.lookup("ka-laok", &pyOracle) == nullptr,
              "non-apostrophe character ka-laok is not a separator");
    }

    // All 8 built-in Shuangpin profiles.
    for (const auto &[name, profEnum] : builtins) {
        libime::ShuangpinProfile sp(profEnum);
        LibIMEChineseArcOracle spOracle(ChineseInputMode::Shuangpin);
        spOracle.setShuangpinProfile(&sp);

        const std::string tKey = encodeTokensForProfile(tShirtTokens, &sp);
        const auto *tHit = shipped.lookup(tKey, &spOracle);
        if (tHit == nullptr || *tHit != "T恤") {
            std::fprintf(stderr, "FAIL: %s T恤 lookup failed for key '%s'\n",
                         name, tKey.c_str());
            ++failures;
        }

        const std::string dKey = encodeTokensForProfile(daoAnJiaTokens, &sp);
        const auto *dHit = shipped.lookup(dKey, &spOracle);
        if (dHit == nullptr || *dHit != "到岸价") {
            std::fprintf(stderr, "FAIL: %s 到岸价 lookup failed for key '%s'\n",
                         name, dKey.c_str());
            ++failures;
        }
    }

    // 3. No cross-profile misfire: Ziranma key for 到岸价 (dk+aj+jw -> dkanjw
    //    or dkajjw) must NOT match under Xiaohe (where dk=ding, aj=an? no,
    //    Xiaohe uses dc=dao, an=an, jx=jia -> dcanjx).
    {
        libime::ShuangpinProfile zrm(libime::ShuangpinBuiltinProfile::Ziranma);
        libime::ShuangpinProfile xh(libime::ShuangpinBuiltinProfile::Xiaohe);
        LibIMEChineseArcOracle zrmOracle(ChineseInputMode::Shuangpin);
        zrmOracle.setShuangpinProfile(&zrm);
        LibIMEChineseArcOracle xhOracle(ChineseInputMode::Shuangpin);
        xhOracle.setShuangpinProfile(&xh);

        const std::string zrmKey = encodeTokensForProfile(daoAnJiaTokens, &zrm);
        const std::string xhKey = encodeTokensForProfile(daoAnJiaTokens, &xh);
        check(zrmKey != xhKey, "Ziranma and Xiaohe keys for 到岸价 differ");
        const auto *zrmHit = shipped.lookup(zrmKey, &zrmOracle);
        check(zrmHit != nullptr && *zrmHit == "到岸价",
              "Ziranma key matches 到岸价 under Ziranma");
        check(shipped.lookup(zrmKey, &xhOracle) == nullptr,
              "Ziranma key does not misfire under Xiaohe");
        const auto *xhHit = shipped.lookup(xhKey, &xhOracle);
        check(xhHit != nullptr && *xhHit == "到岸价",
              "Xiaohe key matches 到岸价 under Xiaohe");
        check(shipped.lookup(xhKey, &zrmOracle) == nullptr,
              "Xiaohe key does not misfire under Ziranma");
    }

    // 4. Custom sp.dat profile (loaded from an in-memory sp.dat stream).
    {
        // Minimal custom sp.dat mapping: x->x, u->w (so xu = xw), d->d,
        // ao->q (dao = dq), an->r (zero-initial o+r = or), j->j, ia->z (jia = jz).
        std::istringstream customDat(
            "[方案名称]\n"
            "CustomTest\n"
            "[零声母标识]\n"
            "o\n"
            "[声母]\n"
            "x=x\n"
            "d=d\n"
            "j=j\n"
            "[韵母]\n"
            "u=w\n"
            "ao=q\n"
            "an=r\n"
            "ia=z\n"
            "[零声母音节]\n"
            "an=or\n");
        libime::ShuangpinProfile customSp(customDat);
        LibIMEChineseArcOracle customOracle(ChineseInputMode::Shuangpin);
        customOracle.setShuangpinProfile(&customSp);

        const auto *tHit = shipped.lookup("txw", &customOracle);
        check(tHit != nullptr && *tHit == "T恤",
              "custom sp.dat decodes txw -> T恤");
        check(shipped.lookup("txu", &customOracle) == nullptr,
              "custom sp.dat rejects non-matching Ziranma/full key txu");
        const auto *dHit = shipped.lookup("dqorjz", &customOracle);
        check(dHit != nullptr && *dHit == "到岸价",
              "custom sp.dat decodes dqorjz -> 到岸价");
    }

    if (failures == 0) {
        std::printf("PASS phrase table (%zu shipped entries, 8 builtin + custom sp.dat)\n",
                    shipped.size());
        return 0;
    }
    return 1;
}
