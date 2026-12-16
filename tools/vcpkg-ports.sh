#!/usr/bin/env bash
# Regenerates the pinned overlay ports in cmake/vcpkg-ports/ (see its README.md) from the git
# history of the vcpkg checkout in the PhotoshopAPI submodule. Only needed after bumping the
# submodule; building never needs vcpkg's history.
#
#   tools/vcpkg-ports.sh openimageio=3.0.9.1 fmt=11.2.0 libdeflate=1.22 eigen3=3.4.0#4
#
# A shallow checkout (CI) lacks the history: git -C deps/PhotoshopAPI/thirdparty/vcpkg fetch --unshallow
set -euo pipefail
cd "$(dirname "$0")/.."
vcpkg=deps/PhotoshopAPI/thirdparty/vcpkg
out=cmake/vcpkg-ports

for pin in "$@"; do
  name=${pin%%=*}
  spec=${pin#*=}
  version=${spec%%#*}
  port_version=0
  [[ $spec == *#* ]] && port_version=${spec#*#}
  # versions/<first letter>-/<port>.json maps each version to the git tree of its port directory.
  tree=$(node -e '
    const [db, version, pv] = process.argv.slice(1)
    const v = require(db).versions.find((e) =>
      (e.version ?? e["version-semver"] ?? e["version-string"] ?? e["version-date"]) === version && (e["port-version"] ?? 0) === Number(pv))
    if (!v) { console.error(`no ${version}#${pv} in ${db}`); process.exit(1) }
    console.log(v["git-tree"])' "$PWD/$vcpkg/versions/${name:0:1}-/$name.json" "$version" "$port_version")
  rm -rf "${out:?}/$name"
  mkdir -p "$out/$name"
  git -C "$vcpkg" archive "$tree" | tar -x -C "$out/$name"
  echo "$name $version#$port_version (git tree $tree)"
done
