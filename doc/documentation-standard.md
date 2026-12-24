# Documentation Standard

This document owns the document tiers, routing, required structure, skill
package contract, review evidence format and the checks that keep them current.
The language and twin rules are stated in [`AGENTS.md`](../AGENTS.md) and applied
in section 3. Build and verification commands are owned by
[`doc/verification.md`](verification.md); code layout and comments by
[`doc/code-style.md`](code-style.md); configuration ownership by
[`doc/configuration-governance.md`](configuration-governance.md).

## Requirement Tiers

The tiers follow [`doc/code-style.md`](code-style.md):

- **MUST**: mandatory; the docs test group or review rejects a violation.
- **MUST NOT**: red line; the behavior is forbidden.
- **SHOULD**: review preference; a justified exception is allowed when stated.

## 1. Document Tiers

| Tier | Location | Owns | Does not own |
| --- | --- | --- | --- |
| Agent entry | `AGENTS.md` | repository map, task routing, cross-cutting working mode, commit rules | implementation detail |
| Topic reference | `doc/*.md` | one subject's current facts and its check entry point | another subject's background |
| Design contract | `doc/design/README.md`, `doc/design/profiles/`, `doc/design/targets/`, `doc/design/evals/` | visual language, target capability and evaluation fixtures | LVGL layout mechanics or runtime theme behavior |
| Skill package | `.agents/skills/<skill>/` | one executable workflow: trigger, sources, steps, constraints, handoff | a responsibility owned by another skill |
| Module README | `<module>/README.md` and `README_ZH.md` | module contract: interface, dependencies, state/concurrency and verification boundary where applicable | the parent layer's complete design |
| Local review evidence | generated logs, `build-context.json`, snapshots | support for findings in the conversation | tracked documentation or commit messages |

A new long-lived document MUST fit one row. A document that spans several rows
is split by ownership, not by file size.

## 2. Routing and Ownership

- [MUST] Add every new top-level task document to the Start Here table in
  [`AGENTS.md`](../AGENTS.md). A nested reference is reached through its owning
  document; a document that neither the table nor an owner reaches is not part
  of the documented surface.
- [MUST] State the document boundary in its first paragraph: what it owns and
  which document owns the adjacent subject.
- [MUST] Keep one owner per fact. Link to the owner instead of restating its
  constants, commands or rules. For example, hardware facts stay in the board
  backend and BSP README; the document registry only cites them.
- [MUST] Name the executable specification when behavior is machine-checked: a
  test, a lock file or a generated artifact. Current code, lock files and tests
  define behavior; prose does not override them.
- [MUST NOT] Preload unrelated documents. `AGENTS.md` and each skill route by
  task; a document is loaded when the task selects it.
- [MUST NOT] Add a CMake `FATAL_ERROR`, a mandatory Kconfig switch or a CI gate
  to enforce a documentation rule. Documentation quality is enforced by the
  docs test group and review, not by the firmware build.

## 3. Language and Translation

`AGENTS.md` states the language rules; this section applies them to document
work.

- [MUST] Agent-facing documents are English only: `AGENTS.md`,
  `.agents/skills/`, `doc/` and the tool documents under `tests/`.
- [MUST] Every module `README.md` ships with a Simplified Chinese
  `README_ZH.md` twin.
- [MUST] Both twins carry the switcher defined in `AGENTS.md` on line 1. The
  English `README.md` uses the first line; `README_ZH.md` uses the second:

  ```text
  **English** | [简体中文](README_ZH.md)
  [English](README.md) | **简体中文**
  ```

- Scope: the twin rule applies to module READMEs. A topic or design index under
  `doc/` is agent-facing and English-only; it does not need a `README_ZH.md`.
- [MUST] A `README.md` edit and its `README_ZH.md` counterpart change in the
  same commit.
- [MUST] Quoted product strings that appear on screen stay in their shipped
  language. Do not translate them to match the document language.
- [MUST NOT] Mix English and Chinese prose in one file. This section governs
  documents; source comments follow [`doc/code-style.md`](code-style.md).

## 4. Writing Rules

1. [MUST] Base reference documentation on current implementation facts a reader
   can verify from tracked sources, tests or reproducible checks. For skill
   guidance, see section 5.3. Exclude process records, one-off measurements
   and facts that depend on a particular machine or conversation.
2. [MUST] Cover only the owned module. Explain an unrelated module only by
   linking to its owner.
