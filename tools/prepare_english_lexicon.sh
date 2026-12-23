#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Offline preparation of the two production resources consumed by the
# Architecture A mixed pipeline. This script is NOT run by the build; it is a
# manual, review-controlled step. Both generated files are committed with
# their manifests, and im/pinyin/CMakeLists.txt re-verifies each SHA-256 at
# configure time (build fails on mismatch).
#
# R59 (owner decision 2026-12-03) narrowed the English inventory:
#   * only the Rime Ice and Rime Frost en_ext lists are kept (the general
#     en.dict vocabularies are dropped);
#   * en_ext keeps its daily groups; the sitcom character-name group is
#     removed (see DENY_GROUPS and AUDIT.md §6);
#   * curated proper/technical entries stay on top (tier 9), Ice en_ext below
#     them (tier 8), Frost en_ext below that (tier 7); no frequency import.
#
# The owner decision of 2026-12-23 adds only common.allow at tier 6.
# The general en.dict vocabularies remain excluded.
#
# The script also prepares the system Chinese-English phrase table from Rime Ice's
# cn_en.txt (full-pinyin source of truth), storing each phrase once as a
# profile-independent sequence of Latin (`l:...`) and canonical LibIME pinyin
# syllable (`p:...`) tokens. Every syllable is validated against LibIME's
# PinyinEncoder, and derived keys are cross-checked against Rime Ice's
# per-profile Shuangpin variants using LibIME's ShuangpinProfile. Adult/vulgar,
# game/anime/film/fandom, specialised academic jargon and niche brand/meme
# entries are filtered through data-licenses/english/cn_en.deny, and curated
# finance/trade and AI phrases are added from data-licenses/english/cn_en.allow. The
# user's customphrase file is a different, writable file and is not involved.
#
# Usage:
#   LIBIME_PREFIX=/path/to/prefix tools/prepare_english_lexicon.sh <work-dir>
#
# Emits (in <work-dir>):
#   english_lexicon.tsv     -> im/pinyin/english_lexicon.tsv
#   manifest.json           -> data-licenses/english/manifest.json
#   cn_en_phrases.tsv       -> im/pinyin/cn_en_phrases.tsv
#   cn_en.json              -> data-licenses/english/cn_en.json
#   cn_en-kept.md           -> data-licenses/english/cn_en-kept.md
#   cn_en-removed.md        -> data-licenses/english/cn_en-removed.md
#   NOTICE                  -> data-licenses/english/NOTICE

set -euo pipefail

# Deterministic generation: display-collision ties resolve by byte order;
# a UTF-8 collation can flip rows and break the manifest SHA-256 gate.
export LC_ALL=C

