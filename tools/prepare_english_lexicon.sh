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
# It also prepares the system Chinese-English phrase table from Rime Ice's
# cn_en lists (Ziranma and full-pinyin keys), filtering game/fandom entries
# through data-licenses/english/cn_en.deny and adding curated phrases from
# data-licenses/english/cn_en.allow. The user's customphrase file is a
# different, writable file and is not involved.
#
# Usage:
#   tools/prepare_english_lexicon.sh <work-dir>
#
# Emits (in <work-dir>):
#   english_lexicon.tsv     -> im/pinyin/english_lexicon.tsv
#   manifest.json           -> data-licenses/english/manifest.json
#   cn_en_phrases.tsv       -> im/pinyin/cn_en_phrases.tsv
#   cn_en.json              -> data-licenses/english/cn_en.json
#   cn_en-kept.txt          -> data-licenses/english/cn_en-kept.txt
#   cn_en-removed.txt       -> data-licenses/english/cn_en-removed.txt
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

for f in proper.allow technical.allow profanity-severe.allow cn_en.allow cn_en.deny; do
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
         "$ICE_DIR/en_dicts/cn_en_double_pinyin.txt" "$ICE_DIR/en_dicts/cn_en.txt"; do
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
    fh.write("# keys filtered to the reachable input alphabet: letters with optional\n")
    fh.write("#         internal apostrophes; digits/hyphens/spaces/punctuation skipped.\n")
    fh.write("# format: key<TAB>tier<TAB>display<TAB>flags{p,t,l}\n")
    for k in sorted(merged):
        t, display, flags = merged[k]
        fh.write(f"{k}\t{t}\t{display}\t{flags}\n")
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
  "tiering": "list membership only: Ice en_ext=8, Frost en_ext=7; curated proper/technical entries ship at tier 9; no per-word upstream frequency is imported",
  "key_filter": "reachable input alphabet: ASCII letters with optional internal apostrophes (PinyinEngine::keyEvent); digits/hyphens/spaces/punctuation forms skipped",
  "frequency_source": "none - no frequency-rank corpus is consumed",
  "curated": ["data-licenses/english/proper.allow", "data-licenses/english/technical.allow"],
  "offensive_filter": "data-licenses/english/profanity-severe.allow (MIT; canonical severe entries)",
  "removed_groups": ["生活大爆炸 & 老友记 (sitcom character names)"],
  "sha256": "${SHA}",
  "bytes": ${SIZE},
  "entries": ${COUNT},
  "prepared_by": "tools/prepare_english_lexicon.sh",
  "prepared": "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
}
JSON

# --- Chinese-English system phrases (R59) ----------------------------------
PHRASES="$WORK/cn_en_phrases.tsv"
KEPT="$WORK/cn_en-kept.txt"
REMOVED="$WORK/cn_en-removed.txt"
CN_MANIFEST="$WORK/cn_en.json"
python3 - "$ICE_DIR" "$ALLOW_DIR" "$PHRASES" "$KEPT" "$REMOVED" "$CN_MANIFEST" \
         "$UPSTREAM_ICE_REPO" "$UPSTREAM_ICE_COMMIT" <<'PYEOF'
import hashlib, json, os, re, sys, datetime

(ice_dir, allow_dir, phrases_out, kept_out, removed_out, manifest_out,
 repo, commit) = sys.argv[1:9]

sources = [
    ("s", os.path.join(ice_dir, "en_dicts", "cn_en_double_pinyin.txt")),
    ("p", os.path.join(ice_dir, "en_dicts", "cn_en.txt")),
]
key_re = re.compile(r"^[A-Za-z]+$")

deny = []
with open(os.path.join(allow_dir, "cn_en.deny"), encoding="utf-8") as fh:
    for line in fh:
        w = line.split("#", 1)[0].strip()
        if w:
            deny.append(w)

def denied(term):
    return any(marker in term for marker in deny)

table = {}
kept = []
removed = []
file_hashes = {}
for mode, path in sources:
    data = open(path, "rb").read()
    file_hashes[os.path.relpath(path, ice_dir)] = {
        "sha256": hashlib.sha256(data).hexdigest(),
        "bytes": len(data),
    }
    for raw_line in data.decode("utf-8").splitlines():
        line = raw_line.rstrip("\r")
        if not line or line.startswith("#"):
            continue
        if "\t" not in line:
            continue
        term, code = line.split("\t", 1)
        term = term.strip()
        code = code.strip()
        if not term or not code:
            continue
        if not key_re.match(code):
            removed.append((mode, term, code, "key not typeable in ASCII letters"))
            continue
        if denied(term):
            removed.append((mode, term, code, "game/fandom/niche denylist"))
            continue
        table.setdefault((mode, code), term)
        kept.append((mode, term, code))

