/*
 * SPDX-FileCopyrightText: 2026 Fcitx5 Fusion contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef _FCITX_PINYIN_MIXED_PLACEMENT_H_
#define _FCITX_PINYIN_MIXED_PLACEMENT_H_

#include <memory>
#include <string_view>

#include <libime/pinyin/shuangpinprofile.h>

#include "segmentcomposer.h"

namespace fcitx {

enum class MixedPlacement { Drop, Behind, Lead };

// R59 admission rule, the single complete statement of the rule (owner
// decisions 2026-12-03 and 2026-12-04). Placement is decided per candidate
// here; R6 is the one pool-wide rule and is enforced by the caller.
// Inputs: `cand` (composed mixed candidate), `raw` (uncommitted input),
// `shuangpin` and `profile` (active input mode and ShuangpinProfile).
// Output: `Lead` (front region in ranker order; the caller shifts the lead
// region by 1 slot when the whole raw is also a strong Chinese reading),
// `Behind` (after all classical candidates), or `Drop` (omitted).
// Failure behaviour: a malformed candidate (misaligned sources/alignment)
// is classified over the aligned prefix only; an empty raw with a Shuangpin
// mode and no profile is never a strong Chinese reading.
// Rules:
//   * system phrases (Phrase provenance) always Lead;
//   * a whole-raw single English word:
//       - Exact/Canonical Leads, except a lowercase-typed 2–3 letter raw that
//         is exactly one complete pinyin syllable under the active profile
//         goes Behind (R8 — `ip`; typed uppercase `IP` still Leads).
//         Whole-input `ai` leads via the `l:ai` → AI system phrase;
//       - Completion is the empty-Chinese-head case of R3 below: it Leads when
//         the raw is at least 4 typed letters and is not itself one complete
//         pinyin syllable (R5 — `ipho`, `chatgpt`), otherwise Behind;
//       - Correction goes Behind;
//   * Drop any fused candidate containing a lowercase English segment of 1–3
//     letters inside a longer raw (R1);
//   * Drop any fused candidate containing a Completion-provenance English
//     segment that does not end at the end of the raw (whatever its case), or
//     a lowercase Correction-provenance English segment that does not end at
//     the end of the raw (R2);
//   * Lead when any English segment was typed with uppercase;
//   * Lead when a fused candidate's single lowercase English segment has at
//     least 4 typed letters, starts on a complete syllable boundary under the
//     active profile, and is either Exact/Canonical or a final-segment
//     Completion ending at the end of the raw whose typed span is not itself
//     a single complete pinyin syllable (R3 — e.g. `woxiangmaiipho` /
//     `woxdmlipho` leads, while `zhishichanquan` does not complete `quan` to
//     `Quantumult` on page 1);
//   * every other candidate goes Behind.
// R6 (caller-enforced across the pool, because one call sees one candidate):
// at most one Completion candidate per raw may take the lead region — the
// first in unified-ranker order; later Completion candidates go Behind even
// when this function returns Lead. Exact/Canonical words are not Completion
// candidates and are not limited by R6.
// Note: in full pinyin (and in Shuangpin profiles where a leading letter is
// not a valid initial), single-letter candidates for leading i/u/v (such as
// I南特热水听 and I) come from upstream LowerCaseMatchLetter (LibIME's
// classical decoder) and are outside this mixed admission rule.
MixedPlacement classifyMixedPlacement(
    const pinyin::UnifiedCandidate &cand, std::string_view raw,
    bool shuangpin,
    const std::shared_ptr<const libime::ShuangpinProfile> &profile);

// R6 helper: true when the candidate carries an English Completion segment.
bool hasCompletionEnglish(const pinyin::UnifiedCandidate &cand);

// True when the whole raw parses into complete syllables (and optional
// apostrophe separators), with a trailing partial syllable allowed only at
// the very end. Used by the caller to shift the lead region by one slot.
bool isStrongChinese(
    std::string_view raw, bool shuangpin,
    const std::shared_ptr<const libime::ShuangpinProfile> &profile);

} // namespace fcitx

#endif // _FCITX_PINYIN_MIXED_PLACEMENT_H_
