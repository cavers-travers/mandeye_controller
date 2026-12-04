#!/bin/bash
set -euo pipefail

cd "$RUNNER_TEMP/packages"
digest=$(sha256sum "$PACKAGE" | cut -d' ' -f1)
test "$digest" = "${ARTIFACT_DIGEST#sha256:}"
{
  printf '[Download the .deb](%s) (sign in to GitHub).\n\n' "$PACKAGE_URL"
  printf 'File: `%s`\n\nSHA-256: `%s`\n\nBuilt revision: `%s`\n\n' "$PACKAGE" "$digest" "$GITHUB_SHA"
  printf '[Installation and first scan](%s/%s/blob/%s/README.md)\n' "$GITHUB_SERVER_URL" "$GITHUB_REPOSITORY" "$GITHUB_SHA"
} >> "$GITHUB_STEP_SUMMARY"
