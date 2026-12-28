# Working in this repository

- Keep Windows media, keys, firmware, private dumps, DDKs and generated binaries local. Inspect diagnostic artifacts for identifiers before publication.
- Prefer end-to-end tests. Record the commit, OS edition and build, architecture, firmware revision, machine and repeatable steps with a verifiable artifact. Distinguish cross-builds, host emulation and on-device runs.
- Never write unit tests after writing code. Before isolated testing, document the ways it can fail. Preserve coverage for failures that the end-to-end tests miss.
- Use disposable disk copies for bring-up. Keep physical storage inaccessible to experimental guests.
