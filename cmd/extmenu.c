// SPDX-License-Identifier: GPL-2.0+
/* Fill the button boot menu from the labels in extlinux.conf */
#include <blk.h>
#include <blkmap.h>
#include <command.h>
#include <memalign.h>
#include <dm.h>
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
#define MAXNEST	2	/* how deep to follow a GPT inside a partition */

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

#if CONFIG_IS_ENABLED(BLKMAP)
/*
 * Does this partition itself start with a GPT? The header is at LBA 1 of the
 * image: 512 bytes in for the usual disk images, or one parent block in for
 * images built with the device's native sector size. Return the block size
 * the image should be mapped with, or 0 if there is no nested GPT.
 */
static uint nested_gpt(struct blk_desc *desc, struct disk_partition *info)
{
	ALLOC_CACHE_ALIGN_BUFFER(u8, hdr, desc->blksz);

	if (desc->blksz > 512 && blk_dread(desc, info->start, 1, hdr) == 1 &&
	    !memcmp(hdr + 512, "EFI PART", 8))
		return 512;

	if (blk_dread(desc, info->start + 1, 1, hdr) == 1 &&
	    !memcmp(hdr, "EFI PART", 8))
		return desc->blksz;

	return 0;
}
#endif

/*
 * Depth-first search for CONF on desc: try each partition's filesystem, and
 * if the partition holds another GPT, map it as a blkmap device and scan that.
 * On success ifname/devpart name the partition to load from.
 */
static int scan_desc(struct blk_desc *desc, const char *ifname, int depth,
		     const char **found_if, char *devpart, int len)
{
#if CONFIG_IS_ENABLED(BLKMAP)
	static int nr;
#endif
	struct disk_partition info;
	int part;

	for (part = 1; part <= MAX_SEARCH_PARTITIONS; part++) {
		if (part_get_info(desc, part, &info))
			continue;

		if (!fs_set_blk_dev_with_part(desc, part) && fs_exists(CONF)) {
			*found_if = ifname;
			snprintf(devpart, len, "%x:%x", desc->devnum, part);
			return 0;
		}

#if CONFIG_IS_ENABLED(BLKMAP)
		if (depth < MAXNEST) {
			uint bs = nested_gpt(desc, &info);

			if (bs) {
				struct udevice *dev;
				struct blkmap *bm;
				char label[16];
				lbaint_t blkcnt;
				int ret = -ENOENT;

				snprintf(label, sizeof(label), "extmenu%d",
					 nr++);
				if (blkmap_create(label, &dev))
					continue;

				/*
				 * Map the whole partition, using the image's
				 * block size for the blkmap blocks.
				 */
				blkcnt = info.size * (desc->blksz / bs);
				if (!blkmap_map_linear_bs(dev, 0, blkcnt,
							  desc->bdev, info.start,
							  bs)) {
					struct blk_desc *sub;

					bm = dev_get_plat(dev);
					sub = dev_get_uclass_plat(bm->blk);
					part_init(sub);
					ret = scan_desc(sub, "blkmap",
							depth + 1, found_if,
							devpart, len);
				}

				if (!ret)
					return 0;

				blkmap_destroy(dev);
			}
		}
#endif
	}

	return -ENOENT;
}

/* Find the first partition on any device of this interface that has CONF */
static int find_conf(const char *ifname, const char **found_if, char *devpart,
		     int len)
{
	struct blk_desc *desc;
	int dev;

	for (dev = 0; dev < MAXDEV; dev++) {
		desc = blk_get_dev(ifname, dev);
		if (desc && !scan_desc(desc, ifname, 0, found_if, devpart, len))
			return 0;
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
	const char *devpart = found, *ifname = argv[1];
	ulong size = 0;
	void *file;

	if (argc < 2 || argc > 3)
		return CMD_RET_USAGE;

	if (argc == 3)
		devpart = argv[2];
	else if (!find_conf(argv[1], &ifname, found, sizeof(found)))
		printf("Found " CONF " on %s %s\n", ifname, found);

	if (*devpart) {
		snprintf(cmd, sizeof(cmd), "load %s %s ${scriptaddr} " CONF,
			 ifname, devpart);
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
				 title[j], label[j], ifname, devpart);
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
