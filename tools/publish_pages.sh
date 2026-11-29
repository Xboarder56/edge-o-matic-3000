#!/bin/sh
# Update one update-feed channel on gh-pages, keeping the other channel's files.
#
# Usage (CI): GH_TOKEN=... GITHUB_REPOSITORY=owner/repo \
#   tools/publish_pages.sh "<commit message>" <make_feed.py arguments after the pages dir>
#
# gh-pages is republished as a single commit each time, so old test images never accumulate in
# the branch history.
#
# Concurrent publishers (a release and a test build) are safe without a workflow concurrency group:
# the push is a compare-and-swap against the commit that was read (--force-with-lease). If another
# publish landed in between, this one starts over from the new site, so neither update is lost.
# Any failure exits non-zero, so a feed that was not updated fails the job visibly. Exit 3 means
# the channel already has this or a newer version (make_feed.py) and nothing was published.
set -eu

message="$1"
shift

# PAGES_REMOTE overrides the destination (local dry runs).
remote="${PAGES_REMOTE:-https://x-access-token:${GH_TOKEN:-}@github.com/${GITHUB_REPOSITORY:-}.git}"
feed_script="$(cd "$(dirname "$0")" && pwd)/make_feed.py"
attempts=10

attempt=1
while :; do
    work=$(mktemp -d)

    # Start empty only when gh-pages does not exist yet (ls-remote exit 2). Any other failure stops
    # here, so a network or auth error can never republish the site without the other channel.
    status=0
    git ls-remote --exit-code "$remote" refs/heads/gh-pages >/dev/null || status=$?
    if [ "$status" -eq 0 ]; then
        git clone -q --depth 1 --branch gh-pages "$remote" "$work/pages"
        expected=$(git -C "$work/pages" rev-parse HEAD)
        rm -rf "$work/pages/.git"
    elif [ "$status" -eq 2 ]; then
        mkdir -p "$work/pages"
        expected="" # lease: the branch must still not exist
    else
        echo "Cannot reach gh-pages (git ls-remote exit $status); feed not changed." >&2
        exit 1
    fi

    # Exit 3: the channel already has this or a newer version; nothing to publish.
    feed_status=0
    python3 "$feed_script" "$work/pages" "$@" || feed_status=$?
    if [ "$feed_status" -ne 0 ]; then
        exit "$feed_status"
    fi

    cd "$work/pages"
    git init -q -b gh-pages
    git config user.name "github-actions[bot]"
    git config user.email "41898299+github-actions[bot]@users.noreply.github.com"
    git add -A
    git commit -q -m "$message"
    # The lease is the full commit id read above (the object need not exist locally); an empty
    # lease means "gh-pages must still not exist". git compares it with the remote at push time.
    if git push -q --force-with-lease="refs/heads/gh-pages:$expected" "$remote" HEAD:refs/heads/gh-pages
    then
        find . -name version.txt -exec sh -c 'printf "%s: " "$1"; cat "$1"; echo' _ {} \;
        exit 0
    fi
    cd - >/dev/null

    if [ "$attempt" -ge "$attempts" ]; then
        echo "gh-pages kept changing; gave up after $attempts attempts. Feed not changed." >&2
        exit 1
    fi
    echo "gh-pages changed while publishing; retrying from the new site ($attempt/$attempts)." >&2
    attempt=$((attempt + 1))
    sleep $((attempt * 2))
done
