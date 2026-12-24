# Agent workflow, scope & compatibility

Process rules for agent-assisted contributions. Adapted from the Surge Synth
Team shared rules (`sst-basic-blocks/doc/AGENTS-SHARED.md`), Surge XT
`AGENTS.md`, the Sineless agent guidance, and the `plugin-workflow` phase
gates. DSP math lives in `DSP_RULES.md`; thread safety in
`realtime-safety-rules.md`. Sources and rejected ideas are listed in
`external-references.md`.

## 1. Scope: one issue, one PR

- A PR does one well-defined thing. A PR that does two things will probably
  be closed with a request to split it.
- No drive-by changes: don't reformat code you didn't touch, rename things
  that work, refactor neighbouring code, or "tidy" files. Keep the diff as
  small as the fix allows.
- No threading or architecture overhauls in a fix PR. A specific race with a
  reproduction gets a narrow fix using the mechanisms already in the tree
  (atomics, `AbstractFifo`, cached raw parameter pointers), not a redesign.
- Discuss first (issue or PR description) before adding a substantial
  feature, changing the architecture, adding a dependency, or changing the
  saved-state format. Large surprise PRs will almost certainly be rejected.
- The human owns the PR. Do not push, comment, file issues, or open PRs
  unless asked for that specific act. Never push to `main` directly; PR
  only. If a local hook blocks pushes to `main`, keep it; do not bypass it.
- Never hand-edit `build/`, `dist/`, JUCE `FetchContent` output, or any
  generated file. Regenerate via the build.

## 2. Code style

- Match the file you are in: naming, brace style, includes, namespaces.
  When in doubt, copy the nearest similar code (e.g. `EchoEchoDSP.h`:
  namespace `echo_echo`, `#pragma once`, 4-space indent).
- Use clear, full variable names. Single letters only for loop indices and
  DSP maths that follow a published formula.
- `#pragma once` for headers (repo convention; do not switch to `#ifndef`
  guards).
- No `using namespace` in headers. File-local namespace aliases are fine.
- C++20 and nothing later (root `CMakeLists.txt` sets C++20). No
  `std::format`, `std::print`, or `std::expected`.
- Comments say _why_, not _what_. Usually one line. No narration
  (`// Step 1:`), no banners, no history (`// changed from X`,
  `// fix for #123`), no references to intermediate plan documents
  (`// Stage M3`), and no notes written to the reviewer. Git history and
  the PR body are where those go. Most lines need no comment.
- New files carry the same license header block as their neighbours, if any.

## 3. Warnings & portability

- Every target links `juce::juce_recommended_warning_flags`. New code must
  not add warnings; treat new warnings as errors locally (build and fix
  before opening the PR). Do not silence warnings with pragmas without a
  recorded reason.
- No raw x86 intrinsics. Use `juce::dsp` primitives and portable C++.
  Do not adopt Highway, pffft, SIMDE, or similar SIMD libraries without
  discussion; this repo's DSP is JUCE DSP.
- Paths go through `std::filesystem` and must survive UTF-8 names on
  Windows. The target is Windows-only, but never assume ASCII paths.

## 4. Compatibility: sound & state never silently change

- Old sessions must keep loading and sounding the same. Saved state is the
  APVTS parameter IDs plus the XML root tag (`AGENTS.md` §4). A change to
  saved state needs a version bump, a migration path for the old form, and
  a test that loads the old form (Surge `ff_revision` adapted to APVTS).
- Do not change the sound of an existing plugin unless that is the point of
  the issue. If it is, say so in the PR and provide a golden-reference
  render before/after (`DSP_RULES.md` §8).
- The parameter set of a shipped plugin is stable: do not add, remove, or
  reorder parameters in a DSP fix PR. New parameters are a feature PR with
  a state test.

## 5. Design gate & phase roadmap (new DSP only)

- Bugfixes: fix directly with a minimal diff. No design doc needed.
- New DSP algorithm or new plugin: write a short design note before any
  `.cpp` (in `docs/` or the PR description) covering the algorithm, state,
  parameter mapping, real-time-safety argument, and test plan. No DSP
  `.cpp` before the design is agreed.
- Phases for a new plugin: research (read the catalogs and blueprints) →
  design note → implement → headless tests → CMake build + pluginval.
  `README.md` covers the build steps; this gate adds the design step.

## 6. Tests (process rules)

- Add a regression test that fails without your fix, or tests that exercise
  the new behaviour. Use the existing `tools/headless-test` harness and put
  the suite next to similar tests.
- Never weaken, skip, or delete an existing test to get CI green. If a test
  fails on unmodified `main` too, say so in the PR.
- Tests must run in a few seconds, with no audio devices, network, user
  folders, or files outside the repo. Fixtures live in the repo and stay
  small.
