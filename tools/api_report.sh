#!/usr/bin/env bash
# Report what changed in FVoyager's three interfaces since the revision BASE,
# as Markdown on standard output:
#
#   tools/api_report.sh BASE OLD NEW
#
#   the protocol     buf breaking   (viewer, server and Python client)
#   the Python API   griffe check   (users' scripts)
#   the plugin API   plugin_api.py  (plugins; OLD and NEW are folders made by
#                                    "plugin_api.py dump")
#
# It only reports: the status is 0 whatever changed, and 1 when a comparison
# could not be made. docs/BUILDING.md, "API changes", says how to run it.
#
# BUF and GRIFFE name the programs to use; plugin_api.py needs
# abi-compliance-checker.
set -uo pipefail

base=$1 old=$(realpath -m "$2") new=$(realpath -m "$3")
cd "$(git rev-parse --show-toplevel)" || exit 1
base=$(git rev-parse --verify --quiet "$base^{commit}") || { echo "No revision '$1'." >&2; exit 1; }
read -ra buf <<< "${BUF:-buf}"
read -ra griffe <<< "${GRIFFE:-griffe}"

work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
mkdir "$work/old"
git archive "$base" proto | tar x -C "$work/old" || exit 1
failed=0

# warn TEXT: also shown on the pull request's checks.
warn() { [ -z "${GITHUB_ACTIONS:-}" ] || echo "::warning title=API change::$1" >&2; }
fail() {
    echo "Could not be compared; see the log."; echo
    echo "$1 failed:" >&2; cat "$work/err" >&2
    failed=1
}
list() { sed 's/^/- /' "$work/out"; echo; }

echo "## API changes since \`${base:0:7}\`"; echo
echo "For information only: nothing here fails the build."; echo

echo "### Protocol"; echo
# buf ends with status 100 both for changes and for a schema that it cannot
# read, so read it first.
if ! "${buf[@]}" build . --config buf.yaml -o /dev/null > "$work/err" 2>&1; then
    fail "buf build"
else
    "${buf[@]}" breaking . --config buf.yaml --against "$work/old" --against-config buf.yaml \
        > "$work/out" 2> "$work/err"
    case $? in
        0) echo "Nothing removed, renumbered or retyped."; echo ;;
        100) echo "**Breaking: an older viewer, server or client may not work with this one**"; echo; list
             warn "The protocol changed incompatibly." ;;
        *) fail "buf breaking" ;;
    esac
fi

echo "### Python API"; echo
"${griffe[@]}" check fvoyager -s python/src -X -a "$base" -f oneline > "$work/out" 2> "$work/err"
status=$?
# griffe's status is 1 for changes and for errors alike, and both go to
# standard error.
grep -E '^[^ ]+\.py:[0-9]+: ' "$work/err" "$work/out" -h > "$work/found"
if [ $status -eq 0 ]; then
    echo "Nothing removed or changed incompatibly."; echo
elif [ -s "$work/found" ] && ! grep -q '^Traceback' "$work/err"; then
    mv "$work/found" "$work/out"
    echo "**Breaking: scripts that use these need changes**"; echo; list
    warn "The Python API changed incompatibly."
else
    fail "griffe"
fi

echo "### Plugin API"; echo
if [ ! -f "$new/commit" ]; then
    echo "There is no data of this build; see the step that saves it."; echo
    failed=1
elif [ ! -f "$old/commit" ]; then
    echo "Not compared: no build of the older version has been saved yet."; echo
elif tools/plugin_api.py compare "$old" "$new" > "$work/out" 2> "$work/err"; then
    saved=$(cat "$old/commit")
    if [ "$saved" != "$base" ]; then
        echo "Compared with \`${saved:0:7}\`, the latest one saved, so changes merged since are listed too."; echo
    fi
    cat "$work/out"
    if grep -q '^\*\*Breaking' "$work/out"; then warn "The plugin API changed incompatibly."; fi
else
    fail "tools/plugin_api.py"
fi
exit $failed