3. [MUST] Use the requirement tiers for normative content. A rule that is not
   enforced is marked `SHOULD`, not `MUST`.
4. [MUST] Give commands that run as written, including the entry point and the
   condition under which they apply.
5. [SHOULD] Make every rule verifiable where possible. Prefer a test, lint or
   link check over a slogan.
6. [SHOULD] Use tables for mappings: path to responsibility, task to document,
   change to test suite, parameter to rule. Use prose for invariants and reasons.
7. [MUST] Link instead of copying. Duplicated values drift.
8. [MUST] State limitations explicitly. A design document names its current
   implementation limits; a review report names what was not checked.
9. [MUST NOT] Invent evidence. A green harness, a compile or one default
   screenshot does not prove state coverage or runtime behavior.
10. [MUST] Record provenance for a derived skill in `references/inspiration.md`:
    the sources studied, what was changed and what was not vendored.

## 5. Required Structures

### 5.1 Agent Entry

```markdown
# Repository Guide

## Map
- directory -> responsibility

## Start Here
| Task | Read |
| --- | --- |
| ... | `doc/<topic>.md` |

## Default Working Mode
## Coding Style
## Documentation Style
## Commits
## Skills
| Scenario | Skill |
```

The Map holds repository locations and ownership pointers; cross-cutting rules
belong to their owning section. Start Here is the task router and MUST list every
top-level task document; a nested reference is reached through its owner.
Cross-cutting rules stay short; the owning topic document holds the detail.

### 5.2 Topic Reference

```markdown
# <Subject>

<One paragraph: what this document owns and what the adjacent owner covers.>

## <Fact section>
## <Fact section>
## <Check entry point or verification tier>
```

The opening boundary statement is required. Commands, paths, exit codes and
thresholds MUST match the current implementation. A document that describes a
contract MUST point to the test or lock file that decides agreement.

### 5.3 Skill Package

Use the skill to guide a decision or improve a result. Keep descriptions of
existing screens, component behaviour and device constants with their owners.
Link to those facts when they change a decision. To assess the value of an
instruction, compare likely work with and without it. Look for a tradeoff it
reveals, an error it prevents or a refinement that survives a product change.

```text
<skill>/
  SKILL.md
  references/        # optional for an original skill; required for a derived skill
    inspiration.md   # required for a derived skill
    <topic>.md
  assets/            # optional templates
  scripts/           # optional executable checks
  tests/             # optional tests for the scripts
  agents/
    openai.yaml      # optional interface metadata
  LICENSE            # required for a derived skill
```

`SKILL.md` starts with frontmatter:

```markdown
---
name: <exact directory name>
description: <what it does>. Use when <trigger>.
---

# <Title>

<What the skill produces and does not produce.>

## Sources of Truth    # when the workflow depends on profiles, locks or scripts
## Workflow
## <Domain rules and tables>
## Prohibited           # or fold constraints into domain rules
## Handoff              # or end with a Report/Verify section
```

The headings are a default. A skill MUST state its trigger (frontmatter),
executable steps, constraints and handoff in some form; a domain heading may
replace `Prohibited` or `Handoff`. It SHOULD name the sources it depends on when
they are not self-evident.

- [MUST] `name` equals the skill directory name and `description` is non-empty.
- [MUST] Every `references/*.md` and `assets/*.md` file is linked from
  `SKILL.md`, and every such link resolves to a file.
- [MUST] `agents/openai.yaml` contains `display_name` when the file exists.
- [MUST] The skill names what it does not own and hands that work to the owning
  skill.
- [MUST] A script's role is stated: advisory evidence or a pass/fail decision.
- [SHOULD] Use a Sources of Truth section when the workflow depends on profiles,
  locks or scripts; a step-only skill may fold the sources into the workflow.
- [SHOULD] Give review skills a report schema with identifiers, evidence,
  findings and limitations.

### 5.4 Module README

The headings below are the default. A module that owns a different concern may
replace a heading with a domain heading, but it MUST state its interface,
dependencies, state/concurrency ownership and test boundary where they apply.

```markdown
**English** | [简体中文](README_ZH.md)

# <module>

<One-sentence responsibility and boundary.>

## Public API
## Configuration and Dependencies
## State and Concurrency
## <Domain section>
## Test Boundary
```

- The interface section states success, failure, partial progress and resource
  ownership for each call.
