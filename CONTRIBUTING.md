# Contributing to Underwater Hockey

Underwater Hockey is an underwater hockey game built in the open. Anyone can help: players, underwater
hockey referees and coaches, artists, C++ and Python developers, and people running coding agents.
You do not need permission to start. Read this page, pick something, and say on the issue that you
are on it.

## Ways to help

- **Play it and report what feels wrong.** Underwater hockey players know things no code review
  will catch: how a real flick travels, how a wall drive is defended, when the referees would stop
  play. Open an issue with the "Gameplay feel" template.
- **Comment on proposals.** Bigger changes start as an issue labelled `proposal`
  ([GOVERNANCE.md](GOVERNANCE.md)). "I play centre back and this is not how a press works" is a
  useful comment.
- **Fix a bug or build a feature.** Issues labelled `good first issue` are scoped to be done without
  knowing the whole codebase. `help wanted` issues are bigger.
- **Improve the docs.** If something here or in `docs/` was hard to follow, a PR that fixes it is
  welcome.

## Getting set up

You need:

- Unreal Engine **5.8** from the Epic Games Launcher (free; you accept Epic's EULA when you install
  it).
- **Windows:** Visual Studio 2022 with the "Game development with C++" workload.
  **Linux / macOS:** the toolchain your UE install expects, and `UE_ENGINE_DIR` pointing at it.
- **Git LFS** (`git lfs install` before you clone). Maps, assets, textures and audio are stored in
  LFS.
- Python 3 for the tests and tooling (`numpy` and `Pillow` only if you regenerate `RawAssets/`).

Then:

1. Fork the repository and clone your fork.
2. Windows: double-click `setup.bat`. Linux / macOS: `./setup.sh`. It copies the template mannequin
   from your engine install, compiles the editor target, builds the level and opens the editor.
3. Press Play in `PoolLevel`. Controls are in the [README](README.md).

The template mannequin is Epic sample content. `setup.bat` copies it from your own engine install
and it is gitignored; never commit it.

Without Unreal you can still work on the Python tooling, the metrics, the docs and the design notes:
the Python tests and `tests/cpp/run.sh` run anywhere.

## Finding your way around

- [README.md](README.md): what the game is and how to play.
- [CLAUDE.md](CLAUDE.md): the detailed architecture notes for every system. Despite the name it is
  for everyone; it started as notes for coding agents.
- `docs/`: one design note per system (AI tactics, referees, breath, touch controls, sim harness,
  iOS).
- [ROADMAP.md](ROADMAP.md): where the project is going.

## Working on an issue

1. **Check it is not already done.** Read the issue's comments, search open and closed PRs for its
   number, and look at recent commits in the files involved.
2. **Claim it.** Comment `Working on this.` on the issue before you start. A claim lasts 24 hours,
   or for as long as you show progress (a draft PR, pushed commits, an update). If someone else has
   a live claim, pick another issue or ask them on the issue. If you stop, say so.
3. **Keep the change small.** One issue per PR, and nothing the fix does not need. Found another
   bug? Open an issue for it.
4. **Prefer code over hand-made assets.** The level, materials and the player body are built from
   C++ and Python so every change is a readable diff. Add a `.uasset` only when there is no
   reasonable procedural route, and say why in the PR.
5. **Test it.**
   - `python3 tests/test_*.py`, `bash tests/cpp/run.sh` and `python3 Scripts/check_repo.py` (CI runs all three).
   - Compile and play in the editor for anything under `Source/`.
   - For AI behaviour, compare repeated headless batches before and after
     (`docs/sim_harness.md`). Single runs diverge after a few seconds and prove nothing.
6. **Open the PR** against the default branch and fill in the template. Say what you ran and what
   you did not. Screenshots or a short clip help reviewers of anything visual; put them in the PR
   description, not in the repository.

A maintainer reviews, compiles and merges. Please answer review comments within a few days. If a
PR waits on you for two weeks, a maintainer may close it; you can always reopen it.

## Using coding agents

AI-assisted contributions are welcome. The project was largely written with coding agents, and the
tooling for driving the editor from an agent (Unreal MCP, `Content/Python/claude_dev_tools.py`,
headless sim batches) is part of the repository.

- **Agents follow [AGENTS.md](AGENTS.md).** Point your agent at it. `CLAUDE.md` imports it for
  Claude Code; Codex, Cursor, Copilot and Gemini read `AGENTS.md` directly. The MCP configs for the
  editor's local Unreal MCP server are already in `.mcp.json`, `.cursor/`, `.codex/` and `.gemini/`.
- **You are responsible for what your agent opens.** Read the diff before you submit it, answer the
  review comments yourself, and do not open PRs in bulk.
- **Say what was not verified.** Most agents cannot run Unreal. A PR that says "not compiled" is
  fine; a PR that implies it was tested when it was not gets closed.
- **One claim, one PR.** Agents working through a backlog must check for claims and duplicates right
  before each issue, not once for the whole list.

## Assets, licences and provenance

- Everything you contribute is licensed under the project's licence (see [README](README.md#license)).
  By opening a PR you confirm you have the right to do that.
- Every asset must be your own work or under an open licence, taken from its original source, with
  the source, version and licence recorded in [NOTICE](NOTICE) in the same PR.
- Never commit Epic sample content (template mannequin, Starter Content), Fab or Marketplace packs,
  engine source, store art you do not own, or anything from another game.
- Do not copy code or art from other games. Learn from public documentation, the CMAS rules and
  papers, and write it yourself.

## Secrets

Never commit passwords, keystores, provisioning profiles, API keys or personal data. Signing
passwords go in the gitignored `Config/UserEngine.ini`. If you find a secret in the repository, or a
security problem in the game or its tooling, report it privately as described in
[SECURITY.md](SECURITY.md).

## Code of conduct

Everyone taking part follows the [Code of Conduct](CODE_OF_CONDUCT.md).
