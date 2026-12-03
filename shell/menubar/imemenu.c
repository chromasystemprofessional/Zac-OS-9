/*
 * The input method menu: Mac OS 9's Japanese keyboard menu, where the
 * menu bar showed the input mode (あ, ア, Ａ, A) and listed the modes,
 * the input methods and the dictionary tools.
 *
 * Fcitx 5 tells nobody its mode except a tray icon (StatusNotifierItem),
 * so the menu bar is the StatusNotifierWatcher that icon registers with.
 * It says no tray host is registered, so other programs don't hide their
 * windows in a tray that ZacOS doesn't have; Fcitx registers anyway. Only
 * the item whose Id is "Fcitx" is used.
 *
 * The item's IconName is the mode (fcitx_mozc_hiragana...), and its
 * dbusmenu holds the input methods (radio items) and Mozc's modes and
 * tools. With no text field focused - as while one of our menus is open,
 * since the menu takes the keyboard - neither input method is checked and
 * Mozc's items are gone, so such a layout is ignored and the menu keeps
 * the last real one. Choosing an item finds it again by its label once the
 * menu has closed and the text field has the keyboard back.
 */
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "menubar.h"

#define WATCHER_NAME "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define SNI_IFACE "org.kde.StatusNotifierItem"
#define DBUSMENU_IFACE "com.canonical.dbusmenu"

static const char watcher_xml[] =
	"<node><interface name='" WATCHER_NAME "'>"
	"<method name='RegisterStatusNotifierItem'><arg type='s' direction='in'/></method>"
	"<method name='RegisterStatusNotifierHost'><arg type='s' direction='in'/></method>"
	"<property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
	"<property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
	"<property name='ProtocolVersion' type='i' access='read'/>"
	"<signal name='StatusNotifierItemRegistered'><arg type='s'/></signal>"
	"<signal name='StatusNotifierItemUnregistered'><arg type='s'/></signal>"
	"<signal name='StatusNotifierHostRegistered'/>"
	"</interface></node>";

/* Mozc's modes by icon, with Mac OS 9 (ことえり)'s names and titles. */
static const struct mode {
	const char *icon, *name, *title;
} modes[] = {
	{ "fcitx_mozc_hiragana", N_("Hiragana"), "あ" },
	{ "fcitx_mozc_katakana_full", N_("Katakana"), "ア" },
	{ "fcitx_mozc_alpha_full", N_("Full-width Roman"), "Ａ" },
	{ "fcitx_mozc_katakana_half", N_("Half-width Katakana"), "ｱ" },
	{ "fcitx_mozc_alpha_half", N_("Roman"), "A" },
	{ "fcitx_mozc_direct", N_("Direct Input"), "A" },
};
#define N_MODES (sizeof(modes) / sizeof(modes[0]))

/* Mozc's tools, by icon (their labels come from Mozc, already translated). */
static const char *const tool_icons[] = {
	"fcitx_mozc_tool", "fcitx_mozc_dictionary",
};

#define MAX_IMS 6
#define MAX_TOOLS 4

static GDBusConnection *bus;
static char *item_sender, *item_path, *menu_path;
static guint item_signals[3], owner_watch;

/* The last layout with a text field focused. */
static struct {
	bool valid;
	char *im_label[MAX_IMS];
	bool im_checked[MAX_IMS];
	int n_ims;
	char *mode_label[N_MODES]; /* Mozc's own label, to click; NULL if absent */
	int mode;                  /* index into modes, or -1 */
	bool keyboard;             /* a plain keyboard layout is the input method */
	char *tool_label[MAX_TOOLS];
	int n_tools;
	char *settings_label;      /* Fcitx's own Configure */
} state = { .mode = -1 };

static char *pending;   /* the label to click once the menu has closed */
static int pending_tries;

