#include <assert.h>
#include <poll.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

/* Exercise the private state parser and menu builder without a Wayland server. */
#include "finderlink.c"
#include "menus.c"

static int logouts;
void logout_begin(void) {
	logouts++;
}
void menubar_toggle_front_on_top(void) {
}
static char context_kind[32];
void menubar_context_menu(const char *kind) {
	snprintf(context_kind, sizeof(context_kind), "%s", kind);
}
static char path_names[256];
void menubar_path_menu(const char *names) {
	snprintf(path_names, sizeof(path_names), "%s", names);
}
void sibling_program(const char *program, char *out, size_t size) {
	snprintf(out, size, "%s", program);
}

/* The labels of a contextual menu's items, separators as "-". */
static void context_labels(const char *state, const char *kind, char *out, size_t size) {
	parse_line(state);
	struct mb_menu m;
	menus_context(&m, kind);
	out[0] = '\0';
	for (int i = 0; i < m.n; i++) {
		strncat(out, m.items[i].label ? m.items[i].label : "-", size - strlen(out) - 1);
		strncat(out, "|", size - strlen(out) - 1);
	}
	menus_free_menu(&m);
}

/* `eject`: Special > Eject is enabled (any selected disk, local or network). */
static void check(const char *line, bool enabled, bool eject) {
	parse_line(line);
	struct mb_bar bar = {0};
	add_finder_menus(bar.left, &bar.n_left);
	bool found = false;
	bool foundEject = false, foundLogOut = false;
	for (int m = 0; m < bar.n_left; m++) {
		if (strcmp(bar.left[m].title, "Special") != 0) {
			continue;
		}
		for (int i = 0; i < bar.left[m].n; i++) {
			const struct mb_item *item = &bar.left[m].items[i];
			if (item->arg && strcmp(item->arg, "erase-disk") == 0) {
				assert(strcmp(item->label, "Erase Disk…") == 0);
				assert(item->action == ACT_FINDER && item->enabled == enabled);
				found = true;
			} else if (item->arg && strcmp(item->arg, "eject") == 0) {
				assert(strcmp(item->label, "Eject") == 0 && item->key == 'E');
				assert(item->action == ACT_FINDER && item->enabled == eject);
				foundEject = true;
			} else if (item->arg && strcmp(item->arg, "log-out") == 0) {
				assert(strcmp(item->label, "Log Out…") == 0 && item->action == ACT_FINDER &&
					item->key == 'Q' && item->shift); /* ⇧⌘Q */
				foundLogOut = true;
			}
		}
	}
	assert(found && foundEject && foundLogOut);
	menus_free(&bar);
}

/* File > Burn Image… and Special > Burn Disc…, enabled from the state. */
static void check_burn(const char *line, bool image, bool disc) {
	parse_line(line);
	struct mb_bar bar = {0};
	add_finder_menus(bar.left, &bar.n_left);
	bool fileImage = false, specialImage = false, foundDisc = false;
	for (int m = 0; m < bar.n_left; m++) {
		for (int i = 0; i < bar.left[m].n; i++) {
			const struct mb_item *item = &bar.left[m].items[i];
			if (item->arg && strcmp(item->arg, "burn-image") == 0) {
				assert(strcmp(item->label, "Burn Image…") == 0);
				assert(item->action == ACT_FINDER && item->enabled == image);
				if (bar.left[m].title && strcmp(bar.left[m].title, "Special") == 0) {
					specialImage = true;
				} else if (bar.left[m].title && strcmp(bar.left[m].title, "File") == 0) {
					fileImage = true;
				}
			} else if (item->arg && strcmp(item->arg, "burn-disc") == 0) {
				assert(strcmp(item->label, "Burn Disc…") == 0);
				assert(item->action == ACT_FINDER && item->enabled == disc);
				foundDisc = true;
			}
		}
	}
	assert(fileImage && specialImage && foundDisc);
	menus_free(&bar);
}

