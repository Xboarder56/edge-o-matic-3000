#!/bin/sh
# Update one update-feed channel on gh-pages, keeping the other channel's files.
#
# Usage (CI): GH_TOKEN=... GITHUB_REPOSITORY=owner/repo \
#   tools/publish_pages.sh "<commit message>" <make_feed.py arguments after the pages dir>
#
# gh-pages is republished as a single commit each time, so old test images never accumulate in
# the branch history.
set -eu

message="$1"
shift

work=$(mktemp -d)
# PAGES_REMOTE overrides the destination (local dry runs).
remote="${PAGES_REMOTE:-https://x-access-token:${GH_TOKEN:-}@github.com/${GITHUB_REPOSITORY:-}.git}"

# Start empty only when gh-pages does not exist yet (ls-remote exit 2). Any other failure stops
# here, so a network or auth error can never republish the site without the other channel.
status=0
git ls-remote --exit-code --heads "$remote" gh-pages >/dev/null || status=$?
if [ "$status" -eq 0 ]; then
    git clone -q --depth 1 --branch gh-pages "$remote" "$work/pages"
    rm -rf "$work/pages/.git"
elif [ "$status" -eq 2 ]; then
    mkdir -p "$work/pages"
else
    echo "Cannot reach gh-pages (git ls-remote exit $status); feed not changed." >&2
    exit 1
fi

python3 "$(dirname "$0")/make_feed.py" "$work/pages" "$@"

cd "$work/pages"
git init -q -b gh-pages
git config user.name "github-actions[bot]"
git config user.email "41898299+github-actions[bot]@users.noreply.github.com"
git add -A
git commit -q -m "$message"
git push -q -f "$remote" gh-pages
find . -name version.txt -exec sh -c 'printf "%s: " "$1"; cat "$1"; echo' _ {} \;
