#!/usr/bin/env bash
# Prepare and commit a local merge candidate. The workflow builds it before publishing.
set -euo pipefail

upstream_url=${UPSTREAM_URL:-https://github.com/8BiTw0LF/VeyAmux.git}
upstream_branch=${UPSTREAM_BRANCH:-main}
summary() {
    printf '%s\n' "$*"
    if [[ -n ${GITHUB_STEP_SUMMARY:-} ]]; then printf '%s\n' "$*" >> "$GITHUB_STEP_SUMMARY"; fi
}
fail() { summary "$*" >&2; exit 1; }

result() {
    printf 'updated=%s\nbase=%s\ncommit=%s\ntag=%s\n' "$1" "$base" "$(git rev-parse HEAD)" "$2" >> "${GITHUB_OUTPUT:-/dev/stdout}"
}
[[ -z $(git status --porcelain) ]] || fail 'The fork checkout must be clean before syncing.'
git check-ref-format "refs/heads/$upstream_branch"
base=$(git rev-parse HEAD)
git fetch --no-tags "$upstream_url" "refs/heads/$upstream_branch"
incoming=$(git rev-parse 'FETCH_HEAD^{commit}')
if git merge-base --is-ancestor "$incoming" "$base"; then
    summary 'The fork already contains the upstream revision.'
    result false ''
    exit 0
fi
git merge-base "$base" "$incoming" >/dev/null || fail 'No common ancestor. Check out the full fork history before syncing.'
version=$(git show "$incoming:CMakeLists.txt" | sed -nE 's/^[[:blank:]]*project\([[:blank:]]*veyamux-linux[[:blank:]]+VERSION[[:blank:]]+([0-9]+(\.[0-9]+)+)([[:blank:]].*|\))$/\1/p')
[[ $version =~ ^[0-9]+(\.[0-9]+)+$ ]] || fail 'Could not determine the upstream VeyAmux version from CMakeLists.txt.'
tag="v${version}-nvidia-sync.${incoming:0:12}"
bot=(git -c 'user.name=github-actions[bot]' -c 'user.email=41898282+github-actions[bot]@users.noreply.github.com')
tmp=$(mktemp -d)
cleanup() {
    if git rev-parse -q --verify MERGE_HEAD >/dev/null; then git merge --abort; fi
    rm -rf -- "$tmp"
}
trap cleanup EXIT
if ! "${bot[@]}" merge --no-ff --no-commit "$incoming"; then
    git rev-parse -q --verify MERGE_HEAD >/dev/null || fail 'Git could not start a merge.'
fi

# The fork owns its AppImage publishing pipeline and its short README; upstream
# docs remain linked there. Neither should produce routine version-bump conflicts.
git restore --source="$base" --staged --worktree -- README.md .github/workflows/appimage.yml

# Release notes describe the incoming upstream release, not the fork-only notes
# from the previous build. Preserve the upstream text on a documentation conflict.
if [[ -n $(git ls-files -u -- RELEASE_NOTES.md) ]]; then
    git restore --source="$incoming" --staged --worktree -- RELEASE_NOTES.md
fi

# Upstream stamps a numeric version in main.cpp; the fork stamps the release at build time.
# Normalize just an upstream literal version bump (direct or diagnostics-based), then
# let Git merge all other edits normally. Keep the incoming version when the fork
# shares the literal; otherwise preserve the fork's version override.
if [[ -n $(git ls-files -u -- src/main.cpp) ]]; then
    if git show :1:src/main.cpp > "$tmp/base" && git show :2:src/main.cpp > "$tmp/fork" && git show :3:src/main.cpp > "$tmp/upstream"; then
        literal='^[[:blank:]]*QCoreApplication::setApplicationVersion\(("[0-9]+(\.[0-9]+)+"|veyamux::diag::buildVersion\("[0-9]+(\.[0-9]+)+"\))\);[[:blank:]]*$'
        if [[ $(grep -Ec "$literal" "$tmp/base" || true) == 1 && $(grep -Ec "$literal" "$tmp/upstream" || true) == 1 ]]; then
            old_line=$(grep -E "$literal" "$tmp/base")
            sed -E "s~$literal~$old_line~" "$tmp/upstream" > "$tmp/normalized"
            if git merge-file -p "$tmp/fork" "$tmp/base" "$tmp/normalized" > "$tmp/merged"; then
                if grep -Fxq "$old_line" "$tmp/merged"; then
                    new_line=$(grep -E "$literal" "$tmp/upstream")
                    sed -E "s~$literal~$new_line~" "$tmp/merged" > src/main.cpp
                else
                    cat "$tmp/merged" > src/main.cpp
                fi
                git add -- src/main.cpp
            fi
        fi
    fi
fi
# This fork changes only the homepage in the upstream AppStream metadata. If
# a release bump conflicts nearby, reapply that exact change (never choose an
# entire side when other metadata edits would be lost).
meta=packaging/veyamux.metainfo.xml
if [[ -n $(git ls-files -u -- "$meta") ]]; then
    if git show ":1:$meta" > "$tmp/meta-base" && git show ":2:$meta" > "$tmp/meta-fork" && git show ":3:$meta" > "$tmp/meta-upstream"; then
        homepage='<url type="homepage">https://github.com/8BiTw0LF/VeyAmux</url>'
        fork_homepage='<url type="homepage">https://github.com/Nolfad/VeyAmux</url>'
        if [[ $(grep -Fc "$homepage" "$tmp/meta-base" || true) == 1 && $(grep -Fc "$homepage" "$tmp/meta-upstream" || true) == 1 ]]; then
            sed "s|$homepage|$fork_homepage|" "$tmp/meta-base" > "$tmp/meta-normalized"
            if cmp -s "$tmp/meta-normalized" "$tmp/meta-fork"; then
                sed "s|$homepage|$fork_homepage|" "$tmp/meta-upstream" > "$meta"
                git add -- "$meta"
            fi
        fi
    fi
fi
conflicts=$(git diff --name-only --diff-filter=U)
[[ -z $conflicts ]] || fail "Manual merge required. Conflicting files:
$conflicts"

# A change to publication permissions or the fork's update channel needs human review.
protected=(.github/workflows .github/actions scripts/sync-upstream.sh scripts/build-appimage.sh
           src/AppUpdate.cpp src/AppUpdate.h src/PlayerBridgeUpdate.cpp)
# AppStream release-history updates are expected; the homepage must stay the fork.
if ! grep -Fq '<url type="homepage">https://github.com/Nolfad/VeyAmux</url>' packaging/veyamux.metainfo.xml; then
    fail 'Manual review required: the AppStream homepage changed.'
fi
changed=$(git diff --cached --name-only "$base" -- "${protected[@]}")
[[ -z $changed ]] || fail "Manual review required for CI, publishing or update-channel changes:
$changed"

"${bot[@]}" commit -m "Sync VeyAmux $version from upstream (${incoming:0:12})"
summary "Prepared $tag for build validation."
result true "$tag"