static void forget_layout(void) {
	for (int i = 0; i < state.n_ims; i++) {
		g_free(state.im_label[i]);
	}
	for (size_t i = 0; i < N_MODES; i++) {
		g_free(state.mode_label[i]);
		state.mode_label[i] = NULL;
	}
	for (int i = 0; i < state.n_tools; i++) {
		g_free(state.tool_label[i]);
	}
	g_free(state.settings_label);
	state.settings_label = NULL;
	state.n_ims = state.n_tools = 0;
}

static void forget_item(void) {
	for (int i = 0; i < 3; i++) {
		if (item_signals[i]) {
			g_dbus_connection_signal_unsubscribe(bus, item_signals[i]);
			item_signals[i] = 0;
		}
	}
	if (owner_watch) {
		g_bus_unwatch_name(owner_watch);
		owner_watch = 0;
	}
	g_clear_pointer(&item_sender, g_free);
	g_clear_pointer(&item_path, g_free);
	g_clear_pointer(&menu_path, g_free);
	forget_layout();
	state.valid = false;
	state.mode = -1;
}

static const char *prop_string(GVariant *props, const char *key) {
	const char *s = NULL;
	return props && g_variant_lookup(props, key, "&s", &s) ? s : NULL;
}

/* One pass over the layout (ia{sv}av): the radio items at the top are the
 * input methods; anything with a Mozc mode or tool icon, at any depth, is
 * Mozc's; a plain item at the top with no icon after them is Configure. */
struct scan {
	char *im_label[MAX_IMS];
	bool im_checked[MAX_IMS];
	int n_ims, checked;
	char *mode_label[N_MODES];
	char *tool_label[MAX_TOOLS];
	int n_tools;
	char *settings_label;
	int depth;
};

static void scan_node(GVariant *node, struct scan *s) {
	gint32 id;
	GVariant *props = NULL, *children = NULL;
	g_variant_get(node, "(i@a{sv}@av)", &id, &props, &children);
	const char *label = prop_string(props, "label");
	const char *icon = prop_string(props, "icon-name");
	const char *toggle = prop_string(props, "toggle-type");
	gint32 toggle_state = 0;
	g_variant_lookup(props, "toggle-state", "i", &toggle_state);
	if (label && *label && icon) {
		bool used = false;
		for (size_t i = 0; i < N_MODES && !used; i++) {
			if (strcmp(icon, modes[i].icon) == 0) {
				g_free(s->mode_label[i]);
				s->mode_label[i] = g_strdup(label);
				used = true;
			}
		}
		for (size_t i = 0; i < G_N_ELEMENTS(tool_icons) && !used; i++) {
			if (strcmp(icon, tool_icons[i]) == 0 && !g_variant_n_children(children) &&
					s->n_tools < MAX_TOOLS) {
				s->tool_label[s->n_tools++] = g_strdup(label);
				used = true;
			}
		}
		if (!used && s->depth == 1 && toggle && strcmp(toggle, "radio") == 0 &&
				s->n_ims < MAX_IMS) {
			s->im_checked[s->n_ims] = toggle_state == 1;
			if (toggle_state == 1) {
				s->checked = s->n_ims;
			}
			s->im_label[s->n_ims++] = g_strdup(label);
		}
	} else if (label && *label && s->depth == 1 && !toggle && !s->settings_label &&
			!g_variant_n_children(children)) {
		/* Fcitx's menu: input methods, Configure, Restart, Exit. */
		s->settings_label = g_strdup(label);
	}
	/* Mozc's tools without an icon (Add Word, About) are left out. */
	s->depth++;
	GVariantIter it;
	GVariant *child;
	g_variant_iter_init(&it, children);
	while ((child = g_variant_iter_next_value(&it))) {
		GVariant *inner = g_variant_get_variant(child);
		scan_node(inner, s);
		g_variant_unref(inner);
		g_variant_unref(child);
	}
	s->depth--;
	g_variant_unref(props);
	g_variant_unref(children);
}

