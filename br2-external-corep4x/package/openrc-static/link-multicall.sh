#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Link the OpenRC tools into one static binary that dispatches on argv[0].
# usage: link-multicall.sh BUILD_DIR OUTPUT "CC CFLAGS" LD OBJCOPY LDFLAGS
#
# Every tool defines the same globals (main, applet, usagestring, ...). Each
# one is pre-linked with "ld -r" and only its renamed main() stays global.
set -eu
build=$1 out=$2 cc=$3 ld=$4 objcopy=$5 ldflags=$6

# source directory : meson target, for tools whose main() handles many names
tools="openrc:openrc openrc-run:openrc-run start-stop-daemon:start-stop-daemon
rc-service:rc-service rc-update:rc-update rc-status:rc-status checkpath:checkpath
fstabinfo:fstabinfo is_newer_than:is_newer_than is_older_than:is_older_than
kill_all:kill_all mountinfo:mountinfo rc-depend:rc-depend shell_var:shell_var
rc-abort:rc-abort value:service_get_value service:service_started mark_service:mark_service_started einfo:einfo"

tmp="${out}.d"
rm -rf "${tmp}"
mkdir -p "${tmp}"
decls="" table="" objs=""
for t in ${tools}; do
	dir=${t%%:*} target=${t#*:}
	sym="$(echo "${dir}" | tr - _)_main"
	# Not a glob: Meson names the shared sources ".._shared_misc.c.o".
	parts="$(find "${build}/src/${dir}/${target}.p" -name '*.o' | sort)"
	# shellcheck disable=SC2086
	${ld} -r -o "${tmp}/${dir}.o" ${parts}
	${objcopy} --redefine-sym "main=${sym}" "${tmp}/${dir}.o"
	${objcopy} --keep-global-symbol="${sym}" "${tmp}/${dir}.o"
	decls="${decls}int ${sym}(int, char **);
"
	objs="${objs} ${tmp}/${dir}.o"
	case "${dir}" in
	einfo|mark_service|value|service) ;;
	*) table="${table}	if (!strcmp(name, \"${dir}\")) return ${sym}(argc, argv);
" ;;
	esac
done

cat > "${tmp}/multicall.c" <<EOF
#include <string.h>
${decls}
int main(int argc, char **argv)
{
	const char *slash = strrchr(argv[0], '/');
	const char *name = slash ? slash + 1 : argv[0];

${table}	if (!strncmp(name, "mark_service_", 13)) return mark_service_main(argc, argv);
	if (strstr(name, "_value") || strstr(name, "_options"))
		return value_main(argc, argv);
	if (!strncmp(name, "service_", 8)) return service_main(argc, argv);
	/* einfo, ebegin, veend, ...: rejects names it does not know */
	return einfo_main(argc, argv);
}
EOF
# shellcheck disable=SC2086 # flags and object lists are word lists
${cc} ${ldflags} -Wl,--gc-sections -o "${out}" "${tmp}/multicall.c" ${objs} \
	"${build}/src/librc/librc.a" "${build}/src/libeinfo/libeinfo.a" -lcap
