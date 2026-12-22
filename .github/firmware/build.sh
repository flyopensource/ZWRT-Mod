#!/usr/bin/env bash
# build.sh <command>: the steps of .github/workflows/firmware-build.yml.
#
#   setup        free disk space and install the build dependencies
#   revision     print the version string, relative to the OpenWrt base (full clone needed)
#   base-config  expand one configuration with the packages of every device
#   base-tools   build host tools, toolchain and kernel for it
#   base-warm    compile all its packages, which fills the shared ccache
#   config       expand the configuration of one package and stop there
#   build        build one package and collect it
#
# Environment. The names are prefixed because make reads some generic ones (PROFILE, ...).
#   FW_SRC      source tree               FW_ID        package id (matrix.sh)
#   FW_OUT      output directory          FW_PROFILE   device profile
#   FW_TOOLKIT  device repository         FW_REVISION  version string (see revision)
#   FW_WINBOX   luci-theme-winbox tree, so that every job of a run uses the same commit
set -euo pipefail
umask 022
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
target=zte_zx279133
bin=bin/targets/zte/zx279133

log() { printf '\n=== %s (%s)\n' "$*" "$(date -u +%T)"; }
die() { echo "::error::$*"; exit 1; }

setup() {
	# The documentation only promises 14 GB; a build tree with its caches needs more.
	sudo rm -rf /usr/local/lib/android /usr/share/dotnet /opt/ghc /usr/local/.ghcup \
		/usr/share/swift /opt/hostedtoolcache/CodeQL &
	sudo apt-get update -q
	sudo DEBIAN_FRONTEND=noninteractive apt-get install -yq --no-install-recommends \
		ack antlr3 asciidoc autoconf automake autopoint binutils bison build-essential \
		bzip2 clang cmake cpio curl device-tree-compiler fastjar file flex g++-multilib gawk \
		gcc-multilib gettext git gperf help2man intltool lib32gcc-s1 libc6-dev-i386 \
		libelf-dev libglib2.0-dev libgmp-dev libgnutls28-dev libltdl-dev libmpc-dev \
		libmpfr-dev libncurses-dev libpython3-dev libreadline-dev libssl-dev libtool \
		libyaml-dev lld llvm ninja-build p7zip-full patch pkgconf python3 python3-dev \
		python3-docutils python3-ply python3-pyelftools python3-setuptools qemu-utils re2c \
		rsync scons squashfs-tools subversion swig texinfo unzip wget xmlto xxd xz-utils \
		zlib1g-dev zstd
	wait
	echo "$(nproc) CPUs"; free -h; df -h /
}

# getver.sh counts from the branch point with OpenWrt, which it looks up as origin/master.
# In a clone of this repository that has to be the master branch of FW_UPSTREAM.
revision() {
	cd "$FW_SRC"
	git fetch -q "$FW_UPSTREAM" +refs/heads/master:refs/remotes/origin/master
	git update-ref -d refs/remotes/origin/openwrt-25.12
	git config core.abbrev 10
	git checkout -q --detach
	bash scripts/getver.sh
}

# ---------------------------------------------------------------- recipes

# Prepares the shell for one package; afterwards "$recipe" is the function to call.
load_recipe() { # <id>
	local script build collect_fn
	read -r script build collect_fn < <(awk -v id="$1" '$1 == id { print $4, $5, $6 }' "$here/packages.tsv") || true
	# The recipes leave the runner's own additions out of PATH, too
	export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 LC_ALL=C.UTF-8
	JOBS=$(($(nproc) + 1))
	export JOBS BUILD_DIR=$FW_SRC BUILD_LOG=1 CCACHE_MAXSIZE=${CCACHE_MAXSIZE:-5G}
	[ -z "${FW_REVISION:-}" ] || echo "$FW_REVISION" > "$FW_SRC/version"
	if [ -z "$script" ]; then
		recipe=build_default collect_fn=collect_default
	else
		if [ ! -d "$FW_SRC/package/zte/zte-meshd" ] && grep -rl /etc/config/zte_mesh "$FW_TOOLKIT"/files*; then
			die "the files above configure zte-meshd, but this source uses zmesh"
		fi
		# Some of the scripts start a complete local build when they are sourced
		sed -E '/^(\[ .*\] \|\| )?zwrt_main /d' "$FW_TOOLKIT/scripts/$script" > "$FW_TOOLKIT/scripts/_ci_$script"
		export WINBOX_SRC=${FW_WINBOX:-}
		# shellcheck disable=SC1090
		. "$FW_TOOLKIT/scripts/_ci_$script"
		recipe=$build
	fi
	collect=$collect_fn
}

# Repository default configuration, plus ccache
build_default() {
	cd "$FW_SRC"
	./scripts/feeds update -a
	./scripts/feeds install -a
	printf 'CONFIG_%s=y\n' TARGET_zte "TARGET_$target" "TARGET_${target}_DEVICE_$FW_PROFILE" DEVEL CCACHE > .config
	make defconfig
	make download -j"$JOBS"
	(set +o pipefail; yes "" | make -j"$JOBS") || make -j1 V=s < /dev/null
}

collect_default() {
	mkdir -p "$FW_OUT"
	find "$FW_SRC/$bin" -maxdepth 1 -type f -name "*-$FW_PROFILE-*" -exec cp -t "$FW_OUT" {} +
}

