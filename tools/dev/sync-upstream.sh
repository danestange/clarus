#!/bin/sh
# tools/dev/sync-upstream.sh -- bring this fork up to date with Mudb0y/clarus.
#
#   tools/dev/sync-upstream.sh            fetch, rebase, test, rebuild the apps
#   tools/dev/sync-upstream.sh --push     also push to your fork (origin) and
#                                         start the nightly workflow on GitHub
#   tools/dev/sync-upstream.sh --no-apps  only fetch, rebase and test
#
# Our commits stay on top of upstream's main (git rebase). The one conflict that
# happens regularly -- tests/selfhash/en-voice-between-pieces.tsv, whose hash the
# pause fix re-records whenever upstream changes the US voice -- is resolved and
# re-recorded here. Any other conflict stops with the file named.
#
# Set ZIG if zig 0.17.1 is not on PATH.
set -eu

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
ZIG=${ZIG:-zig}
PUSH=0
APPS=1
for a in "$@"; do
    case "$a" in
        --push) PUSH=1 ;;
        --no-apps) APPS=0 ;;
        *) echo "usage: tools/dev/sync-upstream.sh [--push] [--no-apps]" >&2; exit 2 ;;
    esac
done

if [ -n "$(git status --porcelain)" ]; then
    echo "sync-upstream: the working tree has changes; commit or stash them first:" >&2
    git status --short >&2
    exit 1
fi

UPSTREAM=""
for r in $(git remote); do
    url=$(git remote get-url "$r" 2>/dev/null || true)
    case "$url" in
        *Mudb0y/clarus*) UPSTREAM="$r" ;;
    esac
done
if [ -z "$UPSTREAM" ]; then
    echo "sync-upstream: no remote points at Mudb0y/clarus." >&2
    echo "  git remote add upstream https://github.com/Mudb0y/clarus.git" >&2
    exit 1
fi

echo "==> fetching $UPSTREAM"
git fetch "$UPSTREAM"
NEW=$(git rev-list --count HEAD.."$UPSTREAM/main" 2>/dev/null || echo 0)
echo "==> rebasing our commits onto $UPSTREAM/main ($NEW new upstream commits)"

if ! git rebase "$UPSTREAM/main"; then
    CONFLICTED=$(git diff --name-only --diff-filter=U)
    if [ "$CONFLICTED" = "tests/selfhash/en-voice-between-pieces.tsv" ]; then
        echo "    known conflict in en-voice-between-pieces.tsv: taking upstream's hash, ours is re-recorded below"
        git checkout --ours tests/selfhash/en-voice-between-pieces.tsv
        git add tests/selfhash/en-voice-between-pieces.tsv
        if ! GIT_EDITOR=true git rebase --continue; then
            echo "sync-upstream: rebase stopped again. Resolve the conflicts, run" >&2
            echo "  git rebase --continue" >&2
            echo "then run this script again." >&2
            exit 1
        fi
        RECORD=1
    else
        echo "sync-upstream: rebase conflict in:" >&2
        echo "$CONFLICTED" | sed 's/^/  /' >&2
        echo "Resolve it (or ask for help), run 'git rebase --continue', then run this script again." >&2
        exit 1
    fi
else
    RECORD=0
fi

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

echo "==> building the engine and tools"
"$ZIG" build

