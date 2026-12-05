#!/usr/bin/env bash
# Exercises the sync workflow's conflict policy without the network or any real repository writes.
set -euo pipefail
script=$(realpath "$(dirname "$0")/../scripts/sync-upstream.sh")
fixture=$(mktemp -d)
trap 'rm -rf "$fixture"' EXIT
upstream="$fixture/upstream"
fork="$fixture/fork"
commit() { git -C "$1" -c user.name=Test -c user.email=test@example.invalid commit -qm "$2"; }
mkdir -p "$upstream"/{src,packaging,.github/workflows,scripts}
git -C "$upstream" init -q -b main
printf 'project(veyamux-linux VERSION 2.2.2 LANGUAGES CXX)\n' > "$upstream/CMakeLists.txt"
printf '    QCoreApplication::setApplicationName("VeyAmux");\n    QCoreApplication::setApplicationVersion(veyamux::diag::buildVersion("2.2.2"));\n' > "$upstream/src/main.cpp"
printf 'original policy\n' > "$upstream/src/AppUpdate.cpp"
printf 'original feature\n' > "$upstream/src/feature.cpp"
printf '<url type="homepage">https://github.com/8BiTw0LF/VeyAmux</url>\n<releases>2.2.2</releases>\n' > "$upstream/packaging/veyamux.metainfo.xml"
printf 'upstream README\n' > "$upstream/README.md"
printf 'upstream notes\n' > "$upstream/RELEASE_NOTES.md"
printf 'upstream workflow\n' > "$upstream/.github/workflows/appimage.yml"
git -C "$upstream" add .; commit "$upstream" base
git clone -q "$upstream" "$fork"
cp "$script" "$fork/scripts/sync-upstream.sh" 2>/dev/null || { mkdir -p "$fork/scripts"; cp "$script" "$fork/scripts/sync-upstream.sh"; }
sed -i 's/"VeyAmux"/"VeyAmuxNvidiaTest"/' "$fork/src/main.cpp"
sed -i 's/8BiTw0LF/Nolfad/' "$fork/packaging/veyamux.metainfo.xml"
printf 'fork README\n' > "$fork/README.md"
printf 'fork notes\n' > "$fork/RELEASE_NOTES.md"
printf 'fork workflow\n' > "$fork/.github/workflows/appimage.yml"
printf 'fork feature\n' > "$fork/src/feature.cpp"
git -C "$fork" add .; commit "$fork" custom
# A normal upstream release: exactly the metadata conflicts common in this fork.
sed -i 's/2\.2\.2/2.2.3/g' "$upstream/CMakeLists.txt" "$upstream/src/main.cpp" "$upstream/packaging/veyamux.metainfo.xml"
printf 'upstream newer README\n' > "$upstream/README.md"
printf 'release 2.2.3\n' > "$upstream/RELEASE_NOTES.md"
printf 'upstream newer workflow\n' > "$upstream/.github/workflows/appimage.yml"
git -C "$upstream" add .; commit "$upstream" release
# A published stable tag is selected independently of unreleased commits on main.
release_commit=$(git -C "$upstream" rev-parse HEAD)
git -C "$upstream" tag VeyAmux-V.2.2.3 "$release_commit"
printf 'unreleased feature\n' > "$upstream/src/unreleased.cpp"
git -C "$upstream" add .; commit "$upstream" unreleased
sync() {
    (cd "$fork" && env -u GITHUB_OUTPUT -u GITHUB_STEP_SUMMARY \
        -u UPSTREAM_BRANCH -u UPSTREAM_REF -u SYNC_BASE -u SYNC_INCOMING \
        -u SYNC_EVENT -u SYNC_REVIEW_DIR UPSTREAM_URL="$upstream" "$@")
}
run_sync() { sync "$@" bash scripts/sync-upstream.sh; }
resolve_tag() { sync UPSTREAM_REF=refs/tags/VeyAmux-V.2.2.3 bash scripts/sync-upstream.sh --resolve; }
resolve_tag > "$fixture/target"
fork_base=$(git -C "$fork" rev-parse HEAD)
grep -Fxq "base=$fork_base" "$fixture/target"
grep -Fxq "incoming=$release_commit" "$fixture/target"
grep -Fxq "review_key=sync-review-v1-$fork_base-$release_commit" "$fixture/target"
# A second phase must use the exact immutable commit fetched for the cache key.
sync SYNC_BASE="$fork_base" SYNC_INCOMING="$release_commit" bash scripts/sync-upstream.sh --merge-resolved | tee "$fixture/result"
grep -q '^updated=true$' "$fixture/result"
grep -q '^tag=v2.2.3-nvidia-sync\.' "$fixture/result"
grep -q 'buildVersion("2.2.3")' "$fork/src/main.cpp"
grep -q 'VeyAmuxNvidiaTest' "$fork/src/main.cpp"
grep -q 'Nolfad/VeyAmux' "$fork/packaging/veyamux.metainfo.xml"
grep -q '2.2.3' "$fork/packaging/veyamux.metainfo.xml"
grep -qx 'fork README' "$fork/README.md"
grep -qx 'fork workflow' "$fork/.github/workflows/appimage.yml"
grep -qx 'release 2.2.3' "$fork/RELEASE_NOTES.md"
git -C "$fork" merge-base --is-ancestor "$release_commit" HEAD
[[ ! -e "$fork/src/unreleased.cpp" ]]
run_sync UPSTREAM_REF=refs/tags/VeyAmux-V.2.2.3 > "$fixture/unchanged"
grep -Fxq 'status=unchanged' "$fixture/unchanged"
grep -Fxq 'updated=false' "$fixture/unchanged"
# Explicit manual opt-in to main adopts unreleased, non-conflicting changes.
run_sync > "$fixture/main"
grep -Fxq 'status=updated' "$fixture/main"
[[ -e "$fork/src/unreleased.cpp" ]]
# A moved HEAD or missing/mismatched fetch must not silently resolve a different pair.
if sync SYNC_BASE="$fork_base" SYNC_INCOMING="$release_commit" bash scripts/sync-upstream.sh --merge-resolved > "$fixture/mismatch" 2>&1; then
    echo 'FAIL: mismatching immutable input accepted'; exit 1
