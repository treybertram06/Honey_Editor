---
name: feature-workflow
description: Honey Editor's chunked feature workflow (todos/WORKFLOW.md). Use whenever work touches a plan under todos/ — breaking a milestone into chunks, starting/continuing a chunk ("let's do A1.2", "next step"), the user saying they built/tested something, reviewing a chunk's diff, or wrapping up/committing a chunk. Also when resuming feature work in a new session.
---

Feature work goes plan → milestone doc → chunks (one commit each). `todos/WORKFLOW.md` defines the doc levels, chunk sizing rules, statuses (⬜ 🔨 👀 ✅), the milestone template and the closed-chunk format. Read it before the first workflow action in a session.

Work out which phase the conversation is in and do that phase. Don't announce the phase by name; just do it. If it's unclear, ask briefly.

## Orient (any time feature work comes up)
Find the milestone doc (`todos/<feature>/<milestone>.md`; the parent plan's milestone heading links it). Its chunk statuses say where we are. A 🔨/👀 chunk means work is in flight: continue it rather than starting another.

## Plan a milestone (no milestone doc yet)
1. Read the parent plan, `CLAUDE.md` invariants, and earlier milestone docs in the folder (their Decisions / Found along the way).
2. Read the code the milestone touches. Ground chunks in real files and lines; call out where the plan's assumptions about the code are wrong.
3. Write the milestone doc from the template. Each chunk gets Goal / Touches / Shape / Edge cases & open questions / Done when, plus a suggested driver (default `you`; `claude` only for boilerplate/plumbing). Order the chunks so the editor works after each one.
4. Mark the milestone 🔨 in the parent plan with a link. Reply with the one-line chunk list and the questions blocking chunk 1. Don't implement.

## Start a chunk
1. Re-read the chunk, Decisions and inherited invariants, then the code it touches *now*. Refine the brief (signatures, data flow, edge cases: shape, not full code). If a placement would break an invariant, stop and flag it.
2. Ask the open questions (with recommendations) and confirm the driver in one AskUserQuestion. Record the answers under Decisions with the date. Mark the chunk 🔨.
3. By driver: `you` → step-by-step tutorial for this chunk only, no source edits. `claude` → implement exactly the brief. `pair` → implement the agreed part, tutorial for the rest. Out-of-scope findings go in *Found along the way*, never in the diff.
4. End with a short summary of what was built and the **hand test** to run. No review guide yet: code that fails the test will change, so reviewing it first wastes the user's time.

## Hand test (user reports a test result, a bug, or a behaviour they don't like)
The hand test comes **before** any code review. Fix reported bugs/behaviour (by driver: Claude edits for `claude`/`pair`, tutorial for `you`), then give the steps to re-test. Repeat until the user says the test passed without issues. Don't hand out a review guide or a review order in this phase.

## Review (only after the hand test passed)
1. Diff both repos: `git diff`, `git status --short`, and the same with `git -C Honey`. Read whole changed functions.
2. Check correctness (brief's edge cases, lifetimes, threading, error paths, no-project state, project close/reopen), invariants (any break = must fix), scope, and CLAUDE.md conventions.
3. Report **Must fix / Should fix / Nits** with `file:line` and why, plus teaching notes on anything subtle. Don't edit unless the driver is `claude` or the user asks. A must-fix that changes behaviour sends the chunk back to the hand test.
4. When Claude wrote code (`claude` / `pair`), also give the **review guide**: every created/edited file in both repos (mark each new / edited / moved-only, with a one-line note), grouped by repo, in a recommended review order (dependencies first: helpers and moved code, then new types bottom-up, then callers, then build files, then docs), each step saying what to look for. The user reviews it themselves and writes the commit notes while doing so.
5. Once Must fix is empty, mark the chunk 👀.

## Close (user is happy / "let's commit")
1. Never close an untested chunk.
2. Rewrite the chunk into the closed format from the actual diff (Implemented / Deviations / Deferred). Update Decisions and Found along the way; fix any later brief this chunk invalidated and say what changed. If it was the last chunk, mark the milestone ✅ here and in the parent plan, and check the plan's Done-when.
3. The user writes the commit message(s) while reviewing. Don't draft them unprompted; if asked, check theirs against the diff (missed changes, inaccuracies) or draft per WORKFLOW.md and the commit-style memory. The user commits.
4. When the whole plan is done (every milestone ✅), retire it: move the loose ends that exist only in its docs (Deferred lines, unresolved Found along the way items) into `todos/short_todos.md`, remove the plan's entry there, and delete the plan's folder in the final commit, after the user confirms.
