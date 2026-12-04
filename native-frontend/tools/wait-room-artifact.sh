#!/usr/bin/env bash
set -euo pipefail

# The upload can be downloaded as soon as the run lists it, while both jobs run.
for ((attempt=0; attempt<120; ++attempt)); do
  count=$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID/artifacts?name=$1" --jq '.artifacts | length') || count=0
  if [[ "$count" == 1 ]]; then exit 0; fi
  sleep 2
done
printf 'Timed out waiting for %s\n' "$1" >&2
exit 1
