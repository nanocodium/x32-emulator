# Opencode session data (kept for session pickup)

Restore on any OS with: `python restore_session.py` (stdlib only; safe to
re-run — identical files are skipped, differing ones are backed up).

- `session_diff/` — verbatim copy of the assistant's per-session diff files
  (`%LOCALAPPDATA%`-adjacent opencode storage, `storage/session_diff/`)
  as of 2026-10-07. These belong to multiple sessions; the current X32
  emulator session is among them.

Deliberately NOT included:
- `auth.json` — local credentials (secret, machine-local).
- `opencode.db*` (~20 GB) — global database with all projects' sessions;
  too large for Git and not portable.
- `log/` (~47 MB), `snapshot/` (~190 MB), `tool-output/` (~351 MB) —
  routine/thumbnail data, mostly from unrelated sessions. Session-relevant
  tool outputs were already saved as real files under `analysis/` and
  `emulator/run4/`.

Authoritative pickup state lives in `SESSION_STATE.md`,
`emulator/BRINGUP_NOTES.md` and `emulator/EMULATION_STATUS.md`.