# Runs a recipe up to and including its first "make defconfig"
configure() { # [command to run on .config first]
	(
		hook=${1:-}
		# shellcheck disable=SC2329 # called by the recipe
		make() {
			[ "$1" = defconfig ] || { command make "$@"; return; }
			[ -z "$hook" ] || "$hook"
			command make defconfig
			exit 0
		}
		"$recipe"
		die "$recipe did not run make defconfig"
	)
}

# defconfig silently replaces a device it does not know with another one
check_device() {
	grep -qx "CONFIG_TARGET_${target}_DEVICE_$FW_PROFILE=y" "$FW_SRC/.config" ||
		die "$FW_PROFILE is not a device of this source"
}

# ---------------------------------------------------------------- shared part

# G7615AV5 Full, and the packages of all other devices as modules
all_devices() {
	sed -i "/^CONFIG_TARGET_${target}_DEVICE_/d" .config
	printf 'CONFIG_TARGET_%s=y\n' MULTI_PROFILE ALL_PROFILES PER_DEVICE_ROOTFS >> .config
}

base_config() {
	load_recipe g7615av5-full
	configure all_devices
	cd "$FW_SRC"
	grep -qx CONFIG_TARGET_ALL_PROFILES=y .config || die "the configuration for all devices was not accepted"
	echo "$(grep -c "^CONFIG_TARGET_DEVICE_${target}_DEVICE_.*=y" .config) devices," \
		"$(grep -cE '^CONFIG_PACKAGE_[^ ]*=[ym]' .config) packages"
}

base_tools() {
	load_recipe g7615av5-full
	cd "$FW_SRC"
	(set +o pipefail; yes "" | make prepare -j"$JOBS") || make prepare -j1 V=s < /dev/null
}

base_warm() {
	load_recipe g7615av5-full
	cd "$FW_SRC"
	# A package that fails here is reported by the jobs that need it
	(set +o pipefail; yes "" | make package/compile -j"$JOBS" IGNORE_ERRORS="n m y")
	cat logs/package/error.txt 2>/dev/null || true
}

# ---------------------------------------------------------------- one package

config() {
	load_recipe "$FW_ID"
	configure
	check_device
	mkdir -p "$FW_OUT"
	cp "$FW_SRC/.config" "$FW_OUT/$FW_ID.config"
}

build() {
	load_recipe "$FW_ID"
	rm -rf "$FW_OUT"; mkdir -p "$FW_OUT"
	log "Building $FW_ID"
	("$recipe")
	check_device
	log "Collecting $FW_ID"
	("$collect")
	# The recipes collect into the device repository, Lite one level deeper
	if [ -n "${FW_TOOLKIT:-}" ] && [ -d "$FW_TOOLKIT/firmware" ]; then
		find "$FW_TOOLKIT/firmware" -type f -name 'zwrt-*' ! -name '*.manifest' -exec cp -t "$FW_OUT" {} +
	fi
	cd "$FW_SRC"
	compgen -G "$FW_OUT/*" > /dev/null || die "$FW_ID: the build finished without an image (kernel larger than KERNEL_SIZE?)"

	local root db manifest
	root=$(echo build_dir/target-*/root-zte)
	grep -qF "DISTRIB_REVISION='$FW_REVISION'" "$root/etc/openwrt_release" ||
		die "$FW_ID: wrong version, $(grep REVISION "$root/etc/openwrt_release")"
	manifest=$(find $bin -maxdepth 1 -name "*-$FW_PROFILE.manifest")
	if [ -n "$manifest" ]; then
		cp "$manifest" "$FW_OUT/$FW_ID.manifest"
	else # initramfs builds write none
		db=$(find "$root" -path '*/apk/db/installed' | head -n1)
		awk '/^P:/ { p = substr($0, 3) } /^V:/ { print p " - " substr($0, 3) }' "$db" | LC_ALL=C sort > "$FW_OUT/$FW_ID.manifest"
	fi
	[ -s "$FW_OUT/$FW_ID.manifest" ] || die "$FW_ID: empty manifest"
	cp .config "$FW_OUT/$FW_ID.config"
	{
		echo "Package   $FW_ID ($FW_PROFILE)"
		echo "Version   $FW_REVISION"
		echo "Kernel    $(sed -n 's/^kernel - //p' "$FW_OUT/$FW_ID.manifest")"
		echo "Source    $(git rev-parse HEAD)"
		[ -z "${FW_TOOLKIT:-}" ] || [ ! -d "$FW_TOOLKIT/.git" ] || echo "Recipe    $(git -C "$FW_TOOLKIT" rev-parse HEAD)"
		[ ! -d package/luci-theme-winbox ] || echo "WinBox    $(git -C "$FW_WINBOX" rev-parse HEAD)"
		[ ! -d /tmp/lede_luci_ovpn ] || echo "OpenVPN   coolsnowwolf/luci $(git -C /tmp/lede_luci_ovpn rev-parse HEAD)"
		for f in feeds/*/.git; do f=${f%/.git}; echo "Feed      ${f#feeds/} $(git -C "$f" rev-parse HEAD)"; done
		echo "Not tested on a device."
	} > "$FW_OUT/$FW_ID.build-info.txt"
	(cd "$FW_OUT" && sha256sum -- * > SHA256SUMS)
	ls -l "$FW_OUT"
}

case ${1:-} in
setup | revision | config | build) "$1" ;;
base-config | base-tools | base-warm) "${1/-/_}" ;;
*) sed -n '2,/^set /{/^set /d;p}' "$0"; exit 2 ;;
esac