static void apply_scan(struct scan *s, const char *icon_name) {
	if (s->checked < 0) {
		/* No text field focused: keep what the menu showed. */
		for (int i = 0; i < s->n_ims; i++) {
			g_free(s->im_label[i]);
		}
		for (size_t i = 0; i < N_MODES; i++) {
			g_free(s->mode_label[i]);
		}
		for (int i = 0; i < s->n_tools; i++) {
			g_free(s->tool_label[i]);
		}
		g_free(s->settings_label);
		return;
	}
	forget_layout();
	memcpy(state.im_label, s->im_label, sizeof(state.im_label));
	memcpy(state.im_checked, s->im_checked, sizeof(state.im_checked));
	state.n_ims = s->n_ims;
	memcpy(state.mode_label, s->mode_label, sizeof(state.mode_label));
	memcpy(state.tool_label, s->tool_label, sizeof(state.tool_label));
	state.n_tools = s->n_tools;
	state.settings_label = s->settings_label;
	state.mode = -1;
	for (size_t i = 0; icon_name && i < N_MODES; i++) {
		if (strcmp(icon_name, modes[i].icon) == 0) {
			state.mode = (int)i;
		}
	}
	/* A checked input method without Mozc's modes is a keyboard layout. */
	state.keyboard = state.mode < 0 && !state.mode_label[0];
	state.valid = true;
}

/* ---- reading the item ----------------------------------------------------- */

static void click_pending(void);

static void layout_read(GObject *source, GAsyncResult *res, gpointer data) {
	char *icon_name = data;
	GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, NULL);
	if (reply) {
		GVariant *root = g_variant_get_child_value(reply, 1);
		struct scan s = { .checked = -1 };
		scan_node(root, &s);
		apply_scan(&s, icon_name);
		g_variant_unref(root);
		g_variant_unref(reply);
		menubar_apps_changed();
	}
	g_free(icon_name);
}

static void read_layout(char *icon_name) {
	if (!item_sender || !menu_path) {
		g_free(icon_name);
		return;
	}
	g_dbus_connection_call(bus, item_sender, menu_path, DBUSMENU_IFACE, "GetLayout",
		g_variant_new("(ii@as)", 0, -1, g_variant_new_strv(NULL, 0)),
		G_VARIANT_TYPE("(u(ia{sv}av))"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL,
		layout_read, icon_name);
}

static void props_read(GObject *source, GAsyncResult *res, gpointer data) {
	GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, NULL);
	if (!reply) {
		return;
	}
	GVariant *props = g_variant_get_child_value(reply, 0);
	const char *id = prop_string(props, "Id");
	const char *menu = NULL;
	g_variant_lookup(props, "Menu", "&o", &menu);
	if (id && strcmp(id, "Fcitx") == 0 && menu) {
		g_free(menu_path);
		menu_path = g_strdup(menu);
		read_layout(g_strdup(prop_string(props, "IconName")));
	}
	g_variant_unref(props);
	g_variant_unref(reply);
}

static void refresh(void) {
	if (!item_sender) {
		return;
	}
	g_dbus_connection_call(bus, item_sender, item_path, "org.freedesktop.DBus.Properties",
		"GetAll", g_variant_new("(s)", SNI_IFACE), G_VARIANT_TYPE("(a{sv})"),
		G_DBUS_CALL_FLAGS_NONE, 2000, NULL, props_read, NULL);
}

static void item_changed(GDBusConnection *c, const char *sender, const char *path,
		const char *iface, const char *signal, GVariant *params, gpointer data) {
	refresh();
}

static void item_vanished(GDBusConnection *c, const char *name, gpointer data) {
	forget_item();
	menubar_apps_changed();
}

/* ---- the watcher ---------------------------------------------------------- */

/* Another program's tray icon may register too: only Fcitx's is taken,
 * once its Id says so, so it never replaces the one in use. */
