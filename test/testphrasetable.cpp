/*
 * SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "phrase_table.h"

#include <cstdio>
#include <sstream>
#include <string>

using namespace pinyin;

static int failures = 0;
static void check(bool cond, const char *what) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

static const std::string *lookup(PhraseTable &table, const char *code,
                                 bool shuangpin) {
    return table.lookup(code, shuangpin);
}

int main() {
    PhraseTable table;
    std::istringstream input(
        "# system phrases\n"
        "s\ttxu\tT恤\n"
        "p\ttxu\tT恤\n"
        "s\tqiqr\t期权\n"
        "p\tqiquan\t期权\n");
    check(table.load(input), "a well-formed table loads");
    check(table.size() == 4, "all four rows are kept");
    const auto *sp = lookup(table, "txu", true);
    check(sp != nullptr && *sp == "T恤", "shuangpin key resolves");
    const auto *full = lookup(table, "txu", false);
    check(full != nullptr && *full == "T恤", "full-pinyin key resolves");
    const auto *option = lookup(table, "qiqr", true);
    check(option != nullptr && *option == "期权", "curated shuangpin key");
    check(lookup(table, "txu", true) != nullptr &&
              lookup(table, "qiquan", true) == nullptr,
          "modes are separate");
    check(lookup(table, "nope", true) == nullptr, "unknown key is absent");

    // A malformed row clears the table rather than leaving a partial one.
    std::istringstream bad("s\tno-tab-text\n");
    check(!table.load(bad), "a malformed row fails the load");
    check(table.empty(), "a failed load leaves the table empty");

    std::istringstream unknownMode("x\ttxu\tT恤\n");
    check(!table.load(unknownMode), "an unknown mode fails the load");

    if (failures == 0) {
        std::printf("PASS phrase table\n");
        return 0;
    }
    return 1;
}
