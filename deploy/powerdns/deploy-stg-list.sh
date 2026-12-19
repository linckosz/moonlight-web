#!/usr/bin/env bash
# deploy-stg-list.sh — let production open one CI staging build: publish its
# list of official interfaces at stream.{MW_DOMAIN}/v1/interfaces/, from a host
# folder (docker-compose.yml: /root/mw-stg-lists:/srv/stg-lists:ro).
#
#   ./deploy-stg-list.sh <full sha>            show the names it would write — writes nothing
#   ./deploy-stg-list.sh <full sha> --apply    build the two lists and put them in place
#   ./deploy-stg-list.sh <full sha> --apply --replace   the same over different lists of that name
#   ./deploy-stg-list.sh --prune               show the lists of staging builds that are behind
#   ./deploy-stg-list.sh --prune --apply       remove them
#
# A staging build (release.yml, channel=staging) is named
# <last release>.g<3 hex of its commit>-stg, `.stg` in its Linux packages, and
# the entry page holds it to the list of that exact name (bootstrap/v1/
# official.js, STAGING); without one, production refuses it. Releases carry
# their lists in their tags; a staging build has no tag, so its lists live here.
#
# What runs: this checkout's scripts/interface-list.mjs — the one of the tag
# production is on — in a container pinned by digest, offline. The commit
# named is only read, through git objects (--ref): never checked out, nothing
# of it executed. It must be on origin/main. Nothing from CI is trusted.
#
# Prune: a staging build cut from a release older than the latest one is
# behind; its lists are removed, and so are all but the ten newest otherwise. A
# machine still on such a build is then refused, and updates to the release.
set -Eeuo pipefail
trap 'echo "deploy-stg-list.sh: stopped at line $LINENO — \"$BASH_COMMAND\" failed (exit $?)" >&2' ERR

DEST=/root/mw-stg-lists
KEEP=10
# node:22-bookworm carries git, which interface-list.mjs reads the commit with.
# Pulled once by hand (README, Official interfaces); `docker run --pull never`.
NODE_IMAGE='node:22-bookworm@sha256:__DIGEST__'
# The names official.js asks for, and Caddyfile.tmpl serves: one pattern.
NAME_RE='^[0-9]{1,4}\.[0-9]{1,4}\.[0-9]{1,4}\.g[0-9a-f]{3}[-.]stg\.json$'

usage() { sed -n '6,10p' "$0"; exit 2; }

main() {
    local sha="" apply=0 replace=0 prune=0
    for arg in "$@"; do
        case "$arg" in
            --apply) apply=1 ;;
            --replace) replace=1 ;;
            --prune) prune=1 ;;
            -h | --help) usage ;;
            -*) echo "unknown option: $arg" >&2; exit 2 ;;
            *) [[ -z "$sha" ]] || usage; sha="$arg" ;;
        esac
    done

    cd "$(dirname "$0")"
    if ! git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
        cd "$HOME/moonlight-web/deploy/powerdns"
    fi
    local top
    top="$(git rev-parse --show-toplevel)"
    if [[ "$top" != "$HOME/moonlight-web" ]]; then
        echo "refusing: $top is not the production checkout (\$HOME/moonlight-web)" >&2
        exit 1
    fi
    if [[ ! -d "$DEST" ]]; then
        echo "refusing: $DEST does not exist (README, Official interfaces)" >&2
        exit 1
    fi

    # Objects and refs only: the checkout stays on its tag.
    echo "fetching…"
    git fetch --quiet --force --tags origin

    if ((prune)); then
        [[ -z "$sha" ]] || usage
        prune_lists "$apply"
        return
    fi
    [[ -n "$sha" ]] || usage
    publish "$sha" "$apply" "$replace"
}

