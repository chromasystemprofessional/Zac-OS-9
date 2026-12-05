/*
 * The menu bar's activity gauges (shell/menubar/gauges.c): busy time per
 * core from /proc/stat, and bytes in and out a second from /proc/net/dev
 * (loopback left out), each between two readings; and the menus they add
 * only when turned on in desktop.conf.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "menubar.h"

/* The menu calls gauges.c makes, recorded. */
void sibling_program(const char *program, char *out, size_t size) {
	snprintf(out, size, "%s", program);
}

static struct mb_menu fake[8];
static int items_added;
struct mb_menu *menus_new_menu(struct mb_menu *menus, int *n, const char *title) {
	struct mb_menu *m = &menus[(*n)++];
	memset(m, 0, sizeof(*m));
	m->title = title ? strdup(title) : NULL;
	return m;
}
struct mb_item *menus_add_item(struct mb_menu *m, const char *label, char key, bool enabled,
		enum action action, const char *arg) {
	(void)key;
	(void)enabled;
	(void)action;
	(void)arg;
	struct mb_item *it = &m->items[m->n++];
	memset(it, 0, sizeof(*it));
	it->label = label ? strdup(label) : NULL;
	items_added++;
	return it;
}

static int fails;
static void check(bool ok, const char *what) {
	printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

static void write_file(const char *path, const char *text) {
	FILE *f = fopen(path, "w");
	fputs(text, f);
	fclose(f);
}

int main(void) {
	char dir[] = "/tmp/zacos9-gauges-XXXXXX";
	if (!mkdtemp(dir)) {
		return 1;
	}
	char stat[256], net[256], conf[512], conf_dir[256];
	snprintf(stat, sizeof(stat), "%s/stat", dir);
	snprintf(net, sizeof(net), "%s/dev", dir);
	snprintf(conf_dir, sizeof(conf_dir), "%s/zacos9", dir);
	mkdir(conf_dir, 0755);
	snprintf(conf, sizeof(conf), "%s/desktop.conf", conf_dir);
	setenv("ZACOS9_PROC_STAT", stat, 1);
	setenv("ZACOS9_PROC_NET_DEV", net, 1);
	setenv("XDG_CONFIG_HOME", dir, 1);

	int n = 0;
	write_file(conf, "accent=lavender\n");
	gauges_reread_settings();
	check(!gauges_wanted() && gauges_add(fake, &n) == 0 && n == 0, "off by default: nothing on the bar");

	write_file(conf, "menubar-cpu=on\nmenubar-network=on\n");
	gauges_reread_settings();
	check(gauges_wanted() && gauges_cpu_shown() && gauges_network_shown(), "turned on in desktop.conf");

	write_file(stat, "cpu  400 0 100 1500 0 0 0 0\n"
		"cpu0 100 0 50 850 0 0 0 0\n"
		"cpu1 300 0 50 650 0 0 0 0\n");
	write_file(net, "Inter-|   Receive    |  Transmit\n face |bytes packets\n"
		"    lo: 9000 1 0 0 0 0 0 0 9000 1 0 0 0 0 0 0\n"
		"  eth0: 1000 1 0 0 0 0 0 0 500 1 0 0 0 0 0 0\n"
		" wlan0: 2000 1 0 0 0 0 0 0 0 1 0 0 0 0 0 0\n");
	gauges_tick(1.0);
	check(gauges_cores() == 2, "a core per cpuN line");

	/* A second later: core 0 busy 50 of 100, core 1 busy 100 of 100. */
	write_file(stat, "cpu  550 0 100 1550 0 0 0 0\n"
		"cpu0 150 0 50 900 0 0 0 0\n"
		"cpu1 400 0 50 650 0 0 0 0\n");
	write_file(net, "Inter-|   Receive    |  Transmit\n face |bytes packets\n"
		"    lo: 99000 1 0 0 0 0 0 0 99000 1 0 0 0 0 0 0\n"
		"  eth0: 3000 1 0 0 0 0 0 0 1500 1 0 0 0 0 0 0\n"
		" wlan0: 2000 1 0 0 0 0 0 0 1000 1 0 0 0 0 0 0\n");
	gauges_tick(2.0);
	check(gauges_core_load(0) > 0.49 && gauges_core_load(0) < 0.51, "a core half busy");
	check(gauges_core_load(1) > 0.99, "a core fully busy");
	double in = 0, out = 0;
	gauges_network_rates(&in, &out);
	check(in > 999 && in < 1001 && out > 999 && out < 1001, "bytes a second, loopback left out");

	check(gauges_changed() && !gauges_changed(), "a change once, then none until the next");
	n = 0;
	check(gauges_add(fake, &n) == 2 && n == 2, "both gauges on the bar");
	check(fake[0].icon != NULL && fake[0].title == NULL, "the CPU gauge is an icon");
	check(fake[0].icon_w == 2 * 6 - 1, "two cores: two bars 5 wide, a pixel apart");
	check(gauges_cpu_color(0.5) == gauges_cpu_color(0.1) && gauges_cpu_color(0.51) != gauges_cpu_color(0.5) &&
		gauges_cpu_color(0.8) == gauges_cpu_color(0.6) && gauges_cpu_color(0.81) != gauges_cpu_color(0.8),
		"blue to 50%, yellow to 80%, red above");
	int columns, bar;
	check(gauges_cpu_width(4, &columns, &bar) == 23 && bar == 5, "4 cores: 5-pixel bars");
	check(gauges_cpu_width(8, &columns, &bar) == 31 && bar == 3, "8 cores: 3-pixel bars");
	check(gauges_cpu_width(16, &columns, &bar) == 47 && bar == 2, "16 cores: 2-pixel bars");
	check(gauges_cpu_width(64, &columns, &bar) == 95 && columns == 32,
		"64 cores: 32 bars, two cores to a bar");
	check(fake[1].title && strstr(fake[1].title, "1.0K"), "the network gauge's figures");
	check(fake[0].n >= 4 && fake[1].n >= 4, "each has a menu of figures");

	write_file(conf, "menubar-network=on\n");
	gauges_reread_settings();
	n = 0;
	check(gauges_add(fake, &n) == 1 && fake[0].title != NULL, "one turned off: the other alone");

	unlink(stat);
	unlink(net);
	unlink(conf);
	rmdir(conf_dir);
	rmdir(dir);
	return fails ? 1 : 0;
}
