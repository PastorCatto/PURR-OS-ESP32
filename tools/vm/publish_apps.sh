#!/bin/zsh
# Build the sample apps from Apps/<name>/, sign them with the developer key (id 4) and publish them to the dev
# repository folder that `purrstrap dev serve` serves. The passphrase comes from the environment of this one command.
#
#   PURRSTRAP_KEY_PASSWORD=... tools/vm/publish_apps.sh [app ...]      (default: notes beacon)
#
# Apps named in SYSTEM_APPS are also listed in modules.manifest (app-<name>.cat), so a fresh install gets them.
#
# Then:  python3 purrstrap/purrstrap.py dev serve --dir rel/devrepo --port 47801 --name "Claude's Mac"
set -e
ROOT=${0:A:h:h:h}
cd $ROOT
. ~/esp/esp-idf-v5.3.5/export.sh >/dev/null 2>&1
REPO=$ROOT/rel/devrepo
APPS=$ROOT/out/apps
mkdir -p $REPO $APPS
ps() { python3 purrstrap/purrstrap.py "$@"; }
SYSTEM_APPS=(messages nodes)
names=("$@"); (( $#names )) || names=(notes beacon)
for a in $names; do
  v=$(grep -m1 '^version' Apps/$a/manifest.toml | cut -d'"' -f2)
  t=$(grep -m1 '^description' Apps/$a/manifest.toml | cut -d'"' -f2)
  src=Apps/$a/$a.c
  if [[ -d Apps/$a/ui ]]; then     # an app with a UI description: compiled and carried inside the app (plan6.md)
    ps uidesc build --project Apps/$a --out out/apps/ui-$a | tail -1
    src=$src,out/apps/ui-$a/ui_blobs.c
  fi
  ps modules build --board any --source $src --entry ${a}_entry --kind app --name $a --version $v --out $APPS/$a.cat | tail -1
  ps keys sign --key signing_keys/new/developer.key --image $APPS/$a.cat --key-id 4 >/dev/null
  ps dev publish --file $APPS/$a.cat --dir $REPO --title "${(C)a}" --desc "$t" --manifest Apps/$a/manifest.toml | tail -1
  if (( ${SYSTEM_APPS[(Ie)$a]} )); then
    mkdir -p $REPO/recovery
    cp $APPS/$a.cat $REPO/recovery/app-$a.cat
    ps dev recovery --dir $REPO | tail -1
  fi
done
