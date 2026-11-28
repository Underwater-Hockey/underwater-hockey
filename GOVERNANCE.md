# How decisions are made

Underwater Hockey is small, so the process is light. It is modelled on the RFC process of the ArtCraft /
Craft apps projects, scaled down for one game.

## Roles

| Role        | Who                                         | Can                                                    |
| ----------- | ------------------------------------------- | ------------------------------------------------------ |
| Owner       | @Underwater-Hockey                          | Everything below, plus decide disputes and releases    |
| Maintainer  | Listed in `.github/CODEOWNERS`              | Review, merge, label and close issues and PRs          |
| Contributor | Anyone who opens an issue, comment or PR    | Propose, comment, claim issues, open PRs               |

Maintainers are added by the owner, usually after a run of good reviews and merged PRs.

## Everyday changes

Bug fixes, tuning, docs and features already on the [roadmap](ROADMAP.md) are ordinary PRs. They
merge with one maintainer's approval (not the author's own) once the checks pass and the maintainer
has compiled the change.

## Proposals

Open an issue with the `proposal` label first for:

- a new game mode, platform or major system;
- changes to the rules of play the game models (CMAS rules, referee procedure);
- networking or multiplayer;
- a new third-party dependency, plugin or asset pack;
- changes to [AGENTS.md](AGENTS.md), [CONTRIBUTING.md](CONTRIBUTING.md), this file or the licence.

Write the problem first and the idea second, and say what it affects. A maintainer starts the
comment period by posting its end date on the issue: **3 days**, or **7 days** for changes to this
process, the licence or the platforms. After that, the proposal is accepted when a maintainer other
than the author approves it and no maintainer objection is left unresolved. An objection gives a
reason and says what would resolve it. The owner can decide an objection, or accept or close a
proposal early, and says why on the issue.

An accepted proposal is not edited to change its meaning. Open a new one that says which one it
replaces.

## Releases

Store builds (Google Play, the App Store, TestFlight) are made and signed by the owner only. No
contributor or agent publishes a build.
