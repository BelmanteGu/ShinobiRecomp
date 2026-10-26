# Project rules

These rules apply to every contribution, human or AI. They are enforced by CI where possible.

| # | Rule | Enforced by |
|---|------|-------------|
| 1 | **Everything is documented.** Every module, tool and decision has a doc in `docs/` (or a header comment for small files). A PR that adds behaviour without docs is not merged. | PR template checklist |
| 2 | **700 lines per file, maximum.** Applies to source, scripts and docs. Split by responsibility before reaching the cap. | `tools/check_line_limit.sh` in CI |
| 3 | **Everything comes with a print.** Every PR shows evidence: a screenshot, a log excerpt or a captured output, stored in `docs/media/` and linked from the PR and from `docs/PROGRESS.md`. | PR template checklist |
| 4 | **Everything lives on GitHub.** Work is pushed on a feature branch, never kept only locally. | branch protection (manual) |
| 5 | **Branches:** `main` (stable) and `dev` (integration). Features branch off `dev` as `feature/<n>-<slug>`, merge into `dev` by PR, and `dev` merges into `main` by PR. No direct commits on `main` or `dev`. The single exception is the initial bootstrap commit. | review |
| 6 | **Local checkout stays on `dev`** between tasks. | habit |
| 7 | **No game content in git.** No NSP/XCI/NCA, keys, firmware, extracted assets, or code and shaders derived from the game. They live in `private/`, which is gitignored. | `.gitignore`, review |
| 8 | **Reference repos are read-only.** They are cloned into `reference/` (gitignored) and are never edited there. Ideas are re-implemented in this repo, with credit in `docs/REFERENCES.md`. | `.gitignore` |
| 9 | **Commits are professional and describe the why.** Conventional prefixes: `feat`, `fix`, `docs`, `chore`, `refactor`, `test`. | review |

## Definition of done for a PR

- [ ] Docs updated (`docs/` and, if the state changed, `docs/PROGRESS.md`)
- [ ] No file above 700 lines (`tools/check_line_limit.sh` passes)
- [ ] Print attached (screenshot or log) and saved under `docs/media/`
- [ ] No game content committed
- [ ] PR targets `dev` (or `main` only from `dev`)
