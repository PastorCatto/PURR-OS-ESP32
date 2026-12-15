# release.json (schema 1)

One index of a release folder for programs that do not carry the firmware's manifest parser (the companion app, the SDK). Written by `tools/release/make_release_json.py <release-dir>` after `make_release.py`, and verified by `--check`.

Top level: `schema_version` (int, a reader refuses a higher one), `release`, `released`, `min_app_version` (the oldest companion app that may use this release), `toolchain` (`esp_idf`, `lvgl`, `kit`: what a build from source needs), `tags` (the tag folders and manifests read), `boards` (per board: `chip`, `flash_mb`, `partitions` with name, type, subtype, offset, size, taken from `PurrOS/partitions/<board>.csv`), `components` (one per manifest stanza: `component`, `version`, `board`, `chip`, `file`, `tag`, `manifest`, `size`, `sha256`, `key`, plus optional fields the stanza carries).

Rules: every `file` is present with the stated size and sha256 (the generator refuses otherwise); a reader checks the hash again after download and the signature through the firmware's own path, never trusting this file for trust: it is a map, not a signature. New fields may be added; a changed meaning raises `schema_version`.
