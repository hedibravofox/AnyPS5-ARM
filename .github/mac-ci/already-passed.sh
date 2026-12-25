#!/usr/bin/env bash
set -uo pipefail
workflow=$1
export JOB=$2
shift 2
SINCE=$(date -u -d '7 days ago' +%Y-%m-%dT%H:%M:%SZ) || exit 0
export SINCE
for event in "$@"; do
  runs=$(gh api "repos/$GITHUB_REPOSITORY/actions/workflows/$workflow/runs?head_sha=$GITHUB_SHA&event=$event&status=success&per_page=20" --jq '.workflow_runs[].id') ||
    { echo "::warning::The earlier runs could not be read, so this run tests the commit" >&2; exit 0; }
  for run in $runs; do
    passed=$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/$run/jobs" --jq '.jobs[] | select(.name == env.JOB and .conclusion == "success" and .completed_at > env.SINCE) | .html_url') ||
      { echo "::warning::The jobs of run $run could not be read, so this run tests the commit" >&2; exit 0; }
    if [ -n "$passed" ]; then
      echo "Skipped: $GITHUB_SHA passed the same tests in $passed" >> "$GITHUB_STEP_SUMMARY"
      echo passed=true
      exit 0
    fi
  done
done