fi
grep -q 'Resolved fork revision does not match' "$fixture/mismatch"
# A real source conflict must still stop rather than discard either implementation.
before=$(git -C "$fork" rev-parse HEAD)
printf 'incoming incompatible feature\n' > "$upstream/src/feature.cpp"
git -C "$upstream" add .; commit "$upstream" real-conflict
review="$fixture/review"
conflict_commit=$(git -C "$upstream" rev-parse HEAD)
sync GITHUB_OUTPUT="$fixture/conflict-target" bash scripts/sync-upstream.sh --resolve
grep -Fxq "review_key=sync-review-v1-$before-$conflict_commit" "$fixture/conflict-target"
rc=0
sync SYNC_BASE="$before" SYNC_INCOMING="$conflict_commit" SYNC_EVENT=schedule \
    SYNC_REVIEW_DIR="$review" GITHUB_OUTPUT="$fixture/conflict-output" \
    GITHUB_STEP_SUMMARY="$fixture/conflict-summary" bash scripts/sync-upstream.sh --merge-resolved \
    > "$fixture/conflict" 2>&1 || rc=$?
[[ $rc == 2 ]]
grep -q 'Manual merge required' "$fixture/conflict"
grep -q 'src/feature.cpp' "$fixture/conflict-summary"
grep -Fxq 'status=review-required' "$fixture/conflict-output"
grep -Fxq 'updated=false' "$fixture/conflict-output"
[[ -s "$review/review.txt" ]]
[[ $(git -C "$fork" rev-parse HEAD) == "$before" && -z $(git -C "$fork" status --porcelain) ]]
# Exact same scheduled conflict is clearly reported as pending review, not success/publish.
run_sync SYNC_EVENT=schedule SYNC_REVIEW_DIR="$review" > "$fixture/repeated"
grep -Fxq 'status=review-pending' "$fixture/repeated"
grep -Fxq 'updated=false' "$fixture/repeated"
grep -q 'src/feature.cpp' "$fixture/repeated"
[[ $(git -C "$fork" rev-parse HEAD) == "$before" && -z $(git -C "$fork" status --porcelain) ]]
# Manual dispatch retries even a known conflict.
rc=0
run_sync SYNC_EVENT=workflow_dispatch SYNC_REVIEW_DIR="$review" > "$fixture/manual" 2>&1 || rc=$?
[[ $rc == 2 ]]
grep -Fxq 'status=review-required' "$fixture/manual"
# A truncated or invalid review marker fails open to retrying the real merge.
printf 'base=%s\n' "$before" > "$review/review.txt"
rc=0
run_sync SYNC_EVENT=schedule SYNC_REVIEW_DIR="$review" > "$fixture/truncated" 2>&1 || rc=$?
[[ $rc == 2 ]]
grep -Fxq 'status=review-required' "$fixture/truncated"
# Either changed immutable input invalidates the prior review, as does a fetch failure.
if run_sync SYNC_EVENT=schedule SYNC_REVIEW_DIR="$review" UPSTREAM_URL="$fixture/missing" > "$fixture/fetch-error" 2>&1; then
    echo 'FAIL: network-equivalent fetch error suppressed'; exit 1
