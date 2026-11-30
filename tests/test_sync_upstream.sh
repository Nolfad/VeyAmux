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
sync() { (cd "$fork" && env -u GITHUB_OUTPUT -u GITHUB_STEP_SUMMARY UPSTREAM_URL="$upstream" bash scripts/sync-upstream.sh); }
sync | tee "$fixture/result"
grep -q '^updated=true$' "$fixture/result"
grep -q '^tag=v2.2.3-nvidia-sync\.' "$fixture/result"
grep -q 'buildVersion("2.2.3")' "$fork/src/main.cpp"
grep -q 'VeyAmuxNvidiaTest' "$fork/src/main.cpp"
grep -q 'Nolfad/VeyAmux' "$fork/packaging/veyamux.metainfo.xml"
grep -q '2.2.3' "$fork/packaging/veyamux.metainfo.xml"
grep -qx 'fork README' "$fork/README.md"
grep -qx 'fork workflow' "$fork/.github/workflows/appimage.yml"
grep -qx 'release 2.2.3' "$fork/RELEASE_NOTES.md"
git -C "$fork" merge-base --is-ancestor "$(git -C "$upstream" rev-parse HEAD)" HEAD
sync | grep -q '^updated=false$'
# A real source conflict must still stop rather than discard either implementation.
before=$(git -C "$fork" rev-parse HEAD)
printf 'incoming incompatible feature\n' > "$upstream/src/feature.cpp"
git -C "$upstream" add .; commit "$upstream" real-conflict
if sync > "$fixture/conflict" 2>&1; then echo 'FAIL: real source conflict was accepted'; exit 1; fi
grep -q 'Manual merge required' "$fixture/conflict"
[[ $(git -C "$fork" rev-parse HEAD) == "$before" && -z $(git -C "$fork" status --porcelain) ]]
# A clean merge that alters the protected update channel also must not publish.
git -C "$upstream" reset --hard -q HEAD^  # only this temporary test fixture
printf 'changed update channel\n' > "$upstream/src/AppUpdate.cpp"
git -C "$upstream" add .; commit "$upstream" review-required
if sync > "$fixture/protected" 2>&1; then echo 'FAIL: update channel change was accepted'; exit 1; fi
grep -q 'Manual review required' "$fixture/protected"
[[ $(git -C "$fork" rev-parse HEAD) == "$before" && -z $(git -C "$fork" status --porcelain) ]]
echo 'Sync policy tests: OK'
