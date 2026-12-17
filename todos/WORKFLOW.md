# Feature workflow (AI-assisted)

How a large feature goes from plan to commits in reviewable, documented chunks. The point: every
step is small enough to review in one sitting, the plan doc is always the truth about where we are,
and a fresh Claude session can pick up exactly where the last one stopped by reading it.

## Three levels of doc

```
todos/<feature>/<feature>.md          Plan       — why, invariants, design, milestones (rarely changes)
todos/<feature>/<milestone>.md        Milestone  — inherited invariants, decisions, chunk list + status
   └─ chunks (sections in the milestone doc, not separate files)
```

- **Plan**: written once with `/tutorial` or plan mode. Opens with `## Invariants (hold across every step)`.
  A milestone's line here gets a status marker and a link to its milestone doc, nothing more.
- **Milestone doc**: created when work on the milestone starts (not up front: later
  milestones get planned with what earlier ones taught us). Template below.
- **Chunk**: one section in the milestone doc. **One chunk = one commit** (two if it touches the `Honey`
  submodule: engine commit first, then the outer repo with the submodule bump).

## What makes a good chunk

- **One concern.** If the commit message needs two unrelated bullets groups, it's two chunks.
- **Reviewable in one sitting:** aim for ≤ ~300 changed lines, excluding moved code.
- **Leaves the editor working.** Builds, starts with no project, opens a project. No half-wired features
  left reachable from the UI.
- **Observable.** Has a hand test ("done when") that shows it works. A pure-types chunk is fine if the
  next chunk is what exercises it; say so.
- **Ordered so nothing visible regresses in between** (e.g. hide `.meta` in the content browser in the
  same chunk that starts writing them).

## Chunk lifecycle

No commands to run: Claude recognises which phase the conversation is in (the `feature-workflow` skill)
and does that phase. Natural phrasing is enough: "let's start A1.1", "it builds, take a look", "let's commit".

| Status | Meaning | Who moves it |
|---|---|---|
| ⬜ todo | Spec'd in the milestone doc | — |
| 🔨 doing | Brief refined, questions answered; code is being written | Claude, at chunk start |
| 👀 review | Code written, hand test passed, being reviewed | Claude, once the test passed and review has no must-fix |
| ✅ done | Reviewed, doc updated, committed | Claude, at close |

1. **Start**: picks the next ⬜ chunk (or the named one), re-reads the plan invariants and the
   code it touches, and writes the brief into the chunk's section: files, shape of the change, edge
   cases, open design questions, done-when. Asks the open questions *before* code starts. Confirms the
   **driver** for this chunk:
   - `you`: user writes it, Claude guides (mentor mode, the default for anything worth learning).
   - `claude`: Claude writes it (boilerplate, plumbing, or something the user doesn't care to learn).
   - `pair`: Claude writes a named part, user writes the rest.
2. **Implement.** Stay inside the brief. Anything discovered that's out of scope goes in the milestone's
   *Found along the way* list, not into the diff. Ends with the hand test to run (no review guide yet).
3. **Build + hand test first** (user, via CLion). Bugs and unwanted behaviour get fixed and re-tested until
   the test passes cleanly. Reviewing code before it passes is wasted effort, since a failing test changes it.
   Claude never claims a chunk works without the user's test result.
4. **Review** (only after the test passed): Claude reviews the working diff (outer repo + `Honey/`) against
   the brief, the invariants and CLAUDE.md conventions. Findings are ranked: *must fix* (bug / invariant
   break), *should fix*, *nit*. Teaching notes where something is subtle. When Claude wrote the code, this
   is also when it gives the **review guide**: every created/edited file in both repos (new / edited /
   moved-only), in a recommended review order (dependencies first, callers after, build files and docs
   last), each with what to look for. The user reviews from that list and writes the commit notes as they go.
5. **Close**: Claude rewrites the chunk section into its done form (below), updates *Decisions*
   and *Found along the way*. **The user writes the commit message(s) and commits**; Claude checks them
   against the diff only when asked.
6. **Retire the plan** (once its last milestone is ✅): Claude moves every loose end that lives only in the
   plan's docs (*Deferred* lines and unresolved *Found along the way* items) into `todos/short_todos.md`,
   removes the plan's entry there if it has one, and deletes the plan's folder in the final commit. Git
   history keeps the docs, and the code and skills are the reference from then on.

Rule of thumb: one chunk per session is ideal. A new session resumes from the milestone doc alone: just say
"next chunk" or "let's continue A1".

## Milestone doc template

```markdown
# <Milestone id> — <name>

Parent: `<plan>.md` → <milestone>. Status: ⬜/🔨/✅

## Inherited invariants (do not violate)
<restated from the plan + CLAUDE.md, only the ones this milestone can plausibly break>

## Decisions
- YYYY-MM-DD: <decision> — <why>. (Every answered open question lands here.)

## Chunks

### <id>.1 — <name> ⬜
Driver: you | claude | pair
**Goal:** one sentence.
**Touches:** files.
**Shape:** types/functions/data flow, no full code.
**Edge cases / open questions:**
**Done when:** hand test.

### <id>.2 ...

## Found along the way
- <out-of-scope issue> → where it should go (a later chunk, short_todos.md, a later milestone)
```

**A closed chunk** keeps its heading (now ✅) and replaces the brief with three short lines, in the
style of `sample_game_plan/phase_1_5_projects.md`:

```markdown
### A1.2 — Registry scan + lifecycle ✅ implemented, hand-tested (commit abc1234)
Implemented: <what exists now, with file names>.
Deviations: <where it differs from the brief and why>, or "none".
Deferred: <what was consciously left for later, and where it went>.
```

## Commit messages

Match the user's own history (`git log -4` in both repos). Title line is the feature name (`Asset System`),
then a bare file header per file or file group (`mesh_builder.h/.cpp`), `- ` bullets in past tense, and
4-space indented `- ` sub-bullets for detail. No AI attribution trailer. If both repos change, the engine
(`Honey/`) commit carries the code bullets; the outer commit carries any editor-side files plus an
`Updated docs` section ending in `- Bumped Honey submodule`.
