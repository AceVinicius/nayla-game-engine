#!/usr/bin/env bash
# THROWAWAY (issue #167). Downloads a package and accepts it only with the
# pinned digest; nothing is extracted or run before that.
# usage: fetch.sh <url> <file> <sha256>
set -euo pipefail

url="$1" file="$2" expected="$3"
start=$SECONDS
curl -fsSL --retry 3 -o "$file" "$url"
# From stdin: given a path with backslashes, sha256sum puts a "\" before the hash.
actual="$(sha256sum <"$file" | cut -d' ' -f1)"
echo "fetch: $url"
echo "fetch: $(wc -c <"$file") bytes in $((SECONDS - start)) s"
echo "fetch: sha256 expected $expected"
echo "fetch: sha256 actual   $actual"
if [ "$actual" != "$expected" ]; then
  rm -f "$file"
  echo "fetch: FAIL: wrong SHA-256, stopping" >&2
  exit 1
fi
echo "fetch: digest OK"