- The state/concurrency section names the single owner, lock order, timeout and
  failure-retry semantics.
- The test-boundary section states both what host tests cover and what they do
  not cover. Driver timing, RF, DMA and power consumption are hardware checks,
  not host-test evidence.
- A large module adds Design Invariants for behavior that a local refactor must
  not change.
- A submodule README links the parent README for the complete design instead of
  copying it.

### 5.5 Review Evidence

Give review findings in the conversation, without creating a report file.
Include the applicable details:

- the resolved subject: product, profile, target, artifact or session;
- evidence paths: screenshots, `sim.tree`, logs or `build-context.json`;
- the selected scope: pages, states, scenarios, gestures, device operations or
  commands as applicable;
- findings with a rule, location and concrete fix; use `blocker`, `major` or
  `minor` when the review defines a severity scale;
- unverified items: unreachable states, states the harness cannot reproduce and
  hardware-only behavior.

```json
{
  "profile_id": "...",
  "profile_version": 1,
  "target_id": "...",
  "evidence": {"screenshot": "...", "tree": "..."},
  "findings": [
    {
      "severity": "blocker|major|minor",
      "scope": "universal|profile",
      "rule": "...",
      "node": "...",
      "message": "...",
      "fix": "..."
    }
  ],
  "limitations": ["..."]
}
```

Keep generated reports and device logs local. The example uses the design-review severity scale. A
review that has no design pair uses the subject and evidence fields that apply
and keeps `findings` and `limitations`.

## 6. Machine Checks

| Check | Command | Enforced contract |
| --- | --- | --- |
| Markdown links | `python3 tools/agent/mt.py py docs` | Every relative link in an owned Markdown file resolves, including initialized submodules; fenced code, external schemes, anchors and absolute paths are skipped |
| Skill registry | `python3 tools/agent/mt.py py docs` | Frontmatter, `name`/directory agreement, non-empty description, complete reference/assets linking and `display_name` |
| Documentation change tier | `python3 tools/agent/mt.py py docs` | Documentation, Markdown and tool-only changes use the directly affected Python groups instead of the firmware gate; the docs group is the default for `doc/`, `AGENTS.md`, `.agents/skills/` and Markdown; skill helper changes add `skill-tools` or `design-skills` |

The checks live in [`tests/docs/test_doc_links.py`](../tests/docs/test_doc_links.py),
[`tests/docs/test_skill_registry.py`](../tests/docs/test_skill_registry.py) and
the group definitions in [`tests/run_python_tests.py`](../tests/run_python_tests.py).
The verification scope table in [`doc/verification.md`](verification.md) selects
the group for a change.

A link check covers relative paths only. An external URL, an anchor and a code
fence are not evidence that the surrounding text is current; review still owns
accuracy. A link inside inline code is still checked; use a fenced block for
literal link syntax.

## 7. Definition of Done

- [ ] The document is reachable from the Start Here table in `AGENTS.md`,
      directly or through its owning document.
- [ ] The first paragraph states what the document owns and what it does not.
- [ ] Reference material describes verifiable implementation facts. Skills
      guide decisions. Each document links the owner of adjacent subjects.
- [ ] Normative rules use `MUST`, `MUST NOT` or `SHOULD`, and each `MUST` has a
      check or a reviewable condition.
- [ ] Every command and path exists and runs as written.
- [ ] Agent-facing text is English; a module README has its `README_ZH.md`
      twin, the line-1 switchers are correct and both files change together.
- [ ] A skill satisfies the registry contract and has no unlinked reference or
      asset.
- [ ] The document and commit message stand on their own without local
      artifacts, verification transcripts or session history.
- [ ] `python3 tools/agent/mt.py py docs` passes; skill helper changes also run
      `skill-tools` or `design-skills`.
- [ ] No build gate, Kconfig switch or new prohibition was added to enforce the
      document.

## 8. Rejected Patterns

- An agent entry that explains everything, so every task loads unrelated
  material.
- A document that copies constants from another document and drifts.
- A skill that lists knowledge without a trigger, executable steps and stated
  constraints.
- A reference file that no `SKILL.md` links.
- An English README edit without its Chinese twin.
- A test pass offered as proof of a visible state or interaction.
- A report that states a conclusion without an evidence path or an unverified
  list.
- An unimplemented capability described as supported, or a fixture target
  described as supported hardware.
