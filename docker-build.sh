#!/usr/bin/env bash
set -euo pipefail
tag="${1:-mtjs:latest}"
cd "$(dirname "$0")"
exec docker build --tag "$tag" .
