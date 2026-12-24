# 0003 – Derive the OTA update repository from the CI repository

## Context

`version.h` hard-coded `OTA_GITHUB_API_URL` to `joojoooo/OpenChess`, and `release.yml`
unconditionally ran `git-crypt unlock` with a secret only the upstream repo has. A fork
could therefore neither produce a release (the unlock step fails without the secret) nor
have its boards look at that release for OTA updates. Users who need a fix before it
lands upstream had no supported path.

## Options

1. **Inject `${{ github.repository }}` into `OTA_GITHUB_REPO` at release-build time and
   make the git-crypt steps conditional on the secret.** Upstream builds are unchanged;
   any fork's tagged build automatically serves OTA from its own releases. No per-fork
   source edits, so changes stay PR-able.
2. Edit `version.h` in the fork to point at the fork – simplest, but a permanent diff
   against upstream and easy to forget when rebasing.
3. Runtime-configurable OTA repo (NVS + web UI field) – most flexible, but more surface
   area (validation, UI, migration) for a rarely changed setting.

## Decision

Option 1. `version.h` exposes `OTA_GITHUB_REPO` (default upstream); `release.yml` rewrites
it with `github.repository`, skips git-crypt when `GIT_CRYPT_KEY` is empty, and derives
the Web Installer link from the repository owner.

## Consequences

- Fork releases build without ChessConnect (encrypted sources stay excluded by
  `scripts/chessconnect.py`); the workflow emits a warning saying so.
- A board must be flashed once (manual OTA upload or web flasher) with a fork-built
  firmware before it starts following that fork's releases.
- Local `dev` builds still default to upstream.