if [[ $# -ne 1 ]]; then
  echo "usage: $0 <work-dir>" >&2
  exit 2
fi

WORK="$1"
mkdir -p "$WORK"

# Pinned upstream snapshots. Any change to these pins must be a separate,
# reviewed commit from any merge-logic change (AUDIT.md §3).
UPSTREAM_ICE_REPO="https://github.com/iDvel/rime-ice.git"
UPSTREAM_ICE_COMMIT="da1fbe602e38f26db846fa10120ee64c2b0324c0"
UPSTREAM_FROST_REPO="https://github.com/gaboolic/rime-frost.git"
UPSTREAM_FROST_COMMIT="f1bc68b308adcca916c51bcaad25a267876e6efe"

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ALLOW_DIR="$REPO_ROOT/data-licenses/english"

for f in proper.allow technical.allow common.allow profanity-severe.allow cn_en.allow cn_en.deny; do
  [[ -r "$ALLOW_DIR/$f" ]] || { echo "ERROR: missing $ALLOW_DIR/$f" >&2; exit 4; }
done

# --- fetch pinned snapshots (exact commit, no tag drift) --------------------
fetch_pinned() {
  local repo="$1" commit="$2" dir="$3"
  if [[ ! -d "$dir/.git" ]]; then
    git init -q "$dir"
    git -C "$dir" remote add origin "$repo"
  fi
  if [[ "$(git -C "$dir" rev-parse HEAD 2>/dev/null || true)" != "$commit" ]]; then
    git -C "$dir" fetch --quiet --depth=1 origin "$commit"
    git -C "$dir" checkout --quiet FETCH_HEAD
  fi
  local actual
  actual="$(git -C "$dir" rev-parse HEAD)"
  if [[ "$actual" != "$commit" ]]; then
    echo "ERROR: checked-out $repo commit $actual does not match the pinned" \
         "$commit; refusing to generate from an unpinned source snapshot." >&2
    exit 5
  fi
}

ICE_DIR="$WORK/rime-ice"
FROST_DIR="$WORK/rime-frost"
fetch_pinned "$UPSTREAM_ICE_REPO" "$UPSTREAM_ICE_COMMIT" "$ICE_DIR"
fetch_pinned "$UPSTREAM_FROST_REPO" "$UPSTREAM_FROST_COMMIT" "$FROST_DIR"

for f in "$ICE_DIR/en_dicts/en_ext.dict.yaml" "$FROST_DIR/en_dicts/en_ext.dict.yaml" \
         "$ICE_DIR/en_dicts/cn_en.txt"; do
  [[ -r "$f" ]] || { echo "ERROR: missing $f" >&2; exit 4; }
done

# --- merge, tier, apply curated allow-lists, emit TSV ----------------------
EMITTED="$WORK/english_lexicon.tsv"
python3 - "$ICE_DIR" "$FROST_DIR" "$ALLOW_DIR" "$EMITTED" <<'PYEOF'
import os, re, sys

ice_dir, frost_dir, allow_dir, out = sys.argv[1:5]

# R59: en_ext only, lowest source priority first.
SOURCES = [
    (os.path.join(frost_dir, "en_dicts", "en_ext.dict.yaml"), 7),
    (os.path.join(ice_dir, "en_dicts", "en_ext.dict.yaml"), 8),
]

# Comment headers (a line starting "# " and containing no TAB) section the
# en_ext files. A group whose header contains one of these markers is
# removed as a whole. R59 removed only the sitcom character names; every
# other en_ext group is daily tech/brand/acronym vocabulary.
DENY_GROUPS = ["生活大爆炸", "老友记"]

surface_re = re.compile(r"^[A-Za-z]+(?:'[A-Za-z]+)*$")


def parse(path):
    surfaces = []
    started = False
    denied = False
    removed = []
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.rstrip("\n")
            if line.startswith("# ") and "\t" not in line:
                header = line[2:].strip()
                denied = any(marker in header for marker in DENY_GROUPS)
                if denied:
                    removed.append(header)
                continue
            if line == "...":
                started = True
                continue
            if denied:
                continue
            if not started or not line or line.startswith("#"):
                continue
            if "\t" not in line:
                continue
            surf = line.split("\t")[0].strip()
            if surf == "&nbsp;":
                continue
            if surface_re.match(surf):
                surfaces.append(surf)
    for header in removed:
        print("removed group: " + header, file=sys.stderr)
    return surfaces


# folded key -> (tier, surfaces) keeping only the winning source's surfaces.
best = {}
for path, tier in SOURCES:
    for surf in parse(path):
        k = surf.lower()
        cur = best.get(k)
        if cur is None or tier > cur[0]:
            best[k] = (tier, {surf})
        elif tier == cur[0]:
            cur[1].add(surf)

merged = {}
for k, (tier, surfaces) in best.items():
    display = k if k in surfaces else sorted(surfaces)[0]
    merged[k] = (tier, display, "")

for name, flag in (("proper.allow", "p"), ("technical.allow", "t")):
    with open(os.path.join(allow_dir, name), encoding="utf-8") as fh:
        for line in fh:
            w = line.split("#", 1)[0].strip()
            if not w or not surface_re.match(w):
                continue
            k = w.lower()
            merged[k] = (9, w, flag)

# Keep every existing spelling and its tier. Fail on overlaps so the
# reviewed common list cannot silently change or lose an entry.
common = set()
with open(os.path.join(allow_dir, "common.allow"), encoding="utf-8") as fh:
    for lineno, line in enumerate(fh, 1):
        word = line.split("#", 1)[0].strip()
        if not word:
            continue
        if not re.fullmatch("[a-z]+", word) or word in merged:
            sys.exit(f"ERROR: common.allow:{lineno}: invalid or duplicate word {word!r}")
        common.add(word)
        merged[word] = (6, word, "")

with open(os.path.join(allow_dir, "profanity-severe.allow"), encoding="utf-8") as fh:
    offensive = {
        line.split("#", 1)[0].strip().lower()
        for line in fh
        if line.split("#", 1)[0].strip()
    }
for k in list(merged):
    if k in offensive or any(
        k in ({base + "s", base + "'s", base + "ed", base + "ing"} |
              ({base + base[-1] + "ed", base + base[-1] + "ing"}
               if base[-1].isalpha() and base[-1] not in "aeiou"
               else set()))
        for base in offensive
    ):
        if k in common:
            sys.exit(f"ERROR: common.allow: filtered word {k!r}")
        merged.pop(k, None)

with open(out, "w", encoding="utf-8") as fh:
    fh.write("# english_lexicon.tsv - production English system lexicon\n")
    fh.write("# source: Rime Ice en_ext (github.com/iDvel/rime-ice, GPL-3.0-only)\n")
    fh.write("#         + Rime Frost en_ext (github.com/gaboolic/rime-frost,\n")
    fh.write("#         GPL-3.0-only); the general en.dict vocabularies were\n")
    fh.write("#         dropped in R59. list-membership tiers Ice-ext 8 /\n")
    fh.write("#         Frost-ext 7; the sitcom character-name group removed;\n")
    fh.write("#         pinned MIT severe profanity list excluded.\n")
    fh.write("#         pins and SHA: data-licenses/english/manifest.json\n")
    fh.write("# plus curated proper/technical allow-list entries (tier 9;\n")
    fh.write("#         a colliding folded key takes the curated canonical display;\n")
    fh.write("#         the lowercase literal stays a parallel arc, D071).\n")
    fh.write("# plus owner-approved common words from common.allow (tier 6).\n")
    fh.write("# keys filtered to the reachable input alphabet: letters with optional\n")
    fh.write("#         internal apostrophes; digits/hyphens/spaces/punctuation skipped.\n")
    fh.write("# format: key<TAB>tier<TAB>display[<TAB>flags{p,t,l}]\n")
    for k in sorted(merged):
        t, display, flags = merged[k]
        # Omit the optional empty flags field on new common rows only.
        suffix = "" if k in common else f"\t{flags}"
        fh.write(f"{k}\t{t}\t{display}{suffix}\n")
PYEOF

# --- manifest + NOTICE (English lexicon) -----------------------------------
SHA=$(sha256sum "$EMITTED" | awk '{print $1}')
SIZE=$(wc -c < "$EMITTED" | awk '{print $1}')
COUNT=$(grep -c -v -e '^#' -e '^$' "$EMITTED" || true)

MANIFEST="$WORK/manifest.json"
cat > "$MANIFEST" <<JSON
{
  "resource": "im/pinyin/english_lexicon.tsv",
  "resource_license": "GPL-3.0-only (derived word data, redistributed as a separable resource with attribution - see data-licenses/english/NOTICE and AUDIT.md)",
  "upstreams": [
    {
      "name": "Rime Ice",
      "role": "daily English supplement (en_ext: acronyms, brands, technology)",
      "repo": "${UPSTREAM_ICE_REPO}",
      "commit": "${UPSTREAM_ICE_COMMIT}",
      "files": ["en_dicts/en_ext.dict.yaml"],
      "license": "GPL-3.0-only"
    },
    {
      "name": "Rime Frost",
      "role": "daily English supplement (en_ext: acronyms, brands, technology)",
      "repo": "${UPSTREAM_FROST_REPO}",
      "commit": "${UPSTREAM_FROST_COMMIT}",
      "files": ["en_dicts/en_ext.dict.yaml"],
      "license": "GPL-3.0-only"
    }
  ],
  "tiering": "list membership only: Ice en_ext=8, Frost en_ext=7; curated proper/technical entries ship at tier 9; common words at tier 6; no per-word upstream frequency is imported",
  "key_filter": "reachable input alphabet: ASCII letters with optional internal apostrophes (PinyinEngine::keyEvent); digits/hyphens/spaces/punctuation forms skipped",
  "frequency_source": "none - no frequency-rank corpus is consumed",
  "curated": ["data-licenses/english/proper.allow", "data-licenses/english/technical.allow", "data-licenses/english/common.allow"],
  "offensive_filter": "data-licenses/english/profanity-severe.allow (MIT; canonical severe entries)",
  "removed_groups": ["生活大爆炸 & 老友记 (sitcom character names)"],
  "sha256": "${SHA}",
  "bytes": ${SIZE},
  "entries": ${COUNT},
  "prepared_by": "tools/prepare_english_lexicon.sh",
  "prepared": "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
}
JSON

# --- Chinese-English system phrases (R59, profile-independent) --------------
# Query LibIME directly for valid canonical pinyin syllables and built-in
# Shuangpin profile mappings (never hand-write or copy per-profile tables).
LIBIME_PREFIX="${LIBIME_PREFIX:-/usr}"
LIBIME_PROBE_SRC="$WORK/libime_phrase_probe.cpp"
LIBIME_PROBE_BIN="$WORK/libime_phrase_probe"
LIBIME_PROBE_OUT="$WORK/libime_phrase_probe.txt"
cat > "$LIBIME_PROBE_SRC" <<'CPPEOF'
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <libime/pinyin/pinyinencoder.h>
#include <libime/pinyin/shuangpinprofile.h>

int main() {
    using namespace libime;
    std::set<std::string> validSyls;
    for (char i = PinyinEncoder::firstInitial; i <= PinyinEncoder::lastInitial; ++i) {
        for (char f = PinyinEncoder::firstFinal; f <= PinyinEncoder::lastFinal; ++f) {
            auto init = static_cast<PinyinInitial>(i);
            auto fin = static_cast<PinyinFinal>(f);
            if (PinyinEncoder::isValidInitialFinal(init, fin)) {
                validSyls.insert(PinyinSyllable(init, fin).toString());
            }
        }
    }
    for (const auto &s : validSyls) {
        std::cout << "SYL " << s << "\n";
    }
    const std::pair<const char *, ShuangpinBuiltinProfile> profiles[] = {
        {"Ziranma", ShuangpinBuiltinProfile::Ziranma},
        {"MS", ShuangpinBuiltinProfile::MS},
        {"Ziguang", ShuangpinBuiltinProfile::Ziguang},
        {"ABC", ShuangpinBuiltinProfile::ABC},
        {"Zhongwenzhixing", ShuangpinBuiltinProfile::Zhongwenzhixing},
        {"PinyinJiajia", ShuangpinBuiltinProfile::PinyinJiajia},
        {"Xiaohe", ShuangpinBuiltinProfile::Xiaohe},
        {"GB", ShuangpinBuiltinProfile::GB},
    };
    for (const auto &[name, profEnum] : profiles) {
        ShuangpinProfile sp(profEnum);
        std::map<std::string, std::set<std::string>> sylToCodes;
        for (const auto &[code, mmap] : sp.table()) {
            for (const auto &[syl, flags] : mmap) {
                if (flags == PinyinFuzzyFlag::None) {
                    sylToCodes[syl.toString()].insert(code);
                }
            }
        }
        for (const auto &[syl, codes] : sylToCodes) {
            std::cout << "SP " << name << " " << syl;
            for (const auto &c : codes) {
                std::cout << " " << c;
            }
            std::cout << "\n";
        }
    }
    return 0;
}
CPPEOF
"${CXX:-c++}" -std=c++20 -O2 "$LIBIME_PROBE_SRC" \
  -I"$LIBIME_PREFIX/include/LibIME" \
  -I"$LIBIME_PREFIX/include/Fcitx5/Utils" \
  -L"$LIBIME_PREFIX/lib" \
  -Wl,-rpath,"$LIBIME_PREFIX/lib" \
  -lIMEPinyin -lIMECore -lFcitx5Utils \
  -o "$LIBIME_PROBE_BIN"
"$LIBIME_PROBE_BIN" > "$LIBIME_PROBE_OUT"

PHRASES="$WORK/cn_en_phrases.tsv"
KEPT_MD="$WORK/cn_en-kept.md"
REMOVED_MD="$WORK/cn_en-removed.md"
CN_MANIFEST="$WORK/cn_en.json"
python3 - "$ICE_DIR" "$ALLOW_DIR" "$LIBIME_PROBE_OUT" "$PHRASES" \
         "$KEPT_MD" "$REMOVED_MD" "$CN_MANIFEST" \
         "$UPSTREAM_ICE_REPO" "$UPSTREAM_ICE_COMMIT" <<'PYEOF'
import collections, datetime, hashlib, json, os, re, sys

(ice_dir, allow_dir, probe_path, phrases_out, kept_md_out, removed_md_out,
 manifest_out, repo, commit) = sys.argv[1:10]

# Load valid canonical LibIME pinyin syllables and Shuangpin mappings from probe.
valid_syls = set()
sp_map = {}
with open(probe_path, encoding="utf-8") as fh:
    for line in fh:
        parts = line.strip().split()
        if not parts:
            continue
        if parts[0] == "SYL":
            valid_syls.add(parts[1])
        elif parts[0] == "SP":
            sp_map.setdefault(parts[1], {})[parts[2]] = set(parts[3:])

if len(valid_syls) < 350:
    sys.exit(f"ERROR: unexpected LibIME syllable count ({len(valid_syls)})")

# Load machine-readable denylist: exact_term<TAB>reason.
REASON_LABELS = {
    "adult-vulgar": "Adult or vulgar content",
    "game-anime-film-fandom": "Game, anime, film and fandom terms",
    "academic-jargon": "Specialised academic jargon",
    "brand-meme-niche": "Brand, meme or niche strings",
    "untypeable-key": "Key not typeable in ASCII letters",
}
deny = {}
with open(os.path.join(allow_dir, "cn_en.deny"), encoding="utf-8") as fh:
    for lineno, raw in enumerate(fh, 1):
        body = raw.split("#", 1)[0].strip()
        if not body:
            continue
        if "\t" not in body:
            sys.exit(f"ERROR: cn_en.deny:{lineno}: expected term<TAB>reason")
        term, reason = [x.strip() for x in body.split("\t", 1)]
        if reason not in REASON_LABELS:
            sys.exit(f"ERROR: cn_en.deny:{lineno}: unknown reason '{reason}'")
        deny[term] = reason

CATEGORY_LABELS = {
    "daily-objects-services": "Daily objects and services",
    "office-it": "Office and IT",
    "finance-trade": "Finance and trade",
}

FINANCE_TERMS = {
    "A股", "B股", "H股", "N股", "S股", "ST股",
    "K线", "K线图", "日K线", "周K线", "月K线",
    "K金", "人均GDP",
}

OFFICE_IT_EXACT = {
    "ASCII码", "Dock栏", "ICP备案", "IT业", "IT行业", "IT界",
    "C语言", "R语言", "Go语言", "N卡", "A卡",
    "MAC地址", "DNS劫持", "DNS污染", "DoS攻击", "DDoS攻击",
    "公网IP", "查IP", "封IP", "换IP", "IP地址", "IP电话", "IP卡",
    "Web开发", "DVD版", "USB线", "USB口", "USB接口",
}

def classify_kept(term):
    if term in FINANCE_TERMS:
        return "finance-trade"
    if term in OFFICE_IT_EXACT:
        return "office-it"
    if term.endswith("键") or term.endswith("bug"):
        return "office-it"
    if re.fullmatch(r"[A-J]盘", term):
        return "office-it"
    for prefix in ("PC", "Win", "Windows", "Mac", "macOS", "iOS", "Android",
                   "Web", "Beta", "Pro", "Lite"):
        if term in (prefix + "版", prefix + "版本", prefix + "端"):
            return "office-it"
    return "daily-objects-services"

def split_pinyin(s, expected_count=None):
    memo = {}
    def dfs(i):
        if i == len(s):
            return [[]]
        if i in memo:
            return memo[i]
        res = []
        for l in range(min(6, len(s) - i), 0, -1):
            sub = s[i:i + l]
            if sub in valid_syls:
                for rest in dfs(i + l):
                    res.append([sub] + rest)
        memo[i] = res
        return res
    splits = dfs(0)
    if expected_count is not None:
        exact = [sp for sp in splits if len(sp) == expected_count]
        if exact:
            return exact
    return splits

def tokenize_term(term, code):
    chunks = []
    i = 0
    while i < len(term):
        ch = term[i]
        if ch in "·.- ":
            i += 1
            continue
        if ("A" <= ch <= "Z") or ("a" <= ch <= "z"):
            j = i
            letters = []
            while j < len(term):
                c2 = term[j]
                if ("A" <= c2 <= "Z") or ("a" <= c2 <= "z"):
                    letters.append(c2)
                    j += 1
                elif c2 in "-." and j + 1 < len(term) and (
                    ("A" <= term[j + 1] <= "Z") or ("a" <= term[j + 1] <= "z")
                ):
                    j += 1
                else:
                    break
            val = "".join(letters)
            if chunks and chunks[-1][0] == "L":
                chunks[-1] = ("L", chunks[-1][1] + val)
            else:
                chunks.append(("L", val))
            i = j
        else:
            j = i
            cnt = 0
            while j < len(term):
                c2 = term[j]
                if ("A" <= c2 <= "Z") or ("a" <= c2 <= "z") or c2 in "·.- ":
                    break
                cnt += 1
                j += 1
            if chunks and chunks[-1][0] == "H":
                chunks[-1] = ("H", chunks[-1][1] + cnt)
            else:
                chunks.append(("H", cnt))
            i = j

    def align(ci, pos):
        if ci == len(chunks):
            return [[]] if pos == len(code) else []
        kind, val = chunks[ci]
        if kind == "L":
            lv = val.lower()
            if code[pos:pos + len(lv)].lower() == lv:
                return [[("l", lv)] + rest for rest in align(ci + 1, pos + len(lv))]
            return []
        if ci + 1 == len(chunks):
            sub = code[pos:]
            if sub != sub.lower():
                return []
            return [[("p", syl) for syl in sp] for sp in split_pinyin(sub, expected_count=val)]
        next_l = chunks[ci + 1][1].lower()
        results = []
        for end in range(pos + 1, len(code) - len(next_l) + 1):
            if code[end:end + len(next_l)].lower() == next_l:
                sub = code[pos:end]
                if sub != sub.lower():
                    continue
                for sp in split_pinyin(sub, expected_count=val):
                    for rest in align(ci + 1, end):
                        results.append([("p", syl) for syl in sp] + rest)
        return results

    return align(0, 0)

def format_tokens(tokens):
    return " ".join(f"{k}:{v}" for k, v in tokens)

def validate_tokens(tokens, where):
    if not tokens:
        sys.exit(f"ERROR: {where}: empty token sequence")
    for k, v in tokens:
        if k == "l":
            if not re.fullmatch(r"[a-z]+", v):
                sys.exit(f"ERROR: {where}: invalid Latin token 'l:{v}'")
        elif k == "p":
            if v not in valid_syls:
                sys.exit(f"ERROR: {where}: '{v}' is not a valid LibIME pinyin syllable")
        else:
            sys.exit(f"ERROR: {where}: unknown token kind '{k}'")

# Read Rime Ice cn_en.txt (full-pinyin source of truth).
full_path = os.path.join(ice_dir, "en_dicts", "cn_en.txt")
full_bytes = open(full_path, "rb").read()
full_sha = hashlib.sha256(full_bytes).hexdigest()

key_re = re.compile(r"^[A-Za-z]+$")
upstream_terms = []
seen_terms = set()
for raw_line in full_bytes.decode("utf-8").splitlines():
    line = raw_line.rstrip("\r")
    if not line or line.startswith("#") or "\t" not in line:
        continue
    term, code = [x.strip() for x in line.split("\t", 1)]
    if not term or not code or term in seen_terms:
        continue
    seen_terms.add(term)
    upstream_terms.append((term, code))

table = {}      # token_str -> (term, tokens, category, source)
kept_rows = []  # (category, term, token_str, source)
removed_rows = []  # (reason, term, code)

for term, code in upstream_terms:
    if not key_re.match(code):
        removed_rows.append(("untypeable-key", term, code))
        continue
    if term in deny:
        removed_rows.append((deny[term], term, code))
        continue
    candidates = tokenize_term(term, code)
    if not candidates:
        sys.exit(f"ERROR: failed to tokenize upstream phrase '{term}' ({code})")
    tokens = candidates[0]
    validate_tokens(tokens, f"cn_en.txt ({term})")
    tok_str = format_tokens(tokens)
    cat = classify_kept(term)
    if tok_str not in table:
        table[tok_str] = (term, tokens, cat, "rime-ice")
        kept_rows.append((cat, term, tok_str, "rime-ice"))

# Curated additions from cn_en.allow: term<TAB>tokens<TAB>category.
# Every p:<syllable> is validated against LibIME's PinyinEncoder so typos
# fail the generator immediately.
with open(os.path.join(allow_dir, "cn_en.allow"), encoding="utf-8") as fh:
    for lineno, raw in enumerate(fh, 1):
        body = raw.split("#", 1)[0].strip()
        if not body:
            continue
        fields = [x.strip() for x in body.split("\t")]
        if len(fields) != 3:
            sys.exit(f"ERROR: cn_en.allow:{lineno}: expected term<TAB>tokens<TAB>category")
        term, tok_field, cat = fields
        if cat not in CATEGORY_LABELS:
            sys.exit(f"ERROR: cn_en.allow:{lineno}: unknown category '{cat}'")
        tokens = []
        for item in tok_field.split():
            if ":" not in item:
                sys.exit(f"ERROR: cn_en.allow:{lineno}: malformed token '{item}'")
            k, v = item.split(":", 1)
            tokens.append((k, v))
        validate_tokens(tokens, f"cn_en.allow:{lineno} ({term})")
        tok_str = format_tokens(tokens)
        table[tok_str] = (term, tokens, cat, "curated")
        kept_rows.append((cat, term, tok_str, "curated"))

# Cross-check derived keys against Rime Ice per-profile Shuangpin variants
# (validation only — variant files are never shipped).
VARIANT_FILES = [
    ("Ziranma", "en_dicts/cn_en_double_pinyin.txt"),
    ("Xiaohe", "en_dicts/cn_en_flypy.txt"),
    ("MS", "en_dicts/cn_en_mspy.txt"),
    ("ABC", "en_dicts/cn_en_abc.txt"),
    ("Ziguang", "en_dicts/cn_en_ziguang.txt"),
    ("PinyinJiajia", "en_dicts/cn_en_jiajia.txt"),
]
crosscheck = {}
total_mismatches = 0
for prof, relpath in VARIANT_FILES:
    vpath = os.path.join(ice_dir, relpath)
    if not os.path.isfile(vpath):
        continue
    vdict = {}
    with open(vpath, encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#") or "\t" not in line:
                continue
            t, c = line.split("\t", 1)
            vdict.setdefault(t.strip(), set()).add(c.strip().lower())
    checked = 0
    mismatches = []
    for tok_str, (term, tokens, cat, src) in sorted(table.items()):
        if term not in vdict:
            continue
        checked += 1
        derived = {""}
        ok = True
        for k, v in tokens:
            if k == "l":
                derived = {d + v for d in derived}
            else:
                codes = sp_map.get(prof, {}).get(v)
                if not codes:
                    ok = False
                    break
                derived = {d + sc for d in derived for sc in codes}
        if not ok or not (derived & vdict[term]):
            mismatches.append((term, tok_str, sorted(derived)[:3], sorted(vdict[term])))
    total_mismatches += len(mismatches)
    crosscheck[prof] = {
        "variant_file": relpath,
        "checked": checked,
        "mismatches": len(mismatches),
    }
    print(f"crosscheck {prof:12s}: {checked} checked, {len(mismatches)} mismatches",
          file=sys.stderr)
    for m in mismatches:
        print(f"  MISMATCH {prof}: {m}", file=sys.stderr)

# Emit profile-independent cn_en_phrases.tsv.
with open(phrases_out, "w", encoding="utf-8", newline="\n") as fh:
    fh.write("# cn_en_phrases.tsv - profile-independent system Chinese-English phrases (R59)\n")
    fh.write("# source: Rime Ice en_dicts/cn_en.txt (full-pinyin source of truth, GPL-3.0-only)\n")
    fh.write("#         + curated finance/trade and AI phrases in data-licenses/english/cn_en.allow\n")
    fh.write("#         filtered by data-licenses/english/cn_en.deny; pins and SHA: cn_en.json\n")
    fh.write("# format: tokens<TAB>text  (tokens: space-separated l:<latin> and p:<pinyin>)\n")
    for tok_str in sorted(table):
        term = table[tok_str][0]
        fh.write(f"{tok_str}\t{term}\n")

# Emit owner review files: cn_en-kept.md and cn_en-removed.md.
kept_by_cat = collections.defaultdict(list)
for cat, term, tok_str, src in kept_rows:
    kept_by_cat[cat].append((term, tok_str, src))

with open(kept_md_out, "w", encoding="utf-8", newline="\n") as fh:
    fh.write("# Kept Chinese-English System Phrases (R59)\n\n")
    fh.write(f"Total kept entries: **{len(table)}**\n\n")
    fh.write("| Category | Count |\n|---|---:|\n")
    for cat, label in CATEGORY_LABELS.items():
        fh.write(f"| {label} (`{cat}`) | {len(kept_by_cat[cat])} |\n")
    fh.write("\n")
    for cat, label in CATEGORY_LABELS.items():
        items = sorted(kept_by_cat[cat], key=lambda x: (x[1], x[0]))
        fh.write(f"## {label} ({len(items)})\n\n")
        fh.write("| Term | Tokens | Source |\n|---|---|---|\n")
        for term, tok_str, src in items:
            fh.write(f"| {term} | `{tok_str}` | {src} |\n")
        fh.write("\n")

removed_by_reason = collections.defaultdict(list)
for reason, term, code in removed_rows:
    removed_by_reason[reason].append((term, code))

with open(removed_md_out, "w", encoding="utf-8", newline="\n") as fh:
    fh.write("# Removed Chinese-English System Phrases (R59)\n\n")
    fh.write(f"Total removed entries: **{len(removed_rows)}**\n\n")
    fh.write("| Removal reason | Count |\n|---|---:|\n")
    for reason, label in REASON_LABELS.items():
        if removed_by_reason[reason]:
            fh.write(f"| {label} (`{reason}`) | {len(removed_by_reason[reason])} |\n")
    fh.write("\n")
    for reason, label in REASON_LABELS.items():
        items = sorted(removed_by_reason[reason], key=lambda x: (x[1].lower(), x[0]))
        if not items:
            continue
        fh.write(f"## {label} ({len(items)})\n\n")
        fh.write("| Term | Upstream full-pinyin key |\n|---|---|\n")
        for term, code in items:
            fh.write(f"| {term} | `{code}` |\n")
        fh.write("\n")

data = open(phrases_out, "rb").read()
manifest = {
    "resource": "im/pinyin/cn_en_phrases.tsv",
    "format": "profile-independent token sequence (l:<latin> and p:<libime-pinyin> tokens<TAB>text); matched at runtime through LibIME",
    "resource_license": "GPL-3.0-only (derived phrase data, redistributed as a separable resource with attribution - see data-licenses/english/NOTICE and AUDIT.md)",
    "upstream": {
        "name": "Rime Ice",
        "repo": repo,
        "commit": commit,
        "files": [
            {
                "path": "en_dicts/cn_en.txt",
                "file_sha256": full_sha,
                "bytes": len(full_bytes),
            }
        ],
        "license": "GPL-3.0-only",
    },
    "filter": "daily objects/services, office/IT and finance/trade kept; adult/vulgar, game/anime/film/fandom, specialised academic jargon and niche brand/meme entries removed (data-licenses/english/cn_en.deny); owner review files committed as cn_en-kept.md and cn_en-removed.md",
    "curated": "data-licenses/english/cn_en.allow",
    "kept_by_category": {cat: len(kept_by_cat[cat]) for cat in CATEGORY_LABELS},
    "removed_by_reason": {
        reason: len(removed_by_reason[reason])
        for reason in REASON_LABELS
        if removed_by_reason[reason]
    },
    "shuangpin_crosscheck": crosscheck,
    "sha256": hashlib.sha256(data).hexdigest(),
    "bytes": len(data),
    "entries": len(table),
    "removed_entries": len(removed_rows),
    "prepared_by": "tools/prepare_english_lexicon.sh",
    "prepared": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
}
with open(manifest_out, "w", encoding="utf-8", newline="\n") as fh:
    json.dump(manifest, fh, ensure_ascii=False, indent=2)
    fh.write("\n")
PYEOF

CN_SHA=$(sha256sum "$PHRASES" | awk '{print $1}')
CN_SIZE=$(wc -c < "$PHRASES" | awk '{print $1}')
CN_COUNT=$(grep -c -v -e '^#' -e '^$' "$PHRASES" || true)
CN_REMOVED=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["removed_entries"])' "$CN_MANIFEST")

cat > "$WORK/NOTICE" <<NOTICE
Production English system lexicon (english_lexicon.tsv)

Word inventory derived from the Rime Ice English supplement dictionary
(github.com/iDvel/rime-ice, commit ${UPSTREAM_ICE_COMMIT}) and the Rime
Frost English supplement dictionary (github.com/gaboolic/rime-frost,
commit ${UPSTREAM_FROST_COMMIT}). Both upstream projects are licensed under
the GNU General Public License version 3 only; the generated resource is
redistributed under GPL-3.0-only as a separable data file (the consuming
addon code remains LGPL-2.1-or-later). The corresponding source is the exact
TSV in this repository together with the regeneration process recorded in
data-licenses/english/manifest.json and tools/prepare_english_lexicon.sh,
from the pinned commits above.

The shipped TSV contains lower-case lookup keys, a coarse list-membership
tier integer, the upstream surface spelling, and repository-curated
proper, technical and common words ((C) 2026 Fcitx5 Fusion contributors).
The pinned MIT-licensed severe profanity list is applied by key at
generation time. No frequency-rank corpus content is included.

SHA-256: ${SHA}
Bytes:   ${SIZE}
Entries: ${COUNT}

System Chinese-English phrases (cn_en_phrases.tsv)

Phrase data derived from Rime Ice en_dicts/cn_en.txt (full-pinyin source of
truth, github.com/iDvel/rime-ice, commit ${UPSTREAM_ICE_COMMIT}), GPL-3.0-only,
redistributed as a separable data file under GPL-3.0-only. Each phrase is
stored once as a profile-independent sequence of Latin segments and canonical
LibIME pinyin syllables, validated against LibIME and cross-checked against
Rime Ice's per-profile Shuangpin variants. Adult/vulgar, game/anime/film/
fandom, specialised academic jargon and niche brand/meme entries are removed
by data-licenses/english/cn_en.deny; curated finance/trade and AI phrases are added
from data-licenses/english/cn_en.allow. Owner review files are committed beside
data-licenses/english/cn_en.json as cn_en-kept.md and cn_en-removed.md.

SHA-256: ${CN_SHA}
Bytes:   ${CN_SIZE}
Entries: ${CN_COUNT}
Removed: ${CN_REMOVED}
NOTICE

echo "emitted:  $EMITTED"
echo "manifest: $MANIFEST"
echo "phrases:  $PHRASES"
echo "cn manifest: $CN_MANIFEST"
echo "kept md:  $KEPT_MD"
echo "removed md: $REMOVED_MD"
echo "notice:   $WORK/NOTICE"
echo "entries:  $COUNT  sha256: $SHA"
echo "phrases:  $CN_COUNT  removed: $CN_REMOVED  sha256: $CN_SHA"
