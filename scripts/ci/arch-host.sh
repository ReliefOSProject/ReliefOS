#!/usr/bin/env bash
# Run the public build entry on each supported CI host userspace.
set -euo pipefail
host=${1:?CI host required}
output=${2:?build output required}
launcher=()
case "$host" in
  ubuntu-24.04) ;;
  debian-13)
    # Both containers must see the same absolute host paths. Build products
    # use the local engine, while Make and the entry script run under Debian.
    docker build --tag reliefos-ci-debian - <<'DOCKERFILE'
FROM docker.io/library/debian@sha256:8aa5a7bf5a1955bddbe7d74fcdd0b91ab30e74362a8b73af672b0481b35b44a0
RUN apt-get update && apt-get install -y --no-install-recommends docker-cli git make \
    && rm -rf /var/lib/apt/lists/*
DOCKERFILE
    launcher=(docker run --rm -i --pull=never --user "$(id -u):$(id -g)"
      --group-add "$(stat -c %g /var/run/docker.sock)" --env HOME=/tmp --env ARCH_BASE_REGISTRY --env ARCH_JOBS
      --mount 'type=bind,src=/var/run/docker.sock,dst=/var/run/docker.sock'
      --mount "type=bind,src=$PWD,dst=$PWD" --workdir "$PWD" reliefos-ci-debian)
    ;;
  *) printf 'unsupported CI host: %s\n' "$host" >&2; exit 2 ;;
esac
"${launcher[@]}" bash -eu -s -- "$output" <<'BUILD'
for goal in doctor fetch build; do
    make O="$1" "$goal"
done
BUILD