# Curated additions: term<TAB>shuangpin code<TAB>full pinyin code. Each line
# carries its public source as a trailing comment (recorded in AUDIT.md §6).
with open(os.path.join(allow_dir, "cn_en.allow"), encoding="utf-8") as fh:
    for line in fh:
        body = line.split("#", 1)[0].rstrip()
        if not body.strip() or "\t" not in body:
            continue
        fields = body.split("\t")
        if len(fields) < 3:
            continue
        term = fields[0].strip()
        codes = [("s", fields[1].strip()), ("p", fields[2].strip())]
        for mode, code in codes:
            if not term or not key_re.match(code):
                continue
            table[(mode, code)] = term
            kept.append((mode, term, code))

with open(phrases_out, "w", encoding="utf-8") as fh:
    fh.write("# cn_en_phrases.tsv - system Chinese-English phrases (R59)\n")
    fh.write("# source: Rime Ice en_dicts/cn_en_double_pinyin.txt (mode s, Ziranma)\n")
    fh.write("#         and cn_en.txt (mode p, full pinyin), GPL-3.0-only;\n")
    fh.write("#         pins and SHA: data-licenses/english/cn_en.json\n")
    fh.write("# filtered by data-licenses/english/cn_en.deny; curated additions\n")
    fh.write("#         from cn_en.allow. format: mode<TAB>code<TAB>text\n")
    for (mode, code) in sorted(table):
        fh.write(f"{mode}\t{code}\t{table[(mode, code)]}\n")

with open(kept_out, "w", encoding="utf-8") as fh:
    fh.write("# kept phrases: mode<TAB>term<TAB>code\n")
    for mode, term, code in sorted(kept):
        fh.write(f"{mode}\t{term}\t{code}\n")
with open(removed_out, "w", encoding="utf-8") as fh:
    fh.write("# removed phrases: mode<TAB>term<TAB>code<TAB>reason\n")
    for mode, term, code, reason in sorted(removed):
        fh.write(f"{mode}\t{term}\t{code}\t{reason}\n")

data = open(phrases_out, "rb").read()
manifest = {
    "resource": "im/pinyin/cn_en_phrases.tsv",
    "resource_license": "GPL-3.0-only (derived phrase data, redistributed as a separable resource with attribution - see data-licenses/english/NOTICE and AUDIT.md)",
    "upstream": {
        "name": "Rime Ice",
        "repo": repo,
        "commit": commit,
        "files": [
            {"path": p, "file_sha256": v["sha256"], "bytes": v["bytes"]}
            for p, v in sorted(file_hashes.items())
        ],
        "license": "GPL-3.0-only",
    },
    "filter": "daily phrases, stock/options/futures and foreign-trade terms kept; game/fandom/niche entries and keys not typeable in ASCII letters removed (data-licenses/english/cn_en.deny); kept and removed lists committed beside this manifest",
    "curated": "data-licenses/english/cn_en.allow",
    "sha256": hashlib.sha256(data).hexdigest(),
    "bytes": len(data),
    "entries": len(table),
    "removed_entries": len(removed),
    "prepared_by": "tools/prepare_english_lexicon.sh",
    "prepared": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
}
with open(manifest_out, "w", encoding="utf-8") as fh:
    json.dump(manifest, fh, ensure_ascii=False, indent=2)
    fh.write("\n")
PYEOF

CN_SHA=$(sha256sum "$PHRASES" | awk '{print $1}')
CN_SIZE=$(wc -c < "$PHRASES" | awk '{print $1}')
CN_COUNT=$(grep -c -v -e '^#' -e '^$' "$PHRASES" || true)
CN_REMOVED=$(grep -c -v -e '^#' -e '^$' "$REMOVED" || true)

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
proper/technical allow-list entries ((C) 2026 Fcitx5 Fusion contributors).
The pinned MIT-licensed severe profanity list is applied by key at
generation time. No frequency-rank corpus content is included.

SHA-256: ${SHA}
Bytes:   ${SIZE}
Entries: ${COUNT}

System Chinese-English phrases (cn_en_phrases.tsv)

Phrase data derived from the Rime Ice cn_en lists (cn_en_double_pinyin.txt
and cn_en.txt, github.com/iDvel/rime-ice, commit ${UPSTREAM_ICE_COMMIT}),
GPL-3.0-only, redistributed as a separable data file under GPL-3.0-only.
Game/fandom/niche entries are removed by data-licenses/english/cn_en.deny;
the kept and removed lists are committed beside data-licenses/english/
cn_en.json. Curated finance/trade phrases are added from
data-licenses/english/cn_en.allow.

SHA-256: ${CN_SHA}
Bytes:   ${CN_SIZE}
Entries: ${CN_COUNT}
Removed: ${CN_REMOVED}
NOTICE

echo "emitted:  $EMITTED"
echo "manifest: $MANIFEST"
echo "phrases:  $PHRASES"
echo "cn manifest: $CN_MANIFEST"
echo "notice:   $WORK/NOTICE"
echo "entries:  $COUNT  sha256: $SHA"
echo "phrases:  $CN_COUNT  removed: $CN_REMOVED  sha256: $CN_SHA"
