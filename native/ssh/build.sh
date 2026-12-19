#!/bin/sh
# Builds the SSH service for the camera: its loop (a7ssh/), Dropbear (the server only) and OpenSSH's sftp-server,
# the last two from the submodules native/dropbear and native/openssh-portable; static ARM binaries (musl, zig cc).
# Plus devname.c, which reads the device name through Sony's own libraries: dynamic, for the camera's glibc 2.11,
# and BusyBox (submodule native/busybox) with all its applets.
set -e

usage() {
	cat <<'EOF'
usage: build.sh [--help] OUTDIR WORKDIR

Builds liba7ssh.so (the service loop, native/ssh/a7ssh/*.c and native/common/*.c), libdropbear.so (Dropbear's server),
libsftpserver.so (OpenSSH's sftp-server), liba7devname.so (native/ssh/devname.c) and libbusybox.so (BusyBox,
every applet, native/ssh/busybox.config) for the camera into OUTDIR, configuring and compiling out of tree in
WORKDIR (so the submodules stay untouched). All but liba7devname.so are static ARM executables linked against
musl by zig cc; liba7devname.so is linked against the camera's own glibc 2.11 (zig makes the stubs), as it opens
Sony's libbackup.so at run time. The lib*.so names are only so that Android installs them from the APK next to
the app. Dropbear gets its options from native/ssh/localoptions.h.

zig: $ZIG if set, else zig from PATH (Fedora: the zig package). The camera's kernel is Linux 3.0, which musl
and both programs support: no seccomp sandbox (needs 3.5), and getrandom() (3.17) falls back to /dev/urandom.

This help text was written by an LLM
EOF
}

case "$1" in -h|--help) usage; exit 0;; esac
[ $# -eq 2 ] || { usage >&2; exit 2; }

here=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$here/.." && pwd)
mkdir -p "$1" "$2"
out=$(cd "$1" && pwd)
work=$(cd "$2" && pwd)
zig=${ZIG:-zig}
command -v "$zig" >/dev/null || { echo "build.sh: no zig ($zig); install the zig package or set ZIG" >&2; exit 1; }

# zig keeps its caches under WORKDIR, not in the home directory
export ZIG_GLOBAL_CACHE_DIR="$work/zig-cache" ZIG_LOCAL_CACHE_DIR="$work/zig-cache"
# -mcpu=cortex_a5-neon: the camera's Cortex-A5, without NEON (it has none). LLVM still assumes 32 double registers
# there, but the CPU has VFPv4-D16 only, and an instruction on d16-d31 resets the whole camera (tested 2026-12-17).
# Harmless here: musleabi (and gnueabi, for devname) do floating point in software, so no VFP instructions at all.
cc="$zig cc -target arm-linux-musleabi -mcpu=cortex_a5-neon"
# -O2 for Dropbear and sftp-server: the camera has no crypto instructions or engine, so the ciphers are plain C
jobs=$(nproc 2>/dev/null || echo 2)

# ../common/onecpu.c (zig's malloc otherwise grows without end in long-running programs, see there) goes into
# every binary: a7ssh with the other common files, Dropbear, sftp-server and BusyBox as this object in their link
onecpu="$work/onecpu.o"
$cc -Os -Wall -Werror -c -o "$onecpu" "$src/common/onecpu.c"
onecpusum=$(cksum < "$src/common/onecpu.c")

# other compiler or flags (or another onecpu.c) than the last build in WORKDIR: configure and build everything afresh
flags="$cc -O2 v1 $onecpusum"
[ "$(cat "$work/flags" 2>/dev/null)" = "$flags" ] || rm -rf "$work/openssh" "$work/openssh-src" "$work/dropbear"
echo "$flags" > "$work/flags"

# OpenSSH: only sftp-server, so no OpenSSL, zlib, PAM or sandbox. Built from a copy: a git checkout can leave
# configure.ac newer than configure, which configure then refuses ("run autoreconf"); the copy's configure is
# touched instead of the submodule's.
if [ ! -f "$work/openssh/Makefile" ]; then
	rm -rf "$work/openssh-src" "$work/openssh"
	cp -R "$src/openssh-portable" "$work/openssh-src"
	rm -rf "$work/openssh-src/.git"
	touch "$work/openssh-src/configure"
fi
mkdir -p "$work/openssh"
cd "$work/openssh"
if [ ! -f Makefile ]; then
	CC="$cc" AR="$zig ar" RANLIB="$zig ranlib" CFLAGS=-O2 LDFLAGS="-static $onecpu" \
	"$work/openssh-src/configure" --host=arm-linux-musleabi --without-openssl --without-zlib \
		--with-sandbox=no --without-pam --without-selinux --disable-lastlog --disable-utmp --disable-utmpx \
		--disable-wtmp --disable-wtmpx > configure.log 2>&1 || { tail -20 configure.log >&2; exit 1; }
fi
make -j"$jobs" sftp-server > make.log 2>&1 || { tail -20 make.log >&2; exit 1; }

# Dropbear: only the server (its Makefile doesn't track localoptions.h: a changed one means a fresh build)
cmp -s "$here/localoptions.h" "$work/dropbear/localoptions.h" 2>/dev/null || rm -rf "$work/dropbear"
mkdir -p "$work/dropbear"
cd "$work/dropbear"
cp "$here/localoptions.h" localoptions.h
if [ ! -f Makefile ]; then
	CC="$cc" AR="$zig ar" RANLIB="$zig ranlib" CFLAGS="-O2 -I$work/dropbear" LDFLAGS="-static $onecpu" \
	"$src/dropbear/configure" --host=arm-linux-musleabi --disable-zlib --enable-static --disable-syslog \
		--disable-lastlog --disable-utmp --disable-utmpx --disable-wtmp --disable-wtmpx --disable-pututline \
		--disable-pututxline > configure.log 2>&1 || { tail -20 configure.log >&2; exit 1; }
fi
make -j"$jobs" PROGRAMS=dropbear > make.log 2>&1 || { tail -20 make.log >&2; exit 1; }

# BusyBox: every applet (native/ssh/busybox.config: Fedora's busybox-musl-static.config), for SSH shells and the
# loop (ntpd). Built in a copy, as OpenSSH: busybox's out-of-tree build trips over itself, and the copy gets
# Fedora's busybox-no-cbq.patch (Linux 6.x headers have no CBQ for tc) and busybox-read-signal.patch (upstream's
# 538499b65, not yet released: ^C at the prompt hung ash). A changed source, config or patch: afresh.
bbstamp=$(cat "$src/busybox/Makefile" "$here/busybox.config" "$here"/busybox-*.patch "$src/common/onecpu.c" | cksum)
[ "$(cat "$work/busybox.stamp" 2>/dev/null)" = "$bbstamp" ] || rm -rf "$work/busybox"
if [ ! -d "$work/busybox" ]; then
	cp -R "$src/busybox" "$work/busybox"
	rm -rf "$work/busybox/.git"
	for p in "$here"/busybox-*.patch; do patch -s -d "$work/busybox" -p1 < "$p"; done
	cp "$here/busybox.config" "$work/busybox/.config"
	echo "$bbstamp" > "$work/busybox.stamp"
fi
cd "$work/busybox"
make -j"$jobs" CC="$cc" HOSTCC="$zig cc" AR="$zig ar" STRIP="$(command -v llvm-strip || command -v strip)" \
	EXTRA_LDFLAGS="$onecpu" busybox > make.log 2>&1 || { tail -20 make.log >&2; exit 1; }

# the service loop
cd "$work"
$cc -Os -static -Wall -Werror -o a7ssh "$here"/a7ssh/*.c "$src"/common/*.c     # common: shared with the helper
$zig cc -target arm-linux-gnueabi.2.11 -mcpu=cortex_a5-neon -Os -Wall -Werror -o devname "$here/devname.c" -ldl

# llvm-strip (zig objcopy can't strip these yet)
strip=$(command -v llvm-strip || command -v strip)
"$strip" -o "$out/libsftpserver.so" "$work/openssh/sftp-server"
"$strip" -o "$out/libdropbear.so" "$work/dropbear/dropbear"
"$strip" -o "$out/liba7ssh.so" "$work/a7ssh"
"$strip" -o "$out/liba7devname.so" "$work/devname"
cp "$work/busybox/busybox" "$out/libbusybox.so"
ls -l "$out/liba7ssh.so" "$out/libdropbear.so" "$out/libsftpserver.so" "$out/liba7devname.so" "$out/libbusybox.so"
