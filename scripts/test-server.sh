#!/usr/bin/env bash
set -euo pipefail
image=switch-shell-sdk:local
container=switch-shell-tests-r30
# The container filesystem caches test dependencies; host packages and ports are untouched.
if ! docker container inspect "$container" >/dev/null 2>&1; then
  docker create --name "$container" --memory=1g --memory-swap=2g --cpus=2 \
    -v /tmp/switch-shell-build:/work -w /work "$image" sleep infinity >/dev/null
fi
docker start "$container" >/dev/null
trap 'docker stop -t 2 "$container" >/dev/null' EXIT
docker exec "$container" bash -c '
  if test -f /usr/include/mbedtls/sha256.h && test -x /usr/sbin/sshd && command -v python3 >/dev/null; then
    exit 0
  fi
  apt-get update -qq
  apt-get install -y --no-install-recommends libmbedtls-dev openssh-server python3
'
docker exec "$container" bash scripts/test-container.sh
