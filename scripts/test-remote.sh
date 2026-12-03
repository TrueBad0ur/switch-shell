#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
: "${BUILD_HOST:?Set BUILD_HOST to your SSH build host}"
ssh_args=()
if [[ -n "${SSH_IDENTITY:-}" ]]; then ssh_args+=(-i "$SSH_IDENTITY"); fi
printf -v rsync_ssh '%q ' ssh "${ssh_args[@]}"
ssh "${ssh_args[@]}" "$BUILD_HOST" 'mkdir -p /tmp/switch-shell-build'
rsync -az --exclude '/build*' --exclude '/dist' --exclude '.git' --exclude '.codex-attachments' \
  --exclude '.env*' --exclude '/switch-shell' --exclude '/keys' \
  -e "$rsync_ssh" ./ "$BUILD_HOST:/tmp/switch-shell-build/"
ssh "${ssh_args[@]}" "$BUILD_HOST" 'cd /tmp/switch-shell-build && docker build -t switch-shell-sdk:local . && bash scripts/test-server.sh'