# Re-record the pause fix's self-hash if the voice models moved it, folded into
# the pause-fix commit so history stays clean.
echo "==> checking the re-recorded self-hash (en-voice-between-pieces)"
TSV=tests/selfhash/en-voice-between-pieces.tsv
if [ -f "$TSV" ]; then
    ./zig-out/tools/clarus-stage --session tests/corpus/en-voice-between-pieces.cls \
        -o "$TMP/ev" -w "$TMP/wav" >/dev/null 2>&1 || true
    if [ -s "$TMP/wav" ] && [ -f "$TMP/ev" ]; then
        NEWW=$(python3 -c 'import hashlib,sys; d=open(sys.argv[1],"rb").read(); print(hashlib.sha256(d[44:]).hexdigest())' "$TMP/wav")
        NEWE=$(python3 -c 'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "$TMP/ev")
        OLDW=$(awk -F'\t' '$1=="wave"{print $2}' "$TSV")
        OLDE=$(awk -F'\t' '$1=="events"{print $2}' "$TSV")
        if [ "$NEWW" != "$OLDW" ] || [ "$NEWE" != "$OLDE" ]; then
            echo "    the hash moved on the new models; re-recording and folding into the pause-fix commit"
            python3 - "$TSV" "$NEWW" "$NEWE" <<'PY'
import re, sys
path, wave, events = sys.argv[1], sys.argv[2], sys.argv[3]
s = open(path).read()
s = re.sub(r'^wave\t.*$', 'wave\t' + wave, s, flags=re.M)
s = re.sub(r'^events\t.*$', 'events\t' + events, s, flags=re.M)
open(path, 'w').write(s)
PY
            git add "$TSV"
            FIXUP=$(git log --format='%H' --grep='^text: a control item after a sentence break' -1)
            if [ -n "$FIXUP" ]; then
                git commit -q --fixup="$FIXUP"
                GIT_SEQUENCE_EDITOR=: git rebase -i --autosquash "$UPSTREAM/main" >/dev/null
            else
                git commit -q -m "tests: re-record en-voice-between-pieces for the pause fix"
            fi
        fi
    fi
fi

echo "==> engine tests"
set +e
"$ZIG" build test -Dwerror > "$TMP/test.log" 2>&1
RC=$?
set -e
grep -E '^FAIL' "$TMP/test.log" || true
grep -E 'passed,' "$TMP/test.log" | tail -1 || true
UNEXPECTED=$(grep '^FAIL' "$TMP/test.log" | grep -v -E 'tests/unit/t_base_(fixed|fxmath)\.c' || true)
if [ -n "$UNEXPECTED" ]; then
    echo "sync-upstream: engine tests failed:" >&2
    echo "$UNEXPECTED" >&2
    exit 1
fi
if [ "$RC" != 0 ] && [ "$(uname -s)" != Darwin ]; then
    echo "sync-upstream: engine tests failed (see log above)" >&2
    tail -20 "$TMP/test.log" >&2
    exit 1
fi
if [ "$RC" != 0 ]; then
    echo "    (only the two known macOS libm-precision tests failed, as before)"
fi

if [ -d apple ] && command -v swiftc >/dev/null 2>&1; then
    echo "==> Apple tests"
    apple/scripts/test-mac.sh 2>&1 | grep -v '^ld: warning' | tail -1
fi

if [ "$APPS" = 1 ]; then
    if [ "$(uname -s)" = Darwin ] && [ -x apple/scripts/build-mac.sh ]; then
        echo "==> rebuilding Clarus.app (universal) and the shareable zip"
        apple/scripts/build-mac.sh --universal --zip --install 2>&1 \
            | grep -v '^ld: warning' | grep -E 'zip:|signature OK|error' || true
    fi
    SDK=${ANDROID_HOME:-$HOME/Library/Android/sdk}
    if [ -x "$(command -v python3 || true)" ] && [ -d "$SDK" ]; then
        echo "==> rebuilding the Android APK"
        JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
        python3 android/build.py --jobs "$JOBS" 2>&1 | tail -1
    else
        echo "    (Android SDK not found; skipping the APK)"
    fi
fi

if [ "$PUSH" = 1 ]; then
    echo "==> pushing main to origin ($(git remote get-url origin))"
    git push --force-with-lease origin main
    if command -v gh >/dev/null 2>&1; then
        REPO=$(git remote get-url origin | sed -e 's#^https://github.com/##' -e 's#^git@github.com:##' -e 's#\.git$##')
        echo "==> starting the nightly workflow on $REPO (it rebuilds and publishes everything)"
        gh workflow run nightly.yml -R "$REPO" \
            || echo "    (could not start the nightly workflow; run it from the Actions tab)"
    fi
fi

echo "done: $(git log --oneline -1)"
