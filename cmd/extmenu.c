// SPDX-License-Identifier: GPL-2.0+
/* Fill the button boot menu from the labels in extlinux.conf */
#include <blk.h>
#include <command.h>
#include <env.h>
#include <fs.h>
#include <malloc.h>
#include <mapmem.h>
#include <part.h>
#include <vsprintf.h>
#include <linux/ctype.h>
#include <linux/string.h>

#define CONF	"/extlinux/extlinux.conf"
#define MAX	16
#define ENVMAX	32
#define MAXDEV	8	/* UFS exposes each LUN as a SCSI device */

/* Return the text after keyword (any case) if the line starts with it */
static char *keyword(char *line, const char *word)
{
	int len = strlen(word);

	if (strncasecmp(line, word, len) || !isspace(line[len]))
		return NULL;

	for (line += len; isspace(*line); line++)
		;
	return line;
}

static void entry(int i, const char *val)
{
	char name[16];

	snprintf(name, sizeof(name), "bootmenu_%d", i);
	env_set(name, val);
}

/* Entries from the environment, saved before the list is first rewritten */
static char *fixed[ENVMAX];
static int nfixed = -1;

static void save_fixed(void)
{
	char name[16], *val;

	for (nfixed = 0; nfixed < ENVMAX; nfixed++) {
		snprintf(name, sizeof(name), "bootmenu_%d", nfixed);
		val = env_get(name);
		if (!val)
			break;
		fixed[nfixed] = strdup(val);
	}
}

/* Find the first partition on any device of this interface that has CONF */
static int find_conf(const char *ifname, char *devpart, int len)
{
	struct disk_partition info;
	struct blk_desc *desc;
	int dev, part;

	for (dev = 0; dev < MAXDEV; dev++) {
		desc = blk_get_dev(ifname, dev);
		if (!desc)
			continue;

		for (part = 1; part <= MAX_SEARCH_PARTITIONS; part++) {
			if (part_get_info(desc, part, &info) ||
			    fs_set_blk_dev_with_part(desc, part) ||
			    !fs_exists(CONF))
				continue;

			snprintf(devpart, len, "%x:%x", dev, part);
			return 0;
		}
	}

	return -ENOENT;
}

static int do_extmenu(struct cmd_tbl *cmdtp, int flag, int argc,
		      char *const argv[])
{
	static char buf[8192], *label[MAX], *title[MAX];
	char *p = buf, *line, *arg, *def = "", cmd[200], name[16];
	char *menu_title = NULL;
	bool top[MAX], all_top = false;
	int i, n = 0, out = 0, first = 0, pass;
	char val[256], found[16] = "";
	const char *devpart = found;
	ulong size = 0;
	void *file;

	if (argc < 2 || argc > 3)
		return CMD_RET_USAGE;

	if (argc == 3)
		devpart = argv[2];
	else if (!find_conf(argv[1], found, sizeof(found)))
		printf("Found " CONF " on %s %s\n", argv[1], found);

	if (*devpart) {
		snprintf(cmd, sizeof(cmd), "load %s %s ${scriptaddr} " CONF,
			 argv[1], devpart);
		if (!run_command(cmd, 0))
			size = min_t(ulong, env_get_hex("filesize", 0),
				     sizeof(buf) - 1);
	}

	file = map_sysmem(env_get_hex("scriptaddr", 0), size);
	memcpy(buf, file, size);
	buf[size] = '\0';
	unmap_sysmem(file);

	while ((line = strsep(&p, "\r\n"))) {
		while (isspace(*line))
			line++;

		if ((arg = keyword(line, "default"))) {
			def = arg;
		} else if ((arg = keyword(line, "label"))) {
			if (n < MAX) {
				top[n] = all_top;
				label[n] = arg;
				title[n++] = arg;
			}
		} else if ((arg = keyword(line, "menu")) &&
			   keyword(arg, "title")) {
			menu_title = keyword(arg, "title");
		} else if ((arg = keyword(line, "position"))) {
			/* before the first label it applies to all of them */
			if (n)
				top[n - 1] = !strncasecmp(arg, "top", 3);
			else
				all_top = !strncasecmp(arg, "top", 3);
		} else if (n && (arg = keyword(line, "menu")) &&
			   (arg = keyword(arg, "label"))) {
			title[n - 1] = arg;
		}
	}

	env_set("bootmenu_title", menu_title);

	if (nfixed < 0)
		save_fixed();

	/* the default label comes first among the extlinux entries */
	for (i = 0; i < n; i++)
		if (!strcmp(label[i], def))
			first = i;

	/* pass 0: top entries, pass 1: environment ones, then the rest */
	for (pass = 0; pass < 3; pass++) {
		if (pass == 1) {
			for (i = 0; i < nfixed; i++)
				entry(out++, fixed[i]);
			continue;
		}

		for (i = 0; i < n; i++) {
			int j = !i ? first : i <= first ? i - 1 : i;

			if (top[j] != !pass)
				continue;

			snprintf(val, sizeof(val),
				 "%s=setenv pxe_label_override %s; sysboot %s %s any ${scriptaddr} " CONF "; pause",
				 title[j], label[j], argv[1], devpart);
			entry(out++, val);
		}
	}

	/* the menu stops at the first gap, so drop any older entry there */
	snprintf(name, sizeof(name), "bootmenu_%d", out);
	env_set(name, NULL);

	return 0;
}

U_BOOT_CMD(extmenu, 3, 0, do_extmenu,
	   "build the boot menu from extlinux.conf",
	   "<interface> [dev:part]\n"
	   "    - without dev:part, use the first partition that has " CONF);
