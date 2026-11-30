#!/bin/bash
# Install the driver through DKMS so it is rebuilt for every new kernel.
set -e
cd "$(dirname "$0")"
V=1.0
[ "$(id -u)" -eq 0 ] || exec sudo "$0" "$@"
KERNEL="$(uname -r)"
apt-get install -y dkms "linux-headers-$KERNEL"
if [ ! -e "/lib/modules/$KERNEL/build/Makefile" ]; then
    echo "Kernel headers for $KERNEL are not available at /lib/modules/$KERNEL/build." >&2
    echo "Install linux-headers-$KERNEL, then run this script again." >&2
    exit 1
fi
dkms remove snd-maya44ex/$V --all 2>/dev/null || true
rm -rf /usr/src/snd-maya44ex-$V
mkdir /usr/src/snd-maya44ex-$V
cp dkms.conf Makefile snd-maya44ex.c /usr/src/snd-maya44ex-$V/
dkms install snd-maya44ex/$V -k "$KERNEL"

catch() {
    {
        IFS=$'\n' read -r -d '' "${1}";
        IFS=$'\n' read -r -d '' "${2}";
        (IFS=$'\n' read -r -d '' _ERRNO_; return ${_ERRNO_});
    } < <((printf '\0%s\0%d\0' "$(((({ shift 2; "${@}"; echo "${?}" 1>&3-; } | tr -d '\0' 1>&4-) 4>&2- 2>&1- | tr -d '\0' 1>&4-) 3>&1- | exit "$(cat)") 4>&1-)" "${?}" 1>&2) 2>&1)
}

if ! catch "STDOUT" "STDERR" rmmod snd_maya44ex; then
    echo "Warning: rmmod snd_maya44ex failed; continuing." >&2
    echo
    echo "STDERR: $STDERR" >&2
fi
modprobe snd_maya44ex
dkms status