static void candidate_read(GObject *source, GAsyncResult *res, gpointer data) {
	char **who = data; /* sender, path */
	GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, NULL);
	const char *id = NULL;
	if (reply) {
		GVariant *props = g_variant_get_child_value(reply, 0);
		id = prop_string(props, "Id");
		if (id && strcmp(id, "Fcitx") == 0) {
			forget_item();
			item_sender = g_strdup(who[0]);
			item_path = g_strdup(who[1]);
			item_signals[0] = g_dbus_connection_signal_subscribe(bus, item_sender, SNI_IFACE,
				NULL, item_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE, item_changed, NULL, NULL);
			item_signals[1] = g_dbus_connection_signal_subscribe(bus, item_sender,
				DBUSMENU_IFACE, "LayoutUpdated", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
				item_changed, NULL, NULL);
			item_signals[2] = g_dbus_connection_signal_subscribe(bus, item_sender,
				DBUSMENU_IFACE, "ItemsPropertiesUpdated", NULL, NULL,
				G_DBUS_SIGNAL_FLAGS_NONE, item_changed, NULL, NULL);
			owner_watch = g_bus_watch_name_on_connection(bus, item_sender,
				G_BUS_NAME_WATCHER_FLAGS_NONE, NULL, item_vanished, NULL, NULL);
			refresh();
		}
		g_variant_unref(props);
		g_variant_unref(reply);
	}
	g_strfreev(who);
}

static void watcher_call(GDBusConnection *c, const char *sender, const char *path,
		const char *iface, const char *method, GVariant *params,
		GDBusMethodInvocation *inv, gpointer data) {
	if (strcmp(method, "RegisterStatusNotifierItem") == 0) {
		const char *service;
		g_variant_get(params, "(&s)", &service);
		/* A path alone means the caller's own name; a name means its
		 * default path. */
		const bool is_path = service[0] == '/';
		char **who = g_new0(char *, 3);
		who[0] = g_strdup(is_path ? sender : service);
		who[1] = g_strdup(is_path ? service : "/StatusNotifierItem");
		g_dbus_connection_call(bus, who[0], who[1], "org.freedesktop.DBus.Properties",
			"GetAll", g_variant_new("(s)", SNI_IFACE), G_VARIANT_TYPE("(a{sv})"),
			G_DBUS_CALL_FLAGS_NONE, 2000, NULL, candidate_read, who);
	}
	g_dbus_method_invocation_return_value(inv, NULL);
}

static GVariant *watcher_get(GDBusConnection *c, const char *sender, const char *path,
		const char *iface, const char *prop, GError **error, gpointer data) {
	if (strcmp(prop, "RegisteredStatusNotifierItems") == 0) {
		return g_variant_new_strv(NULL, 0);
	}
	if (strcmp(prop, "IsStatusNotifierHostRegistered") == 0) {
		return g_variant_new_boolean(FALSE);
	}
	return g_variant_new_int32(0);
}

static const GDBusInterfaceVTable watcher_vtable = {
	.method_call = watcher_call,
	.get_property = watcher_get,
};

void imemenu_init(void) {
	bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	if (!bus) {
		return;
	}
	GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(watcher_xml, NULL);
	g_dbus_connection_register_object(bus, WATCHER_PATH, info->interfaces[0],
		&watcher_vtable, NULL, NULL, NULL);
	g_dbus_node_info_unref(info);
	/* Another tray (a full desktop's) keeps the name; then there is no menu. */
	g_bus_own_name_on_connection(bus, WATCHER_NAME, G_BUS_NAME_OWNER_FLAGS_NONE,
		NULL, NULL, NULL, NULL);
}

/* ---- choosing ------------------------------------------------------------- */

static bool find_id(GVariant *node, const char *label, gint32 *out) {
	gint32 id;
	GVariant *props = NULL, *children = NULL;
	g_variant_get(node, "(i@a{sv}@av)", &id, &props, &children);
	const char *l = prop_string(props, "label");
	bool found = l && strcmp(l, label) == 0;
	if (found) {
		*out = id;
	}
	GVariantIter it;
	GVariant *child;
	g_variant_iter_init(&it, children);
	while (!found && (child = g_variant_iter_next_value(&it))) {
		GVariant *inner = g_variant_get_variant(child);
		found = find_id(inner, label, out);
		g_variant_unref(inner);
		g_variant_unref(child);
	}
	g_variant_unref(props);
	g_variant_unref(children);
	return found;
}

