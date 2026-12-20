# spec/: the contracts other programs read

*Current as of the 1.2 work (2026-12-14).*

Everything that leaves the device or the repository and is read by another program (the SDK, purrstrap, the companion app) is written down here, with test vectors, so two implementations cannot drift apart (plan1.md, "1.2 design" D6).

| Contract | Where | Version | Status |
|---|---|---|---|
| Board file (`sdk/boards/<id>.toml`) | [board/README.md](board/README.md) | `schema_version` 1 | built: `tools/board/boardgen.py`, tests in `tools/board/test_boardgen.py` |
| Catcall table and what guards each (`spec/catcalls.toml`) | [catcalls.toml](catcalls.toml) | `schema_version` 1 | built: `tools/check_catcalls.py` compares it with `catcall_get` and the permission names in the code |
| Release index (`release.json`) | [release/README.md](release/README.md) | `schema_version` 1 | built: `tools/release/make_release_json.py`, tests in `tools/release/test_make_release_json.py` |
| Repository index | `docs/14-store-and-repositories.md` | - | exists; schema file to come |
| App package | planned | - | design only (plan1.md D13) |
| UI ABI export table (`ui_abi/<release>.toml`) | [ui_abi/1.2.toml](ui_abi/1.2.toml) | `schema_version` 1, UI ABI 2 | built: `tools/check_ui_abi.py` fails a removed, moved or retyped export without a new `PURR_SHELL_ABI_VERSION`; tests in `tools/test_check_ui_abi.py` |
| Toolchain pin (`toolchain.toml`) | [toolchain.toml](toolchain.toml) | `schema_version` 1 | built: `tools/check_toolchain.py` compares it with `source.py` and `idf_component.yml` |

Rules: a contract carries its version; changes are additive inside a major version; a reader refuses a higher major version and says what to update; every change that breaks a vector bumps the version.
