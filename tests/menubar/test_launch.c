#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <glib.h>

#include "icons.h"
#include "menubar.h"
#include <sys/stat.h>

static uint32_t launched_pid;
uint32_t launch_feedback_begin(void) {
	return 1;
}

void launch_feedback_update(uint32_t cookie, uint32_t pid) {
	assert(cookie == 1 && pid > 1);
	launched_pid = pid;
}

void launch_feedback_cancel(uint32_t cookie) {
	assert(!"Unexpected launch failure");
}

static struct mb_item *item_named(struct mb_menu *menu, const char *label) {
	for (int i = 0; i < menu->n; i++) {
		if (menu->items[i].label && strcmp(menu->items[i].label, label) == 0) {
			return &menu->items[i];
		}
	}
	return NULL;
}

static int contains_item(struct mb_menu *menu, const char *label) {
	for (int i = 0; i < menu->n; i++) {
		if (menu->items[i].label && strcmp(menu->items[i].label, label) == 0)
			return 1;
		if (menu->items[i].submenu && contains_item(menu->items[i].submenu, label))
			return 1;
	}
	return 0;
}

/* The Zac menu's recent items live in recent.c, not tested here. */
void recent_fill_menu(struct mb_menu *menu) {
	(void)menu;
}

int main(int argc, char **argv) {
	if (argc == 3 && strcmp(argv[1], "--child") == 0) {
		FILE *file = fopen(argv[2], "w");
		assert(file);
		fprintf(file, "%u %u\n", (unsigned)getpid(), (unsigned)getsid(0));
		fclose(file);
		return 0;
	}
	char config[] = "/tmp/zacos9-menu-items-XXXXXX";
	assert(mkdtemp(config));
	assert(setenv("XDG_CONFIG_HOME", config, 1) == 0);
	/* The desk accessories' desktop files, as a package installs them:
	 * Calculator and Plotter only. */
	char data[640], userdata[680], apps[700], user_apps[760];
	char calc_desktop[800], plot_desktop[800], theme_desktop[800], blood_desktop[800];
	snprintf(data, sizeof(data), "%s/system-data", config);
	snprintf(userdata, sizeof(userdata), "%s/user-data", config);
	snprintf(apps, sizeof(apps), "%s/applications", data);
	snprintf(user_apps, sizeof(user_apps), "%s/applications", userdata);
	assert(g_mkdir_with_parents(apps, 0700) == 0);
	assert(g_mkdir_with_parents(user_apps, 0700) == 0);
	snprintf(calc_desktop, sizeof(calc_desktop), "%s/zacos9-calculator.desktop", apps);
	snprintf(plot_desktop, sizeof(plot_desktop), "%s/zacos9-plotter.desktop", apps);
	snprintf(theme_desktop, sizeof(theme_desktop), "%s/zacos9-themeinstaller.desktop", apps);
	snprintf(blood_desktop, sizeof(blood_desktop), "%s/zacos9-bloodhound.desktop", apps);
	assert(g_file_set_contents(calc_desktop, "[Desktop Entry]\nName=Calculator\nExec=zacos9-calculator\n", -1, NULL));
	assert(g_file_set_contents(plot_desktop, "[Desktop Entry]\nName=Plotter\nExec=zacos9-plotter\n", -1, NULL));
	assert(g_file_set_contents(theme_desktop, "[Desktop Entry]\nName=Theme Installer\nExec=zacos9-themeinstaller\nNoDisplay=true\n", -1, NULL));
	assert(g_file_set_contents(blood_desktop, "[Desktop Entry]\nName=Bloodhound (Search)\nExec=zacos9-bloodhound\n", -1, NULL));
	assert(setenv("XDG_DATA_DIRS", data, 1) == 0);
	assert(setenv("XDG_DATA_HOME", userdata, 1) == 0);
	/* Package ownership: automatic dependencies stay out of Applications
	 * unless they share a source with something the person installed. */
	char bin_dir[700], dpkg_query[760], apt_state[760], path_env[2048];
	snprintf(bin_dir, sizeof(bin_dir), "%s/bin", config);
	assert(g_mkdir_with_parents(bin_dir, 0700) == 0);
	snprintf(dpkg_query, sizeof(dpkg_query), "%s/dpkg-query", bin_dir);
	assert(g_file_set_contents(dpkg_query,
		"#!/bin/sh\n"
		"case \"$1\" in\n"
		"-S)\n"
		"\tshift\n"
		"\tfor path in \"$@\"; do\n"
		"\t\tcase \"$path\" in\n"
		"\t\t*/auto-hidden.desktop) printf 'test-auto:amd64: %s\\n' \"$path\" ;;\n"
		"\t\t*/auto-suite.desktop) printf 'test-suite-auto:amd64: %s\\n' \"$path\" ;;\n"
		"\t\tesac\n"
		"\tdone ;;\n"
		"-W)\n"
		"\tprintf 'test-auto\\t\\tinstall ok installed\\n'\n"
		"\tprintf 'test-suite-auto\\ttest-suite-src\\tinstall ok installed\\n'\n"
		"\tprintf 'test-suite-manual\\ttest-suite-src\\tinstall ok installed\\n'\n"
		"\tprintf 'test-manual\\t\\tinstall ok installed\\n' ;;\n"
		"*)\n"
		"\texit 1 ;;\n"
		"esac\n", -1, NULL));
	assert(chmod(dpkg_query, 0700) == 0);
	const char *old_path = getenv("PATH");
	assert(snprintf(path_env, sizeof(path_env), "%s:%s", bin_dir,
		old_path ? old_path : "/usr/bin:/bin") < (int)sizeof(path_env));
	assert(setenv("PATH", path_env, 1) == 0);
	snprintf(apt_state, sizeof(apt_state), "%s/apt-extended-states", config);
	assert(g_file_set_contents(apt_state,
		"Package: test-auto\nArchitecture: amd64\nAuto-Installed: 1\n\n"
		"Package: test-suite-auto\nArchitecture: amd64\nAuto-Installed: 1\n\n", -1, NULL));
	assert(setenv("ZACOS9_APT_STATE", apt_state, 1) == 0);
	/* Applications in the Zac menu: ordinary apps, utilities, classic
	 * apps, user and Flatpak overrides, automatic packages, duplicates and
	 * enough apps to exceed the old 44-entry cap. */
	char base_dir[760], base_file[820], test_file[900];
	snprintf(base_dir, sizeof(base_dir), "%s/zacos9", data);
	assert(g_mkdir_with_parents(base_dir, 0700) == 0);
	snprintf(base_file, sizeof(base_file), "%s/base-applications", base_dir);
	assert(g_file_set_contents(base_file,
		"baseline.desktop\nlocal-baseline.desktop\nflatpak-baseline.desktop\n"
		"zacos9-tool.desktop\n", -1, NULL));
	const struct {
		const char *id, *body;
	} test_apps[] = {
		{ "browser.desktop",
			"[Desktop Entry]\nType=Application\nName=Test Browser\nExec=/bin/true\nCategories=Network;\n" },
		{ "utility.desktop",
			"[Desktop Entry]\nType=Application\nName=Test Utility\nExec=/bin/true\nCategories=Utility;\n" },
		{ "classic.desktop",
			"[Desktop Entry]\nType=Application\nName=Test Classic\nExec=/bin/true\nCategories=X-ZacOS9-MacClassicApp;\n" },
		{ "hidden.desktop",
			"[Desktop Entry]\nType=Application\nName=Hidden App\nExec=/bin/true\nHidden=true\n" },
		{ "nodisplay.desktop",
			"[Desktop Entry]\nType=Application\nName=NoDisplay App\nExec=/bin/true\nNoDisplay=true\n" },
		{ "baseline.desktop",
			"[Desktop Entry]\nType=Application\nName=Baseline App\nExec=/bin/true\nCategories=Network;\n" },
		{ "flatpak-baseline.desktop",
			"[Desktop Entry]\nType=Application\nName=Flatpak Baseline\nExec=/bin/true\nCategories=Network;\nX-Flatpak=org.example.Test;\n" },
		{ "auto-hidden.desktop",
			"[Desktop Entry]\nType=Application\nName=Auto Hidden\nExec=/bin/true\nCategories=Network;\n" },
		{ "auto-suite.desktop",
			"[Desktop Entry]\nType=Application\nName=Auto Suite\nExec=/bin/true\nCategories=Network;\n" },
		{ "dup-one.desktop",
			"[Desktop Entry]\nType=Application\nName=Dup App\nExec=/bin/true\nCategories=Network;\n" },
		{ "dup-two.desktop",
			"[Desktop Entry]\nType=Application\nName=Dup App\nExec=/bin/true\nCategories=Network;\n" },
		{ "zacos9-tool.desktop",
			"[Desktop Entry]\nType=Application\nName=ZacOS Tool\nExec=/bin/true\nCategories=Utility;X-ZacOS9-Utility;\n" },
		{ "zacos9-internal.desktop",
			"[Desktop Entry]\nType=Application\nName=Internal App\nExec=zacos9-internal\nCategories=Network;\n" },
	};
	for (size_t i = 0; i < sizeof(test_apps) / sizeof(test_apps[0]); i++) {
		snprintf(test_file, sizeof(test_file), "%s/%s", apps, test_apps[i].id);
		assert(g_file_set_contents(test_file, test_apps[i].body, -1, NULL));
	}
	test_file[0] = '\0';
	snprintf(test_file, sizeof(test_file), "%s/local-baseline.desktop", user_apps);
	assert(g_file_set_contents(test_file,
		"[Desktop Entry]\nType=Application\nName=Local Override\nExec=/bin/true\n"
		"Categories=Network;\n", -1, NULL));
	for (int i = 0; i < 50; i++) {
		char body[256];
		snprintf(test_file, sizeof(test_file), "%s/bulk-%02d.desktop", apps, i);
		snprintf(body, sizeof(body),
			"[Desktop Entry]\nType=Application\nName=Bulk App %02d\nExec=/bin/true\n"
			"Categories=Network;\n", i);
		assert(g_file_set_contents(test_file, body, -1, NULL));
	}
	/* Plotter was put in the Disabled folder: it isn't offered again. */
	char disabled[640], plot_off[700];
	snprintf(disabled, sizeof(disabled), "%s/zacos9/ZacOS 9 Menu Items (Disabled)", config);
	assert(g_mkdir_with_parents(disabled, 0700) == 0);
	snprintf(plot_off, sizeof(plot_off), "%s/Plotter", disabled);
	assert(symlink(plot_desktop, plot_off) == 0);
	char tasks[512], script[640], ignored[640];
	snprintf(tasks, sizeof(tasks), "%s/zacos9/ZacOS 9 Menu Items/Automated Tasks", config);
	assert(g_mkdir_with_parents(tasks, 0700) == 0);
	snprintf(script, sizeof(script), "%s/hello task.sh", tasks);
	snprintf(ignored, sizeof(ignored), "%s/not executable", tasks);
	assert(g_file_set_contents(script, "#!/bin/sh\nexit 0\n", -1, NULL));
	assert(chmod(script, 0700) == 0);
	assert(g_file_set_contents(ignored, "not executable", -1, NULL));
	char items[512], tools[640], nested[768], top[640], linked[640], doc[640], doc_alias[768];
	snprintf(items, sizeof(items), "%s/zacos9/ZacOS 9 Menu Items", config);
	snprintf(tools, sizeof(tools), "%s/Tools", items);
	assert(g_mkdir_with_parents(tools, 0700) == 0);
	char empty[768];
	snprintf(empty, sizeof(empty), "%s/Empty", items);
	assert(mkdir(empty, 0700) == 0);
	snprintf(nested, sizeof(nested), "%s/Nested.desktop", tools);
	snprintf(top, sizeof(top), "%s/Top.desktop", items);
	assert(g_file_set_contents(nested, "[Desktop Entry]\nName=Nested app\nExec=/bin/true\n",
		-1, NULL));
	assert(g_file_set_contents(top, "[Desktop Entry]\nName=Top app\nExec=/bin/false\n",
		-1, NULL));
	snprintf(doc, sizeof(doc), "%s/Document.txt", config);
	snprintf(doc_alias, sizeof(doc_alias), "%s/Document alias", items);
	assert(g_file_set_contents(doc, "text", -1, NULL));
	assert(symlink(doc, doc_alias) == 0);
	snprintf(linked, sizeof(linked), "%s/Linked folder", items);
	assert(symlink(tools, linked) == 0);
	char *levels[5];
	levels[0] = g_build_filename(items, "Level 1", NULL);
	assert(mkdir(levels[0], 0700) == 0);
	for (int i = 1; i < 5; i++) {
		char name[16];
		snprintf(name, sizeof(name), "Level %d", i + 1);
		levels[i] = g_build_filename(levels[i - 1], name, NULL);
		assert(mkdir(levels[i], 0700) == 0);
	}
	char *at_limit = g_build_filename(levels[3], "AtLimit.desktop", NULL);
	assert(g_file_set_contents(at_limit,
		"[Desktop Entry]\nName=At limit app\nExec=/bin/true\n", -1, NULL));
	char *too_deep = g_build_filename(levels[4], "TooDeep.desktop", NULL);
	assert(g_file_set_contents(too_deep,
		"[Desktop Entry]\nName=Too deep app\nExec=/bin/true\n", -1, NULL));

	struct mb_menu menu = { 0 };
	launch_fill_logo_menu(&menu, NULL, 0);
	struct mb_item *applications = item_named(&menu, "Applications");
	assert(applications && applications->enabled && applications->submenu);
	struct mb_menu *app_menu = applications->submenu;
	struct mb_item *browser = item_named(app_menu, "Test Browser");
	assert(browser && browser->action == ACT_LAUNCH &&
		strcmp(browser->arg, "/bin/true") == 0);
	assert(!contains_item(app_menu, "Hidden App") &&
		!contains_item(app_menu, "NoDisplay App") &&
		!contains_item(app_menu, "Baseline App") &&
		!contains_item(app_menu, "Internal App") &&
		!contains_item(app_menu, "Auto Hidden") &&
		!contains_item(app_menu, "Calculator"));
	assert(item_named(app_menu, "Local Override"));
	assert(item_named(app_menu, "Flatpak Baseline"));
	assert(item_named(app_menu, "Auto Suite"));
	assert(item_named(app_menu, "Dup App (dup-one)"));
	assert(item_named(app_menu, "Dup App (dup-two)"));
	for (int i = 0; i < 50; i++) {
		char label[32];
		snprintf(label, sizeof(label), "Bulk App %02d", i);
		assert(item_named(app_menu, label));
	}
	struct mb_item *utilities = item_named(app_menu, "Utilities");
	assert(utilities && utilities->submenu &&
		item_named(utilities->submenu, "Test Utility") &&
		item_named(utilities->submenu, "ZacOS Tool") &&
		!item_named(app_menu, "ZacOS Tool") &&
		!contains_item(utilities->submenu, "Test Browser"));
	struct mb_item *classic = item_named(app_menu, "Mac Classic Apps");
	assert(classic && classic->submenu &&
		item_named(classic->submenu, "Test Classic"));
	puts("ok: Applications in the Zac menu lists installed apps and folders");
	struct mb_item *automated = item_named(&menu, "Automated Tasks");
	assert(automated && automated->enabled && automated->submenu);
	assert(automated->submenu->n == 1);
	assert(strcmp(automated->submenu->items[0].label, "hello task.sh") == 0);
	char *quoted = g_shell_quote(script);
	char expected[1400];
	snprintf(expected, sizeof(expected), "exec %s", quoted);
	assert(strcmp(automated->submenu->items[0].arg, expected) == 0);
	g_free(quoted);
	struct mb_item *tools_item = item_named(&menu, "Tools");
	assert(tools_item && tools_item->submenu && tools_item->submenu->n == 1);
	assert(strcmp(tools_item->submenu->items[0].label, "Nested app") == 0);
	assert(tools_item->submenu->items[0].action == ACT_LAUNCH &&
		strcmp(tools_item->submenu->items[0].arg, "/bin/true") == 0);
	struct mb_item *linked_item = item_named(&menu, "Linked folder");
	assert(item_named(&menu, "Top app") && linked_item && !linked_item->submenu &&
		linked_item->action == ACT_FINDER);
	char expected_alias[800];
	snprintf(expected_alias, sizeof(expected_alias), "open-path %s", linked);
	assert(strcmp(linked_item->arg, expected_alias) == 0);
	struct mb_item *document_alias = item_named(&menu, "Document alias");
	assert(document_alias && document_alias->action == ACT_FINDER);
	snprintf(expected_alias, sizeof(expected_alias), "open-path %s", doc_alias);
	assert(strcmp(document_alias->arg, expected_alias) == 0);
	assert(!item_named(&menu, "Empty"));
	/* The folder was seeded with aliases of the accessories installed, and
	 * an alias of a program is that program, with its icon. */
	char calc_alias[700];
	snprintf(calc_alias, sizeof(calc_alias), "%s/Calculator", items);
	char *pointed = g_file_read_link(calc_alias, NULL);
	assert(pointed && strcmp(pointed, calc_desktop) == 0);
	g_free(pointed);
	struct mb_item *calc = item_named(&menu, "Calculator");
	assert(calc && calc->action == ACT_LAUNCH && strstr(calc->arg, "zacos9-calculator"));
	assert(calc->icon_kind == (int)PL_ICON_APP_CALCULATOR + 1);
	char blood_alias[700];
	snprintf(blood_alias, sizeof(blood_alias), "%s/Bloodhound (Search)", items);
	char *blood_pointed = g_file_read_link(blood_alias, NULL);
	assert(blood_pointed && strcmp(blood_pointed, blood_desktop) == 0);
	g_free(blood_pointed);
	struct mb_item *blood = item_named(&menu, "Bloodhound (Search)");
	assert(blood && blood->action == ACT_LAUNCH && strstr(blood->arg, "zacos9-bloodhound"));
	assert(!contains_item(&menu, "Plotter") && !contains_item(&menu, "Dog Ears"));
	assert(item_named(&menu, "Top app")); /* the folder's own items, beside them */
	/* Thrown away, it stays away: the folder is the menu. */
	assert(unlink(calc_alias) == 0);
	struct mb_menu again = { 0 };
	launch_fill_logo_menu(&again, NULL, 0);
	assert(!item_named(&again, "Calculator") && item_named(&again, "Top app"));
	assert(access(calc_alias, F_OK) != 0);
	puts("ok: the Zac menu folder starts with the accessories' aliases; taken out, they stay out");

	/* 1.5.1 seeded the Theme Installer; 1.7.0 stopped offering it. An
	 * existing profile keeps that old, localized alias until the migration
	 * finds it by its target and removes it. 1.1 renamed Bloodhound, so the
	 * old alias goes the same way and the new name is seeded. */
	char marker[640], theme_alias[700], old_blood[700], *marker_text = NULL;
	snprintf(marker, sizeof(marker), "%s/.zacos9-defaults", items);
	assert(g_file_set_contents(marker, "3\n", -1, NULL));
	snprintf(theme_alias, sizeof(theme_alias), "%s/Theme Installer", items);
	assert(symlink(theme_desktop, theme_alias) == 0);
	assert(unlink(blood_alias) == 0);
	snprintf(old_blood, sizeof(old_blood), "%s/Bloodhound", items);
	assert(symlink(blood_desktop, old_blood) == 0);
	struct mb_menu migrated = { 0 };
	launch_fill_logo_menu(&migrated, NULL, 0);
	assert(access(theme_alias, F_OK) != 0);
	assert(!contains_item(&migrated, "Theme Installer"));
	assert(access(old_blood, F_OK) != 0);
	char *new_link = g_file_read_link(blood_alias, NULL);
	assert(new_link != NULL);
	g_free(new_link);
	assert(contains_item(&migrated, "Bloodhound (Search)"));
	assert(g_file_get_contents(marker, &marker_text, NULL, NULL));
	assert(strcmp(marker_text, "6\n") == 0);
	g_free(marker_text);
	puts("ok: the old Theme Installer and Bloodhound aliases are removed once");
	assert(contains_item(&menu, "At limit app"));
	assert(!contains_item(&menu, "Too deep app"));
	char parent[512];
	unlink(script);
	unlink(ignored);
	unlink(nested);
	unlink(top);
	unlink(linked);
	unlink(doc_alias);
	setenv("ZACOS9_MENUBAR_MODE", "frontdesk", 1);
	struct mb_menu frontdeskLimited = { 0 };
	launch_fill_logo_menu(&frontdeskLimited, NULL, 0);
	assert(item_named(&frontdeskLimited, "About This Computer…"));
	assert(!item_named(&frontdeskLimited, "Control Panels"));
	setenv("ZACOS9_FRONTDESK_ZAC_MENU", "on", 1);
	struct mb_menu frontdeskAll = { 0 };
	launch_fill_logo_menu(&frontdeskAll, NULL, 0);
	assert(item_named(&frontdeskAll, "Control Panels"));
	unsetenv("ZACOS9_FRONTDESK_ZAC_MENU");
	unsetenv("ZACOS9_MENUBAR_MODE");
	puts("ok: a Front Desk account can have all the Zac menu items");

	unlink(doc);
	unlink(theme_desktop);
	unlink(at_limit);
	unlink(too_deep);
	for (int i = 4; i >= 0; i--) {
		rmdir(levels[i]);
		g_free(levels[i]);
	}
	g_free(at_limit);
	g_free(too_deep);
	rmdir(tools);
	rmdir(empty);
	rmdir(tasks);
	rmdir(items);
	snprintf(parent, sizeof(parent), "%s/zacos9/ZacOS 9 Menu Items", config);
	rmdir(parent);
	snprintf(parent, sizeof(parent), "%s/zacos9", config);
	rmdir(parent);
	rmdir(config);

	char *rm[] = { "rm", "-rf", config, NULL };
	assert(g_spawn_sync(NULL, rm, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL));

	char path[] = "/tmp/zacos9-menu-launch-XXXXXX";
	int fd = mkstemp(path);
	assert(fd >= 0);
	close(fd);
	char *exe = g_canonicalize_filename(argv[0], NULL);
	assert(exe);
	char command[4096];
	assert(snprintf(command, sizeof(command), "exec '%s' --child '%s'", exe, path)
		< (int)sizeof(command));
	g_free(exe);
	launch(command);
	unsigned int pid = 0, session = 0;
	for (int tries = 0; tries < 250; tries++) {
		FILE *file = fopen(path, "r");
		assert(file);
		int fields = fscanf(file, "%u %u", &pid, &session);
		fclose(file);
		if (fields == 2) {
			break;
		}
		struct timespec pause = { .tv_nsec = 20000000 };
		nanosleep(&pause, NULL);
	}
	unlink(path);
	assert(pid == launched_pid);
	assert(session == pid); /* Preserve the detached application session. */
	puts("ok: menu launch reports the actual detached application's PID");
	return 0;
}
