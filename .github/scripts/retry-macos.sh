#!/usr/bin/env bash
# Runs CI's macOS jobs again where GitHub had no Mac for them. Such a job
# waits 15 minutes, then ends as cancelled, never having run ("not acquired by
# Runner of type hosted"). Only for the newest CI run of main and of each open
# pull request, and at most MAX_ATTEMPTS runs in all; a job that ran and
# failed, or that somebody cancelled, is left alone.
#
# Needs gh, with GH_REPO and GH_TOKEN (or a login). DRY_RUN=1 only says what it would do.
set -euo pipefail

: "${GH_REPO:?owner/name}"
max=${MAX_ATTEMPTS:-6}
api=repos/$GH_REPO

{ echo "main $(gh api "$api/commits/main" --jq .sha)"
  gh api --paginate "$api/pulls?state=open&per_page=100" --jq '.[] | "#\(.number) \(.head.sha)"'
} | while read -r what sha; do
  run=$(gh api "$api/actions/workflows/ci.yml/runs?head_sha=$sha&per_page=1" \
        --jq '.workflow_runs[] | "\(.id) \(.status) \(.run_attempt)"')
  [ -n "$run" ] || { echo "$what: no CI run"; continue; }
  read -r id status attempt <<< "$run"
  if [ "$status" != completed ]; then echo "$what: run $id is $status"; continue; fi

  # In the order they were created: the dependencies' job, if it is one of
  # them, comes first, and running it again also runs those that need it.
  found=
  for job in $(gh api "$api/actions/runs/$id/jobs?filter=latest&per_page=100" --jq '
      .jobs | sort_by(.id)[]
      | select(.conclusion == "cancelled" and .runner_id == 0 and any(.labels[]; startswith("macos"))) | .id'); do
    why=$(gh api "$api/check-runs/$job/annotations" --jq '.[].message')
    if [[ $why == *"not acquired by Runner"* ]]; then
      found=$job
      break
    fi
  done
  if [ -z "$found" ]; then echo "$what: run $id no job without a Mac"; continue; fi
  if [ "$attempt" -ge "$max" ]; then echo "$what: run $id had $attempt attempts, no more"; continue; fi
  echo "$what: run $id, attempt $attempt: running job $found again"
  [ -n "${DRY_RUN:-}" ] || gh api -X POST "$api/actions/jobs/$found/rerun" > /dev/null ||
    echo "::warning::could not run job $found again"
done