fi
! grep -q 'status=review-pending' "$fixture/fetch-error"
printf 'another upstream commit\n' > "$upstream/src/another.cpp"
git -C "$upstream" add .; commit "$upstream" newer-conflict
rc=0
run_sync SYNC_EVENT=schedule SYNC_REVIEW_DIR="$review" > "$fixture/new-upstream" 2>&1 || rc=$?
[[ $rc == 2 ]]
grep -Fxq 'status=review-required' "$fixture/new-upstream"
printf 'another fork commit\n' > "$fork/src/forknew.cpp"
git -C "$fork" add .; commit "$fork" new-fork
before=$(git -C "$fork" rev-parse HEAD)
rc=0
run_sync SYNC_EVENT=schedule SYNC_REVIEW_DIR="$review" > "$fixture/new-base" 2>&1 || rc=$?
[[ $rc == 2 ]]
grep -Fxq 'status=review-required' "$fixture/new-base"
[[ $(git -C "$fork" rev-parse HEAD) == "$before" && -z $(git -C "$fork" status --porcelain) ]]
# A clean merge that alters the protected update channel also must not publish.
git -C "$upstream" reset --hard -q HEAD^^  # only this temporary test fixture
printf 'changed update channel\n' > "$upstream/src/AppUpdate.cpp"
git -C "$upstream" add .; commit "$upstream" review-required
rc=0
run_sync > "$fixture/protected" 2>&1 || rc=$?
[[ $rc == 2 ]]
grep -q 'Manual review required' "$fixture/protected"
[[ $(git -C "$fork" rev-parse HEAD) == "$before" && -z $(git -C "$fork" status --porcelain) ]]
git -C "$upstream" reset --hard -q HEAD^  # only this temporary test fixture
printf 'new upstream installer\n' > "$upstream/packaging/VeyAmux-Installer.desktop"
git -C "$upstream" add .; commit "$upstream" installer-review
rc=0
run_sync > "$fixture/installer" 2>&1 || rc=$?
[[ $rc == 2 ]]
grep -q 'packaging/VeyAmux-Installer.desktop' "$fixture/installer"
[[ $(git -C "$fork" rev-parse HEAD) == "$before" && -z $(git -C "$fork" status --porcelain) ]]
echo 'Sync policy tests: OK'
