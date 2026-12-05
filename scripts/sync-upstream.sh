#!/usr/bin/env bash
# Prepare and commit a local merge candidate. The workflow builds it before publishing.
set -euo pipefail

upstream_url=${UPSTREAM_URL:-https://github.com/8BiTw0LF/VeyAmux.git}
upstream_ref=${UPSTREAM_REF:-refs/heads/${UPSTREAM_BRANCH:-main}}
mode=${1:-}
review_dir=${SYNC_REVIEW_DIR:-}
review_event=${SYNC_EVENT:-}
summary() {
    printf '%s\n' "$*"
    if [[ -n ${GITHUB_STEP_SUMMARY:-} ]]; then printf '%s\n' "$*" >> "$GITHUB_STEP_SUMMARY"; fi
}
fail() { summary "$*" >&2; exit 1; }

output() { printf '%s\n' "$@" >> "${GITHUB_OUTPUT:-/dev/stdout}"; }
result() {
    output "status=$3" "updated=$1" "base=$base" "incoming=$incoming" "commit=$(git rev-parse HEAD)" "tag=$2"
}
review_required() {
    summary "$*" >&2
    # Record only a definitive merge or protected-path conflict. Fetch, tool,
    # test, and build failures must keep failing and are never cached.
    if [[ -n $review_dir ]]; then
        mkdir -p -- "$review_dir"
        printf 'base=%s\nincoming=%s\n%s\n' "$base" "$incoming" "$*" > "$review_dir/review.txt"
    fi
    result false '' review-required
    exit 2
}
[[ -z $(git status --porcelain) ]] || fail 'The fork checkout must be clean before syncing.'
base=$(git rev-parse HEAD)
case "$mode" in
    ''|--resolve)
        case "$upstream_ref" in refs/heads/*|refs/tags/*) ;; *) fail 'Upstream ref must identify a branch or tag.' ;; esac
        git check-ref-format "$upstream_ref"
        git fetch --no-tags "$upstream_url" "$upstream_ref"
        incoming=$(git rev-parse 'FETCH_HEAD^{commit}')
        if [[ $mode == --resolve ]]; then
            output "base=$base" "incoming=$incoming" "review_key=sync-review-v1-$base-$incoming"
            exit 0
        fi
        ;;
    --merge-resolved)
        [[ ${SYNC_BASE:-} == "$base" ]] || fail 'Resolved fork revision does not match HEAD.'
        incoming=$(git rev-parse 'FETCH_HEAD^{commit}')
        [[ ${SYNC_INCOMING:-} == "$incoming" ]] || fail 'Resolved upstream revision does not match FETCH_HEAD.'
        ;;
    *) fail 'Use --resolve, --merge-resolved, or no arguments.' ;;
esac
if git merge-base --is-ancestor "$incoming" "$base"; then
    summary 'The fork already contains the upstream revision.'
    result false '' unchanged
    exit 0
fi
# Only an identical immutable fork/upstream pair gets deduplicated, and only
# for scheduled runs. Explicit dispatch and push-triggered checks always retry.
if [[ $review_event == schedule && -n $review_dir && -s $review_dir/review.txt ]]; then
    {
        if IFS= read -r previous_base && IFS= read -r previous_incoming && [[ $previous_base == "base=$base" && $previous_incoming == "incoming=$incoming" ]]; then
            summary 'Review still required for this exact fork/upstream pair. No source or release was changed; the previous failure already notified the maintainer.'
            while IFS= read -r line; do summary "$line"; done
            result false '' review-pending
            exit 0
        fi
    } < "$review_dir/review.txt"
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
[[ -z $conflicts ]] || review_required "Manual merge required. Conflicting files:
$conflicts"

# A change to publication permissions or the fork's update channel needs human review.
protected=(.github/workflows .github/actions scripts/sync-upstream.sh scripts/build-appimage.sh
           src/AppUpdate.cpp src/AppUpdate.h src/PlayerBridgeUpdate.cpp packaging/VeyAmux-Installer.desktop)
# AppStream release-history updates are expected; the homepage must stay the fork.
if ! grep -Fq '<url type="homepage">https://github.com/Nolfad/VeyAmux</url>' packaging/veyamux.metainfo.xml; then
    review_required 'Manual review required: the AppStream homepage changed.'
fi
changed=$(git diff --cached --name-only "$base" -- "${protected[@]}")
[[ -z $changed ]] || review_required "Manual review required for CI, publishing or update-channel changes:
$changed"

"${bot[@]}" commit -m "Sync VeyAmux $version from upstream (${incoming:0:12})"
summary "Prepared $tag for build validation."
result true "$tag" updated
