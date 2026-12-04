#!/bin/bash
# Run on a native ARM64 Docker host. The packages are installed by a real
# Bookworm system manager in disposable containers with no network or host mounts.
set -euo pipefail
new=$(realpath "$1")
old=$(realpath "$2")
root=$(cd "$(dirname "$0")/../.." && pwd)
context=$(mktemp -d)
image="mandeye-bookworm-migration-$$"
container=""
cleanup() {
    if [ -n "$container" ]; then docker rm -f "$container" >/dev/null || true; fi
    docker image rm "$image" >/dev/null || true
    rm -rf "$context"
}
trap cleanup EXIT
cp "$new" "$context/new.deb"
cp "$old" "$context/legacy.deb"
cp "$root/.github/ci/bookworm-camera-archive.sh" "$context/"
cp "$root/tests/package/migration.sh" "$context/"
docker build -t "$image" -f - "$context" <<'DOCKER'
FROM debian:bookworm
ENV container=docker DEBIAN_FRONTEND=noninteractive
COPY . /test/
RUN bash /test/bookworm-camera-archive.sh && \
    apt-get install -y --no-install-recommends systemd-sysv sudo && \
    apt-get satisfy -y --no-install-recommends \
      "$(dpkg-deb -f /test/legacy.deb Depends)" "$(dpkg-deb -f /test/new.deb Depends)"
STOPSIGNAL SIGRTMIN+3
CMD ["/sbin/init"]
DOCKER
for scenario in fresh disabled enabled custom-masked; do
    container=$(docker run -d --privileged --network none --cgroupns=private \
        --tmpfs /run --tmpfs /run/lock "$image")
    ready=false
    for attempt in {1..45}; do
        if docker exec "$container" systemctl is-active --quiet multi-user.target; then
            ready=true
            break
        fi
        sleep 1
    done
    if ! "$ready"; then
        docker logs "$container"
        exit 1
    fi
    docker exec "$container" bash /test/migration.sh "$scenario"
    docker rm -f "$container" >/dev/null
    container=""
done
