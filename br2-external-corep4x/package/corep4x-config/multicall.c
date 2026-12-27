// SPDX-License-Identifier: GPL-2.0-only
/*
 * Multicall entry point for CoreP4X flash space efficiency:
 *   config-tui         -> immediately drops setuid privileges, runs TUI
 *   corep4x-sleepd     -> requires real uid 0, runs 2-stage sleep monitor
 *   corep4x-cfg-helper -> runs strictly validated privileged helper
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int config_tui_main(int argc, char **argv);
int cfg_helper_main(int argc, char **argv);
int sleepd_main(int argc, char **argv);

int main(int argc, char **argv)
{
	const char *base = strrchr(argv[0], '/');

	base = base ? base + 1 : argv[0];
	if (!strcmp(base, "corep4x-cfg-helper"))
		return cfg_helper_main(argc, argv);

	if (!strcmp(base, "corep4x-sleepd")) {
		if (getuid() != 0) {
			fprintf(stderr, "corep4x-sleepd: must be run as root\n");
			return 1;
		}
		return sleepd_main(argc, argv);
	}

	/* config-tui: drop setuid/setgid privileges immediately */
	if (setgid(getgid()) != 0 || setuid(getuid()) != 0)
		return 1;
	return config_tui_main(argc, argv);
}
