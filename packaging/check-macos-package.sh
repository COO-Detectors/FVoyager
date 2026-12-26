#!/bin/bash
# Checks a macOS package (.dmg) as a user would meet it: copies the app out
# of the image and, from there, checks that
#   - every library it names is inside it or part of macOS, and no folder of
#     the build machine is searched for one;
#   - its signature is intact;
#   - fvoyager and fvoyager-server run, without the caller's environment, and
#     every bundled plugin loads.
#
#   packaging/check-macos-package.sh FVoyager-<version>-macos-arm64.dmg
set -euo pipefail

dmg=$1
work=$(mktemp -d)
work=$(cd "$work" && pwd -P)
mount="$work/dmg"
trap 'hdiutil detach "$mount" -quiet 2>/dev/null || true; rm -rf "$work"' EXIT

mkdir "$mount"
hdiutil attach "$dmg" -mountpoint "$mount" -nobrowse -readonly -quiet
ditto "$mount/FVoyager.app" "$work/FVoyager.app"
hdiutil detach "$mount" -quiet
app="$work/FVoyager.app"
contents="$app/Contents"
failed=0
fail() { echo "::error::$*"; failed=1; }

# The @rpath folders of a binary, with its own folder filled in.
rpaths() {
  local dir
  dir=$(dirname "$1")
  otool -l "$1" | awk '/cmd LC_RPATH/ {r = 1} r && $1 == "path" {sub(/^ *path /, ""); sub(/ \(offset.*/, ""); print; r = 0}' |
    sed -e "s|^@loader_path|$dir|" -e "s|^@executable_path|$contents/MacOS|"
}

main_rpaths=$(rpaths "$contents/MacOS/fvoyager")
count=0
while IFS= read -r file; do
  file -b "$file" | grep -q Mach-O || continue
  count=$((count + 1))
  name=${file#"$app/"}
  own_rpaths=$(rpaths "$file")
  while IFS= read -r dir; do
    case $dir in ''|"$app"/*) ;; *) fail "$name looks for libraries in $dir" ;; esac
  done <<< "$own_rpaths"

  own_id=$(otool -D "$file" | sed 1d)
  while IFS= read -r lib; do
    [ "$lib" != "$own_id" ] || continue
    case $lib in
      /usr/lib/*|/System/Library/*) continue ;;
      @executable_path/*) found="$contents/MacOS/${lib#@executable_path/}" ;;
      @loader_path/*) found="$(dirname "$file")/${lib#@loader_path/}" ;;
      @rpath/*)
        found=
        while IFS= read -r dir; do
          if [ -n "$dir" ] && [ -e "$dir/${lib#@rpath/}" ]; then found="$dir/${lib#@rpath/}"; break; fi
        done <<< "$own_rpaths"$'\n'"$main_rpaths" ;;
      *) found= ;;
    esac
    if [ -z "$found" ] || [ ! -e "$found" ]; then fail "$name needs $lib, which is not in the app"; fi
  done < <(otool -L "$file" | sed -n 's/^[[:space:]]\(.*\) (compatibility.*/\1/p')
done < <(find "$app" -type f)
echo "$count programs, libraries and plugins looked at"
[ "$count" -gt 0 ] || fail "no programs in $dmg"

codesign --verify --deep --strict --verbose=2 "$app" || fail "the signature does not verify"
plutil -lint "$contents/Info.plist" || fail "Info.plist is not valid"

# Nothing of the caller's environment: no DYLD_*, QT_* or PATH.
mkdir "$work/home"
run() { (cd "$work/home" && env -i HOME="$work/home" TMPDIR="$work" PATH=/usr/bin:/bin "$@"); }
for program in fvoyager fvoyager-server; do
  run "$contents/MacOS/$program" --version || fail "$program --version failed"
  run "$contents/MacOS/$program" --self-test || fail "$program --self-test failed"
done

# With the real platform plugin (cocoa), which the package must hold.
plugins=$(run "$contents/MacOS/fvoyager" --list-plugins) || fail "fvoyager --list-plugins failed"
echo "$plugins"
expected=$(find "$contents/PlugIns/fvoyager" -name '*.so' | wc -l | tr -d ' ')
loaded=$(grep -c "^loaded .*$contents/PlugIns/fvoyager/" <<< "$plugins" || true)
if [ "$expected" -eq 0 ] || [ "$loaded" != "$expected" ]; then fail "$loaded of $expected plugins loaded"; fi

profiles=$(find "$contents/Resources/fvoyager/profiles" -name '*.toml' | wc -l)
[ "$profiles" -gt 0 ] || fail "no instrument profiles in the app"

[ "$failed" = 0 ] && echo "$(basename "$dmg"): passed"
exit "$failed"
