# Glossary

Domain vocabulary for CrateBridge stem separation and downloadable models.

- **Model Catalog**: Curated list of available stem separation models and their compatible runtime.
- **Model Entry**: A selectable separation option presented to the user (which may comprise one or more model files).
- **Model File**: An individual downloadable asset belonging to a Model Entry or Runtime Library, identified by filename, size, and checksum.
- **Adapter**: The built-in processing interface that maps a Model Entry's expected inputs and outputs to CrateBridge's audio pipeline.
- **Runtime Library**: The shared on-device inference library required to execute downloaded Model Entries.
- **Installed Model**: A Model Entry whose Model Files are all present and verified on writable storage.
- **Stable Release**: A published, non-draft, non-prerelease GitHub Release tagged `vMAJOR.MINOR.PATCH` shipping `CrateBridge-mpc-arm64.zip` and a `sha256:` digest.
- **Staged Update**: A verified release archive extracted into `.update/stage/` with an `.update/apply.ready` manifest ready for swap by `run.sh`.
- **Rollback Backup**: The pre-update launcher copy stored in `.update/backup/` that `run.sh` automatically restores if an updated binary fails startup verification.