static gboolean retry_pending(gpointer data) {
	click_pending();
	return G_SOURCE_REMOVE;
}

static void layout_for_click(GObject *source, GAsyncResult *res, gpointer data) {
	GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, NULL);
	gint32 id = 0;
	bool found = false;
	if (reply) {
		GVariant *root = g_variant_get_child_value(reply, 1);
		found = pending && find_id(root, pending, &id);
		g_variant_unref(root);
		g_variant_unref(reply);
	}
	if (found && item_sender && menu_path) {
		g_dbus_connection_call(bus, item_sender, menu_path, DBUSMENU_IFACE, "Event",
			g_variant_new("(isvu)", id, "clicked", g_variant_new_int32(0), 0u),
			NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
		g_clear_pointer(&pending, g_free);
	} else if (pending && ++pending_tries < 20) {
		/* Mozc's items come back when the text field has the keyboard again. */
		g_timeout_add(100, retry_pending, NULL);
	} else {
		g_clear_pointer(&pending, g_free);
	}
}

static void click_pending(void) {
	if (!pending || !item_sender || !menu_path) {
		return;
	}
	g_dbus_connection_call(bus, item_sender, menu_path, DBUSMENU_IFACE, "GetLayout",
		g_variant_new("(ii@as)", 0, -1, g_variant_new_strv(NULL, 0)),
		G_VARIANT_TYPE("(u(ia{sv}av))"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL,
		layout_for_click, NULL);
}

void imemenu_perform(const char *label) {
	g_free(pending);
	pending = g_strdup(label);
	pending_tries = 0;
	/* After the menu has closed and given the keyboard back. */
	g_timeout_add(80, retry_pending, NULL);
}

/* ---- the menu ------------------------------------------------------------- */

const char *imemenu_title(void) {
	if (!item_sender || !state.valid) {
		return NULL;
	}
	if (state.mode >= 0) {
		return modes[state.mode].title;
	}
	return "A";
}

void imemenu_add(struct mb_menu *menus, int *n) {
	const char *title = imemenu_title();
	if (!title) {
		return;
	}
	struct mb_menu *menu = menus_new_menu(menus, n, title);
	if (!menu) {
		return;
	}
	/* As Mozc's own icons: its modes on orange, direct input grey. */
	const bool direct = state.keyboard || (state.mode >= 0 &&
		strcmp(modes[state.mode].icon, "fcitx_mozc_direct") == 0);
	menu->badge = direct ? 0xFF8A8A8Au : 0xFFF08A1Cu;
	bool any = false;
	for (size_t i = 0; i < N_MODES; i++) {
		if (!state.mode_label[i]) {
			continue;
		}
		struct mb_item *it = menus_add_item(menu, _(modes[i].name), 0, true, ACT_IME,
			state.mode_label[i]);
		if (it) {
			it->checked = !state.keyboard && state.mode == (int)i;
		}
		any = true;
	}
	if (any) {
		menus_add_item(menu, NULL, 0, false, ACT_NONE, NULL);
	}
	for (int i = 0; i < state.n_ims; i++) {
		struct mb_item *it = menus_add_item(menu, state.im_label[i], 0, true, ACT_IME,
			state.im_label[i]);
		if (it) {
			it->checked = state.im_checked[i];
		}
	}
	if (state.n_tools || state.settings_label) {
		menus_add_item(menu, NULL, 0, false, ACT_NONE, NULL);
	}
	for (int i = 0; i < state.n_tools; i++) {
		char label[256];
		snprintf(label, sizeof(label), "%s…", state.tool_label[i]);
		menus_add_item(menu, label, 0, true, ACT_IME, state.tool_label[i]);
	}
	if (state.settings_label) {
		menus_add_item(menu, _("Input Method Settings…"), 0, true, ACT_IME,
			state.settings_label);
	}
}