/* The File menu's item for `arg`, as the state line makes it. */
static void file_item(const char *line, const char *arg, char *label, size_t size, bool *enabled) {
	parse_line(line);
	struct mb_bar bar = {0};
	add_finder_menus(bar.left, &bar.n_left);
	label[0] = '\0';
	for (int m = 0; m < bar.n_left; m++) {
		for (int i = 0; bar.left[m].title && strcmp(bar.left[m].title, "File") == 0 &&
				i < bar.left[m].n; i++) {
			const struct mb_item *item = &bar.left[m].items[i];
			if (item->arg && strcmp(item->arg, arg) == 0) {
				snprintf(label, size, "%s", item->label);
				*enabled = item->enabled;
			}
		}
	}
	menus_free(&bar);
}

int main(void) {
	setenv("XDG_RUNTIME_DIR", "/nonexistent-zacos9-menu-test", 1);
	char config[] = "/tmp/zacos9-menu-test-XXXXXX";
	assert(mkdtemp(config));
	setenv("XDG_CONFIG_HOME", config, 1);
	char hints[16];
	assert(!pl_setting("hint-bubbles", hints, sizeof(hints)));
	toggle_setting("hint-bubbles");
	assert(pl_setting("hint-bubbles", hints, sizeof(hints)) && strcmp(hints, "0") == 0);
	toggle_setting("hint-bubbles");
	assert(pl_setting("hint-bubbles", hints, sizeof(hints)) && strcmp(hints, "1") == 0);
	assert(strcmp(finder_command_arg("empty-trash", true), "empty-trash-option") == 0);
	assert(strcmp(finder_command_arg("empty-trash", false), "empty-trash") == 0);
	assert(strcmp(finder_command_arg("open", true), "open") == 0);
	assert(pl_setting_set("trash-warn", "false"));
	struct mb_bar no_warning = {0};
	add_finder_menus(no_warning.left, &no_warning.n_left);
	bool plainEmptyTrash = false;
	for (int m = 0; m < no_warning.n_left; m++) {
		if (strcmp(no_warning.left[m].title, "Special") != 0) continue;
		for (int i = 0; i < no_warning.left[m].n; i++) {
			plainEmptyTrash |= no_warning.left[m].items[i].arg &&
				strcmp(no_warning.left[m].items[i].arg, "empty-trash") == 0 &&
				strcmp(no_warning.left[m].items[i].label, "Empty Trash") == 0;
		}
	}
	assert(plainEmptyTrash);
	menus_free(&no_warning);
	assert(strcmp(empty_trash_title(), "Empty Trash") == 0);
	assert(pl_setting_set("trash-warn", NULL));
	assert(strcmp(empty_trash_title(), "Empty Trash…") == 0);
	check("state selection=1 window=0 trash=0 view=0 label=0 erase=1", true, false);
	check("state selection=2 window=0 trash=0 view=0 label=0 erase=1", false, false);
	check("state selection=0 window=0 trash=0 view=0 label=0 erase=1", false, false);
	check("state selection=1 window=0 trash=0 view=0 label=0 erase=0", false, false);
	check("state selection=1 window=0 trash=0 view=0 label=0", false, false);
	check("state selection=1 window=0 trash=0", false, false);
	check("state selection=1 window=0 trash=0 view=0 label=0 erase=0 network=1 unmount=0",
		false, true);
	check("state selection=1 window=0 trash=0 view=0 label=0 erase=1 network=0 unmount=1",
		true, true);
	/* Several disks selected: Eject takes them all; Erase only one. */
	check("state selection=2 window=0 trash=0 view=0 label=0 erase=1 network=1 unmount=1",
		false, true);
	check("state selection=0 window=0 trash=0 view=0 label=0 erase=1 network=0 unmount=0",
		false, false);
	check("state selection=1 window=0 trash=0", false, false);
	check_burn("state selection=1 window=0 trash=0 view=0 label=0 erase=0 network=0 "
		"unmount=0 sort=0 columns=0 custom=0 popup=0 popups=0 documents=0 clipboard=0 "
		"cuttable=0 burn_image=1 burn_disc=0", true, false);
	check_burn("state selection=1 window=0 trash=0 view=0 label=0 erase=0 network=0 "
		"unmount=0 sort=0 columns=0 custom=0 popup=0 popups=0 documents=0 clipboard=0 "
		"cuttable=0 burn_image=0 burn_disc=1", false, true);
	check_burn("state selection=1 window=0 trash=0 view=0 label=0 erase=0 network=0 "
		"unmount=0 sort=0 columns=0 custom=0 popup=0 popups=0 documents=0 clipboard=0 "
		"cuttable=0 burn_image=0 burn_disc=0", false, false);
	/* Contextual menus: only what can be done now, by what was clicked. */
	char got[512];
	context_labels("state selection=1 window=1 trash=0 view=0 label=0", "icon", got, sizeof(got));
	assert(strcmp(got, "Open|Move To Trash|-|Get Info|Label|Duplicate|Make Alias|Add To Favorites|") == 0);
	context_labels("state selection=1 window=1 trash=0 view=0 label=0 erase=0 network=0 unmount=0 "
		"sort=0 columns=0 custom=0 popup=0 popups=0 documents=0 clipboard=0 cuttable=0 "
		"burn_image=0 burn_disc=0 classic_old_dog=1", "icon", got, sizeof(got));
	assert(strcmp(got, "Open|Open in Old Dog|Install Mac Classic App…|Move To Trash|-|Get Info|Label|Duplicate|Make Alias|Add To Favorites|") == 0);
	/* Print, when there's a document among them (not only folders). */
	context_labels("state selection=2 window=1 trash=0 view=0 label=0 erase=0 network=0 unmount=0 "
		"sort=0 columns=0 custom=0 popup=0 popups=0 documents=1", "icon", got, sizeof(got));
	assert(strcmp(got, "Open|Print|Move To Trash|-|Get Info|Label|Duplicate|Make Alias|"
		"Add To Favorites|") == 0);
	context_labels("state selection=1 window=0 trash=0 view=0 label=0 erase=1 network=0 unmount=1",
		"disk", got, sizeof(got));
	assert(strcmp(got, "Open|Get Info|Label|Add To Favorites|-|Eject|Erase Disk…|") == 0);
	context_labels("state selection=1 window=0 trash=0 view=0 label=0", "disk", got, sizeof(got));
	assert(strcmp(got, "Open|Get Info|Label|") == 0); /* the startup disk */
	context_labels("state selection=1 window=0 trash=0 view=0 label=0 erase=0 network=0 "
		"unmount=0 sort=0 columns=0 custom=0 popup=0 popups=0 documents=0 clipboard=0 "
		"cuttable=0 burn_image=1 burn_disc=0", "icon", got, sizeof(got));
	assert(strstr(got, "Open|Burn Image…|") != NULL);
	context_labels("state selection=1 window=0 trash=0 view=0 label=0 erase=0 network=0 "
		"unmount=0 sort=0 columns=0 custom=0 popup=0 popups=0 documents=0 clipboard=0 "
		"cuttable=0 burn_image=0 burn_disc=1", "disk", got, sizeof(got));
	assert(strstr(got, "Open|Get Info|Burn Disc…|") != NULL);
	context_labels("state selection=1 window=0 trash=1", "trash", got, sizeof(got));
	assert(strcmp(got, "Open|Empty Trash…|") == 0);
	/* Without Warn before emptying, no ellipsis: it doesn't ask. */
	char conf[] = "/tmp/zacos9-menu-test-XXXXXX";
	assert(mkdtemp(conf));
	char dir[sizeof(conf) + 16], file[sizeof(conf) + 32];
	snprintf(dir, sizeof(dir), "%s/zacos9", conf);
	snprintf(file, sizeof(file), "%s/desktop.conf", dir);
	mkdir(dir, 0700);
	FILE *f = fopen(file, "w");
	fputs("trash-warn=false\n", f);
	fclose(f);
	setenv("XDG_CONFIG_HOME", conf, 1);
	context_labels("state selection=1 window=0 trash=1", "trash", got, sizeof(got));
	assert(strcmp(got, "Open|Empty Trash|") == 0);
	unsetenv("XDG_CONFIG_HOME");
	unlink(file);
	rmdir(dir);
	rmdir(conf);
	context_labels("state selection=1 window=0 trash=0", "trash", got, sizeof(got));
	assert(strcmp(got, "Open|") == 0);
	context_labels("state selection=0 window=1 trash=0 view=0", "window", got, sizeof(got));
	assert(strcmp(got, "New Folder|-|View|Clean Up|Arrange|View Options…|-|Get Info|Close Window|") == 0);
	context_labels("state selection=0 window=1 trash=0 view=1", "window", got, sizeof(got));
	assert(strcmp(got, "New Folder|-|View|Sort List|View Options…|-|Get Info|Close Window|") == 0);
	context_labels("state selection=0 window=0 trash=0 view=0", "desktop", got, sizeof(got));
	assert(strcmp(got, "New Folder|-|Clean Up|Arrange|View Options…|-|Change Desktop Background…|") == 0);
	/* File > Page Setup… and Print Window… (Print Desktop… for the desktop). */
	{
		char label[64];
		bool enabled = false;
		file_item("state selection=0 window=1 trash=0", "page-setup", label, sizeof(label), &enabled);
		assert(strcmp(label, "Page Setup…") == 0 && enabled);
		file_item("state selection=0 window=1 trash=0", "print-window", label, sizeof(label), &enabled);
		assert(strcmp(label, "Print Window…") == 0 && enabled);
		file_item("state selection=0 window=0 trash=0", "print-window", label, sizeof(label), &enabled);
		assert(strcmp(label, "Print Desktop…") == 0 && enabled);
	}
	/* Folder Tricks and the Contextual Menu Items' commands, sent first. */
	assert(!parse_line("tricks 1\t+Log Arrivals\t*Another\t*Log Arrivals"));
	assert(!parse_line("commands\tOpen Terminal Here"));
	context_labels("state selection=0 window=1 trash=0 view=1", "window", got, sizeof(got));
	assert(strcmp(got, "New Folder|-|View|Sort List|View Options…|-|Get Info|Close Window|"
		"-|Attach a Folder Trick|Remove a Folder Trick|-|Open Terminal Here|") == 0);
	{
		struct mb_menu m;
		menus_context(&m, "window");
		const struct mb_menu *attach = m.items[m.n - 4].submenu;
		assert(attach->n == 4 && strcmp(attach->items[0].label, "Another") == 0 &&
			attach->items[0].enabled && !attach->items[0].checked);
		assert(!attach->items[1].enabled && attach->items[1].checked);
		assert(strcmp(attach->items[1].arg, "attach-trick Log Arrivals") == 0);
		assert(strcmp(attach->items[3].arg, "open-folder-tricks") == 0);
		const struct mb_menu *remove = m.items[m.n - 3].submenu;
		assert(remove->n == 1 && strcmp(remove->items[0].arg, "remove-trick Log Arrivals") == 0);
		assert(strcmp(m.items[m.n - 1].arg, "contextual 0") == 0);
		menus_free_menu(&m);
	}
	/* Nothing attaches to a document; no trick yet: Attach only. */
	assert(!parse_line("tricks 0"));
	assert(!parse_line("commands"));
	context_labels("state selection=0 window=1 trash=0 view=1", "window", got, sizeof(got));
	assert(strcmp(got, "New Folder|-|View|Sort List|View Options…|-|Get Info|Close Window|") == 0);
	assert(!parse_line("tricks 1"));
	context_labels("state selection=0 window=1 trash=0 view=1", "window", got, sizeof(got));
	assert(strcmp(got, "New Folder|-|View|Sort List|View Options…|-|Get Info|Close Window|"
		"-|Attach a Folder Trick|") == 0);
	assert(!parse_line("tricks 0"));
	assert(!parse_line("context desktop") && strcmp(context_kind, "desktop") == 0);

	/* View > Sort List: the list's columns shown (Name, Date Modified =1,
	 * Size =2, Label =5), the sorted one checked; Edit > Preferences…. */
	parse_line("state selection=0 window=1 trash=0 view=1 label=-1 erase=0 network=0 unmount=0 "
		"sort=5 columns=39 custom=1");
	struct mb_bar views = {0};
	add_finder_menus(views.left, &views.n_left);
	const struct mb_item *sortList = NULL, *viewOptions = NULL, *prefs = NULL;
	for (int m = 0; m < views.n_left; m++) {
		for (int i = 0; i < views.left[m].n; i++) {
			const struct mb_item *it = &views.left[m].items[i];
			if (it->label && strcmp(it->label, "Sort List") == 0) {
				sortList = it;
			} else if (it->arg && strcmp(it->arg, "view-options") == 0) {
				viewOptions = it;
			} else if (it->arg && strcmp(it->arg, "preferences") == 0) {
				prefs = it;
			} else if (it->arg && strcmp(it->arg, "reset-columns") == 0) {
				assert(it->enabled && strcmp(it->label, "Reset Column Positions") == 0);
			}
		}
	}
	assert(sortList && sortList->enabled && sortList->submenu->n == 4);
	assert(strcmp(sortList->submenu->items[0].label, "by Name") == 0 &&
		strcmp(sortList->submenu->items[1].label, "by Date Modified") == 0 &&
		strcmp(sortList->submenu->items[2].label, "by Size") == 0 &&
		strcmp(sortList->submenu->items[3].arg, "sort label") == 0 &&
		sortList->submenu->items[3].checked && !sortList->submenu->items[0].checked);
	assert(viewOptions && viewOptions->enabled && strcmp(viewOptions->label, "View Options…") == 0);
	assert(prefs && prefs->enabled && strcmp(prefs->label, "Preferences…") == 0);
	menus_free(&views);

	/* Edit: Cut, Copy, Paste and Clear drive the Sniffer's Clipboard. */
	parse_line("state selection=2 window=1 trash=0 view=0 label=-1 erase=0 network=0 unmount=0 "
		"sort=0 columns=0 custom=0 popup=0 popups=0 documents=0 clipboard=1 cuttable=1");
	struct mb_bar editing = {0};
	add_finder_menus(editing.left, &editing.n_left);
	bool cut = false, copy = false, paste = false, clear = false, selectAll = false;
	for (int m = 0; m < editing.n_left; m++) {
		if (!editing.left[m].title || strcmp(editing.left[m].title, "Edit") != 0) {
			continue;
		}
		for (int i = 0; i < editing.left[m].n; i++) {
			const struct mb_item *it = &editing.left[m].items[i];
			if (!it->arg) {
				continue;
			}
			if (strcmp(it->arg, "cut") == 0) {
				cut = it->action == ACT_FINDER && it->enabled && it->key == 'X' &&
					strcmp(it->label, "Cut") == 0;
			} else if (strcmp(it->arg, "copy") == 0) {
				copy = it->action == ACT_FINDER && it->enabled && it->key == 'C' &&
					strcmp(it->label, "Copy") == 0;
			} else if (strcmp(it->arg, "paste") == 0) {
				paste = it->action == ACT_FINDER && it->enabled && it->key == 'V' &&
					strcmp(it->label, "Paste") == 0;
			} else if (strcmp(it->arg, "clear") == 0) {
				clear = it->action == ACT_FINDER && it->enabled && it->key == 0 &&
					strcmp(it->label, "Clear") == 0;
			} else if (strcmp(it->arg, "select-all") == 0) {
				selectAll = it->action == ACT_FINDER && it->enabled;
			}
		}
	}
	assert(cut && copy && paste && clear && selectAll);
	menus_free(&editing);

	parse_line("state selection=0 window=0 trash=0 view=0 label=-1 erase=0 network=0 unmount=0 "
		"sort=0 columns=0 custom=0 popup=0 popups=0 documents=0 clipboard=0 cuttable=0");
	struct mb_bar no_edit = {0};
	add_finder_menus(no_edit.left, &no_edit.n_left);
	for (int m = 0; m < no_edit.n_left; m++) {
		if (!no_edit.left[m].title || strcmp(no_edit.left[m].title, "Edit") != 0) {
			continue;
		}
		for (int i = 0; i < no_edit.left[m].n; i++) {
			const struct mb_item *it = &no_edit.left[m].items[i];
			if (it->arg && (strcmp(it->arg, "cut") == 0 || strcmp(it->arg, "copy") == 0 ||
					strcmp(it->arg, "paste") == 0 || strcmp(it->arg, "clear") == 0)) {
				assert(!it->enabled);
			}
		}
	}
	menus_free(&no_edit);

	/* The folder-path menu: the names, each choosing its place in the list. */
	assert(!parse_line("pathmenu Extensions\tSystem Folder\tZacintosh HD") &&
		strcmp(path_names, "Extensions\tSystem Folder\tZacintosh HD") == 0);
	struct mb_menu path;
	menus_path(&path, path_names);
	assert(path.n == 3 && strcmp(path.items[1].label, "System Folder") == 0 &&
		path.items[1].action == ACT_FINDER && strcmp(path.items[1].arg, "path-menu 1") == 0 &&
		strcmp(path.items[2].arg, "path-menu 2") == 0);
	menus_free_menu(&path);

	/* The Sniffer's "logout" line starts the logout, and isn't state. */
	assert(!parse_line("logout") && logouts == 1);
	disconnect();
	struct mb_bar bar = {0};
	add_finder_menus(bar.left, &bar.n_left);
	assert(!state.connected && !state.erase && !state.network && !state.unmount);
	menus_free(&bar);
	/* Puppy Mode: only the essential commands, in the menus and the
	 * contextual menus, without doubled separators. */
	setenv("XDG_CONFIG_HOME", config, 1);
	assert(pl_setting_set("puppy-mode", "true"));
	assert(!parse_line("tricks 1"));
	assert(!parse_line("commands\tOpen Terminal Here"));
	{
		parse_line("state selection=1 window=1 trash=1 view=0");
		struct mb_bar puppy = {0};
		add_finder_menus(puppy.left, &puppy.n_left);
		char got[512] = "";
		for (int m = 0; m < puppy.n_left; m++) {
			strncat(got, puppy.left[m].title, sizeof(got) - strlen(got) - 1);
			strncat(got, ":", sizeof(got) - strlen(got) - 1);
			for (int i = 0; i < puppy.left[m].n; i++) {
				const char *l = puppy.left[m].items[i].label;
				strncat(got, l ? l : "-", sizeof(got) - strlen(got) - 1);
				strncat(got, "|", sizeof(got) - strlen(got) - 1);
			}
		}
		assert(strstr(got, "File:New Folder|Open|Close Window|-|Put Away|-|Find…|Edit:"));
		assert(strstr(got, "View:as Icons|as Buttons|as List|-|Clean Up|Arrange|Special:"));
		assert(strstr(got, "Special:Empty Trash…|Eject|-|Sleep|"));
		assert(!strstr(got, "Duplicate") && !strstr(got, "Get Info") && !strstr(got, "View Options"));
		menus_free(&puppy);
	}
	char puppy_context[512];
	context_labels("state selection=0 window=1 trash=0 view=1", "window", puppy_context,
		sizeof(puppy_context));
	assert(strcmp(puppy_context, "New Folder|-|View|-|Close Window|") == 0);
	assert(!pl_puppy_allows("duplicate") && !pl_puppy_allows("label 2") && pl_puppy_allows("open"));
	assert(!pl_puppy_allows("clear") && pl_puppy_allows("copy") && pl_puppy_allows("paste"));
	assert(pl_setting_set("puppy-mode", NULL));
	assert(pl_puppy_allows("duplicate"));
	/* Set by an administrator: on whatever the person's own setting says. */
	{
		char locked[512];
		snprintf(locked, sizeof(locked), "%s/puppy", config);
		mkdir(locked, 0755);
		snprintf(locked, sizeof(locked), "%s/puppy/%s", config, getpwuid(getuid())->pw_name);
		fclose(fopen(locked, "w"));
		setenv("ZACOS9_ACCOUNTS_CONF", config, 1);
		assert(pl_puppy_locked() && pl_puppy_mode() && !pl_puppy_allows("duplicate"));
		unlink(locked);
		snprintf(locked, sizeof(locked), "%s/puppy", config);
		rmdir(locked);
		unsetenv("ZACOS9_ACCOUNTS_CONF");
		assert(!pl_puppy_mode());
	}
	puts("ok: Puppy Mode keeps only the essential commands");
	char settings_file[512], settings_dir[256];
	snprintf(settings_dir, sizeof(settings_dir), "%s/zacos9", config);
	snprintf(settings_file, sizeof(settings_file), "%s/desktop.conf", settings_dir);
	unlink(settings_file);
	rmdir(settings_dir);
	rmdir(config);
	puts("ok: Special menu gating (Erase Disk, Eject, Log Out) and Finder state");

	/* Executor 2000's menu protocol (executorlink.c): a client publishes
	 * titles, items, submenus and state; the menu bar shows them and
	 * choosing one sends the Mac menu selection back. */
	{
		char rt[] = "/tmp/zacos9-emenu-XXXXXX";
		assert(mkdtemp(rt));
		setenv("XDG_RUNTIME_DIR", rt, 1);
		setenv("WAYLAND_DISPLAY", "emenu", 1);
		executorlink_init();
		char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
		snprintf(path, sizeof(path), "%s/zacos9-menubar-emenu.sock", rt);
		int fd = socket(AF_UNIX, SOCK_STREAM, 0);
		assert(fd >= 0);
		struct sockaddr_un addr;
		memset(&addr, 0, sizeof(addr));
		addr.sun_family = AF_UNIX;
		memcpy(addr.sun_path, path, strlen(path) + 1);
		assert(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
		const char *proto =
			"PID\t4242\n"
			"B\t1\n"
			"M\t1\t129\tFile\n"
			"M\t2\t130\tEd\\tit\n"
			"M\t3\t7\tVoices\n"
			"I\t1\t1\t0\t1\tN\tNew\n"
			"I\t1\t2\t0\t0\tS\tSave\n"
			"I\t1\t3\t0\t4\t\t-\n"
			"I\t1\t4\t3\t1\t\tVoices\n"
			"I\t2\t1\t0\t3\tC\tChecked\n"
			"I\t3\t1\t0\t2\t\tNone\n"
			"T\t1\nT\t2\nE\t1\n";
		assert(send(fd, proto, strlen(proto), 0) == (ssize_t)strlen(proto));
		executorlink_set_active_pid(4242);
		struct mb_bar eb = {0};
		bool ok = false;
		for (int tries = 0; tries < 100 && !ok; tries++) {
			struct pollfd fds[8];
			int n = executorlink_poll_prepare(fds, 8);
			assert(n >= 0);
			poll(fds, (nfds_t)n, 20);
			executorlink_poll_dispatch(fds, n);
			ok = executorlink_add_menus(eb.left, &eb.n_left, MAX_TITLES);
		}
		assert(ok && eb.n_left == 2);
		assert(strcmp(eb.left[0].title, "File") == 0);
		assert(strcmp(eb.left[1].title, "Ed\tit") == 0);
		const struct mb_menu *file = &eb.left[0];
		assert(file->n == 4);
		assert(strcmp(file->items[0].label, "New") == 0 && file->items[0].enabled &&
			file->items[0].key == 'N' && file->items[0].action == ACT_EXECUTOR_MENU &&
			strcmp(file->items[0].arg, "4242:129:1") == 0);
		assert(strcmp(file->items[1].label, "Save") == 0 && !file->items[1].enabled &&
			file->items[1].key == 'S' && file->items[1].action == ACT_EXECUTOR_MENU);
		assert(file->items[2].label == NULL && !file->items[2].enabled &&
			file->items[2].action == ACT_NONE);
		assert(strcmp(file->items[3].label, "Voices") == 0 && file->items[3].submenu &&
			file->items[3].submenu->n == 1 &&
			strcmp(file->items[3].submenu->items[0].label, "None") == 0 &&
			file->items[3].submenu->items[0].checked &&
			!file->items[3].submenu->items[0].enabled);
		const struct mb_menu *edit = &eb.left[1];
		assert(edit->n == 1 && edit->items[0].enabled && edit->items[0].checked &&
			strcmp(edit->items[0].label, "Checked") == 0);
		char arg[64];
		snprintf(arg, sizeof(arg), "%s", file->items[0].arg);
		executorlink_perform(arg);
		char answer[64] = "";
		struct pollfd rfd = { .fd = fd, .events = POLLIN };
		assert(poll(&rfd, 1, 500) == 1);
		ssize_t got = recv(fd, answer, sizeof(answer) - 1, 0);
		assert(got > 0 && strstr(answer, "S\t129\t1\n") != NULL);
		close(fd);
		menus_free(&eb);
		unlink(path);
		unsetenv("XDG_RUNTIME_DIR");
		unsetenv("WAYLAND_DISPLAY");
		rmdir(rt);
		puts("ok: Executor 2000 menu protocol, submenus and selection");
	}
	return 0;
}
