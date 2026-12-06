#!/usr/bin/env bash
# Only call with the complete checked assets from a successful trusted main run.
set -euo pipefail
assets=${1:?usage: publish-downloads.sh ASSETS_DIRECTORY COMMIT}
commit=${2:?usage: publish-downloads.sh ASSETS_DIRECTORY COMMIT}
: "${GH_REPO:?Set GH_REPO to owner/repository}"
[[ "$commit" =~ ^[0-9a-f]{40}$ ]]
assets=$(realpath "$assets")
files=(notaker-fedora-45-x86_64.rpm notaker-ubuntu-26.04-x86_64.deb
       notaker-arch-x86_64.pkg.tar.zst notaker-debian-13-x86_64.deb
       notaker-opensuse-tumbleweed-x86_64.rpm notaker-nixos-x86_64.tar
       source.json SHA256SUMS)
for file in "${files[@]}" release-notes.md; do test -s "$assets/$file"; done
(cd "$assets" && sha256sum --check SHA256SUMS)
python3 - "$assets/source.json" "$commit" "$GH_REPO" <<'PY'
import json, sys
identity = json.load(open(sys.argv[1]))
assert identity['commit'] == sys.argv[2], 'Source commit does not match release target'
assert identity['repository'] == sys.argv[3], 'Source repository does not match release target'
PY

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if gh api "repos/$GH_REPO/releases/tags/development" > "$work/release.json" 2> "$work/error"; then
    python3 - "$work/release.json" <<'PY'
import json, sys
assert not json.load(open(sys.argv[1])).get('immutable', False), 'Rolling downloads need a mutable prerelease'
PY
    # An old workflow rerun must never replace a newer build.
    relationship=$(gh api "repos/$GH_REPO/compare/development...$commit" --jq '.status')
    case "$relationship" in
        ahead|identical) ;;
        behind) echo 'A newer development build is already published; keeping it.'; exit 0 ;;
        *) echo "Development history diverged; refusing to replace it: $relationship" >&2; exit 1 ;;
    esac
    # Publish the checksum manifest last so a partial update is detectable.
    for file in "${files[@]}"; do
        gh release upload development "$assets/$file" --clobber
    done
    gh api --method PATCH "repos/$GH_REPO/git/refs/tags/development" \
        -f sha="$commit" -F force=true > /dev/null
    gh release edit development --title 'Latest development build' --prerelease --latest=false \
        --notes-file "$assets/release-notes.md" --draft=false
elif grep -Fq '(HTTP 404)' "$work/error"; then
    # GitHub creates a missing tag at --target. An existing orphaned tag must
    # already name this build; do not silently attach packages to another source.
    existing_commit=$(gh api "repos/$GH_REPO/git/matching-refs/tags/development" \
        --jq '.[] | select(.ref == "refs/tags/development") | .object.sha')
    if [[ -n "$existing_commit" && "$existing_commit" != "$commit" ]]; then
        echo 'Existing development tag does not match the tested build.' >&2
        exit 1
    fi
    paths=()
    for file in "${files[@]}"; do paths+=("$assets/$file"); done
    gh release create development "${paths[@]}" --target "$commit" \
        --title 'Latest development build' --prerelease --latest=false \
        --notes-file "$assets/release-notes.md"
else
    cat "$work/error" >&2
    exit 1
fi
