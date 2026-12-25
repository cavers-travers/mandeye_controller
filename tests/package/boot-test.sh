#!/bin/bash
# Boot Bookworm on independent virtio disks so storage checks can use the real
# kernel mount table, block ancestry, service credentials and enablement state.
set -euo pipefail
new=$(realpath "$1")
old=$(realpath "$2")
root=$(cd "$(dirname "$0")/../.." && pwd)
revision=${GITHUB_SHA:-$(git -C "$root" rev-parse HEAD)}
context=$(mktemp -d)
image="mandeye-bookworm-migration-$$"
cleanup() {
    docker image rm "$image" >/dev/null 2>&1 || true
    rm -rf "$context"
}
trap cleanup EXIT
cp "$new" "$context/new.deb"
cp "$old" "$context/legacy.deb"
cp "$root/.github/ci/bookworm-camera-archive.sh" "$context/"
cp "$root/tests/package/migration.sh" "$context/"
docker build -t "$image" -f - "$context" <<'DOCKER'
# syntax=docker/dockerfile:1
FROM debian:bookworm AS guest
ENV DEBIAN_FRONTEND=noninteractive
COPY bookworm-camera-archive.sh /test/
RUN bash /test/bookworm-camera-archive.sh && \
    apt-get install -y --no-install-recommends systemd-sysv sudo initramfs-tools linux-image-arm64 e2fsprogs
COPY new.deb legacy.deb /test/
RUN apt-get satisfy -y --no-install-recommends \
      "$(dpkg-deb -f /test/legacy.deb Depends)" "$(dpkg-deb -f /test/new.deb Depends)"
COPY migration.sh /test/
RUN <<'SETUP'
printf '%s\n' virtio_mmio virtio_pci virtio_blk ext4 >>/etc/initramfs-tools/modules
update-initramfs -u
cat >/etc/systemd/system/mandeye-ci.service <<'UNIT'
[Unit]
Description=Test the installed scanner package
Wants=dbus.service
After=dbus.service
[Service]
ExecStart=/bin/bash /test/run-migration
StandardOutput=journal+console
StandardError=journal+console
UNIT
cat >/test/run-migration <<'RUN'
set -eu
trap 'systemctl poweroff --no-block' EXIT
for arg in $(cat /proc/cmdline); do
    case "$arg" in mandeye.scenario=*) scenario=${arg#*=} ;; mandeye.revision=*) export GITHUB_SHA=${arg#*=} ;; esac
done
if bash /test/migration.sh "$scenario"; then
    echo "MANDEYE_MIGRATION_OK=$scenario" >/dev/console
else
    journalctl -b --no-pager -n 100 >/dev/console
    exit 1
fi
RUN
SETUP

FROM debian:bookworm
RUN apt-get update -qq && apt-get install -y --no-install-recommends qemu-system-arm e2fsprogs fdisk
RUN --mount=from=guest,target=/guest,ro <<'IMAGES'
set -eu
mkdir /test
cd /test
cp /guest/boot/vmlinuz-* kernel
cp /guest/boot/initrd.img-* initrd
# /dev/vda1 holds Bookworm. /dev/vda2 is a writable partition on the same
# disk. /dev/vdb and /dev/vdc model interchangeable recording media.
root_mib=3072
second_mib=32
second_start=$((1 + root_mib))
truncate -s "$((second_start + second_mib))M" system.img
printf 'label: dos\nstart=2048,size=%d,type=83\nstart=%d,size=%d,type=83\n' \
    "$((root_mib * 2048))" "$((second_start * 2048))" "$((second_mib * 2048))" | sfdisk system.img
mkfs.ext4 -q -F -b 4096 -E offset=1048576 -d /guest system.img "$((root_mib * 256))"
mkfs.ext4 -q -F -b 4096 -E offset="$((second_start * 1048576))" system.img "$((second_mib * 256))"
# Above the controller's 100 MB free space reserve, below which a drive counts as full.
for name in recorder replacement; do
    truncate -s 256M "$name.img"
    mkfs.ext4 -q -F "$name.img"
done
IMAGES
WORKDIR /test
DOCKER
for scenario in fresh disabled enabled custom-masked; do
    # Each boot gets pristine copy-on-write disks, including after a failed test.
    docker run --rm --network none "$image" timeout 12m qemu-system-aarch64 \
        -machine virt -cpu max -smp 2 -m 1024 -nographic -no-reboot -nic none \
        -kernel kernel -initrd initrd -snapshot \
        -drive file=system.img,format=raw,if=virtio \
        -drive file=recorder.img,format=raw,if=virtio \
        -drive file=replacement.img,format=raw,if=virtio \
        -append "console=ttyAMA0 root=/dev/vda1 rw rootwait panic=5 systemd.unit=mandeye-ci.service mandeye.scenario=$scenario mandeye.revision=$revision" \
        | tee "$context/guest.log"
    grep -F "MANDEYE_MIGRATION_OK=$scenario" "$context/guest.log"
done
