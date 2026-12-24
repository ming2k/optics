#!/usr/bin/env bash
# Verify the latest attempt of a specific workflow run against the release commit.
set -euo pipefail
if [[ $# != 1 || ! "$1" =~ ^[0-9]+$ ]]; then
    echo "Usage: $0 RUN_ID" >&2
    exit 2
fi
sha=$(git rev-parse HEAD)
run="repos/ming2k/optics/actions/runs/$1"
attempt=$(gh api "$run" --jq \
    "select(.path == \".github/workflows/ci-cross.yml\" and .event == \"workflow_dispatch\" and
            .head_sha == \"$sha\" and .conclusion == \"success\") | .run_attempt")
if [[ -z "$attempt" ]]; then
    echo "No successful ci-cross dispatch for $sha in run $1" >&2
    exit 1
fi
passed=$(gh api "$run/attempts/$attempt/jobs" --jq \
    '[.jobs[] | select(.name == "Metal 4 release qualification" and .conclusion == "success")] | length')
if [[ "$passed" != 1 ]]; then
    echo "Missing successful Metal 4 release qualification for $sha" >&2
    exit 1
fi
echo "Metal 4 release qualification passed for $sha (run $1, attempt $attempt)"
