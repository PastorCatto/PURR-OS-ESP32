# OTA channels

The signed over-the-air files, kept in the repository. One folder per channel; each is what `purrstrap dev serve --dir` hosts as it is.

| Folder | Who gets it |
|---|---|
| `stable/` | every device |
| `beta/` | only a device with **developer mode on** (and not hardened): the device refuses to use this channel otherwise, whatever server it is pointed at |
| `edge/` | the newest untested builds, developer mode only, like beta |

`legacy.list` names older GitHub releases that Broken Kitty offers under "Legacy versions". GitHub releases from 1.3 on are blank images for
flashing by cable; updates come from these folders.

Inside a channel folder:

- `recovery/`: `recovery.manifest`, `modules.manifest`, and the hash-named files they list (`kernel-<board>.cat`, `kittenos-<board>.kitt`, `loader-<board>.cat`, drivers, boot package). The boards are told apart by file name, not by folder.
- `build-info-<board>.json`: which commit built it (`git`, with `-dirty` when the tree had uncommitted changes), the version, the channel and the time. A person or the status page reads it; a device does not.

Modules (the command modules and kernel modules) go into the same folder with `--modules <folder or files>`, so they are updated together with the system image.

A device reads these folders from the **PURR2.0** branch of the repository (`CONFIG_PURR_OTA_FROM_REPO`, on; the branch is in `CONFIG_PURR_OTA_BASE`). The channel follows the build: a beta build reads `beta` (developer mode on), every other build reads `stable`. After the merge to main, change the branch there.

Publish a build into a channel (signs with the boot key, asks for its password once):

```
purrstrap dev ota --channel beta --version 1.3.0 --key signing_keys/new/boot.key --key-id 3 \
    --kernel-bin <build>/purros.bin --loader-bin <build>/purros.bin --kittenos-bin <build>/purros.bin
purrstrap dev serve --dir OTA/channels/beta
```

Versions: the version stays numeric and is not bumped for the channel. 1.3 is not out yet: beta carries its test builds and stable stays empty until the release, which only the owner publishes. The git id is shown next to the version, never inside it.
