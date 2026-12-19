# SPDX-License-Identifier: GPL-2.0-only
#
# Read-only look at the U-Boot env through fw_printenv, which opens the env
# O_RDONLY, so a read-only "u-boot-env" partition is fine. Nothing here
# writes the env. Only single variables are read: the env also holds
# per-unit data, which must not end up in logs.

# Heroicus' two-try rescue env: zwrt_perm set and bootcmd "run zwrt_arm1",
# "run zwrt_arm2", "run zwrt_rescue" (zwrt_try* in older builds). U-Boot
# steps down that chain on every boot and only a running firmware that
# re-arms bootcmd after a good boot keeps it on zwrt_arm1.
#
# Returns 0 and sets ZTE_UBOOT_ENV_DESC when the env is such an env, 1 when
# it is not and 2 when the env cannot be read (no fw_printenv, no
# /etc/fw_env.config, unreadable partition).
zte_uboot_env_heroicus_rescue() {
	local bc="" perm="" perm_set=0

	ZTE_UBOOT_ENV_DESC=""
	command -v fw_printenv >/dev/null 2>&1 || return 2
	fw_printenv >/dev/null 2>&1 || return 2

	bc="$(fw_printenv -n bootcmd 2>/dev/null)"
	if fw_printenv -n zwrt_perm >/dev/null 2>&1; then
		perm_set=1
		perm="$(fw_printenv -n zwrt_perm 2>/dev/null)"
	fi

	case "$bc" in
	*zwrt_arm*|*zwrt_try*|*zwrt_rescue*) ;;
	*) [ "$perm_set" = 1 ] || return 1 ;;
	esac

	if [ "$perm_set" = 1 ]; then
		ZTE_UBOOT_ENV_DESC="zwrt_perm=$perm, bootcmd=\"$bc\""
	else
		ZTE_UBOOT_ENV_DESC="bootcmd=\"$bc\""
	fi
	return 0
}