publish() {
    local sha="$1" apply="$2" replace="$3"
    if [[ ! "$sha" =~ ^[0-9a-f]{40}$ ]]; then
        echo "refusing: give the full commit sha (40 lower-case hex)" >&2
        exit 1
    fi
    if ! git cat-file -e "${sha}^{commit}" 2>/dev/null; then
        echo "refusing: $sha is no commit here, even after the fetch" >&2
        exit 1
    fi
    if ! git merge-base --is-ancestor "$sha" origin/main; then
        echo "refusing: $sha is not on origin/main" >&2
        exit 1
    fi
    if [[ "$NODE_IMAGE" == *__DIGEST__* ]]; then
        echo "refusing: NODE_IMAGE is not pinned yet" >&2
        exit 1
    fi

    # The name release.yml gives that commit's staging build.
    local tag base
    tag="$(git describe --tags --abbrev=0 --match 'v[0-9]*' "$sha")"
    base="${tag#v}.g${sha:0:3}"
    echo "commit : $sha"
    echo "build  : ${base}-stg (${base}.stg on Linux)"

    if ((!apply)); then
        echo "would write: $DEST/${base}-stg.json, $DEST/${base}.stg.json"
        echo "dry run — nothing was changed. Re-run with --apply to do the above."
        return
    fi

    # Not `local`: the EXIT trap runs after this function's scope is gone.
    work="$(mktemp -d "$DEST/.build.XXXXXX")"
    trap 'rm -rf "$work"' EXIT
    chmod 0755 "$work"

    docker run --rm --pull never --network none --read-only \
        --tmpfs /tmp \
        -v "$HOME/moonlight-web:/repo:ro" \
        -v "$work:/out" \
        -e GIT_CONFIG_COUNT=1 \
        -e GIT_CONFIG_KEY_0=safe.directory \
        -e GIT_CONFIG_VALUE_0=/repo \
        -w /repo \
        "$NODE_IMAGE" \
        node scripts/interface-list.mjs staging "$base" --ref "$sha" --out /out >/dev/null

    local name
    for name in "${base}-stg.json" "${base}.stg.json"; do
        [[ "$name" =~ $NAME_RE ]] || { echo "refusing: $name is not a staging list name" >&2; exit 1; }
        [[ -s "$work/$name" ]] || { echo "refusing: $name was not built" >&2; exit 1; }
        if [[ -e "$DEST/$name" ]] && ! cmp -s "$work/$name" "$DEST/$name" && ((!replace)); then
            echo "refusing: $DEST/$name exists and differs (another commit with the same 3 hex?);" \
                 "--replace puts this one in its place" >&2
            exit 1
        fi
    done
    for name in "${base}-stg.json" "${base}.stg.json"; do
        chmod 0644 "$work/$name"
        mv -f "$work/$name" "$DEST/$name"
        echo "$(sha256sum "$DEST/$name" | cut -c1-64)  $name"
    done
}

prune_lists() {
    local apply="$1" latest
    latest="$(git describe --tags --abbrev=0 --match 'v[0-9]*' origin/main)"
    latest="${latest#v}"
    echo "latest release: $latest"

    # The lists of this folder, newest first, by name only.
    local -a names=() gone=()
    local f name kept=0
    while IFS= read -r f; do
        name="${f##*/}"
        [[ "$name" =~ $NAME_RE ]] && names+=("$name")
    done < <(find "$DEST" -maxdepth 1 -type f -printf '%T@ %p\n' | sort -rn | cut -d' ' -f2-)

    for name in "${names[@]}"; do
        local cut="${name%.g*}"
        if [[ "$(printf '%s\n%s\n' "$cut" "$latest" | sort -V | head -1)" != "$latest" ]]; then
            gone+=("$name")             # cut from a release before the latest
        elif ((kept >= 2 * KEEP)); then
            gone+=("$name")             # two files per build
        else
            kept=$((kept + 1))
        fi
    done

    if ((${#gone[@]} == 0)); then
        echo "nothing to remove"
        return
    fi
    for name in "${gone[@]}"; do
        if ((apply)); then
            rm -f -- "$DEST/$name"
            echo "removed $name"
        else
            echo "would remove $name"
        fi
    done
    ((apply)) || echo "dry run — nothing was changed. Re-run with --apply to do the above."
}

main "$@"
