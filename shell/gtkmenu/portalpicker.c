/*
 * A GTK 3 module bridge for applications that still use GtkFileChooserDialog
 * (LibreOffice's GTK 3 backend, for one). GTK's own portal support is in
 * GtkFileChooserNative; a plain GtkFileChooserDialog never asks the portal,
 * so GTK_USE_PORTAL has no effect on it. This hides that dialog and asks
 * org.freedesktop.portal.FileChooser instead, then answers the dialog with
 * the portal's choice.
 */
#include "portalpicker.h"

#include <gio/gio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

struct portal_request {
	GtkFileChooserDialog *dialog;
	GDBusConnection *bus;
	guint subscription;
	char *path;
	gboolean call_done;
	gboolean response_done;
};

static guint next_token;

/* The GTK 3 programs the ZacOS workspaces use: LibreOffice, Inkscape (the
 * Illustrator 9 workspace) and GIMP (the Photoshop 6 workspace). Inkscape's
 * own dialog loop treats the hide signal as a cancel and expects
 * GTK_RESPONSE_OK, so until the bridge handles its dialog contract it is
 * left to show its GTK file chooser. Other GTK 3 programs can opt in with
 * ZACOS9_GTK_PORTAL=1. */
static gboolean portal_picker_enabled(void) {
	static int enabled = -1;
	if (enabled >= 0) {
		return enabled != 0;
	}
	const char *env = g_getenv("ZACOS9_GTK_PORTAL");
	if (env) {
		enabled = strcmp(env, "0") != 0;
		return enabled != 0;
	}
	char comm[64] = "";
	FILE *f = fopen("/proc/self/comm", "r");
	if (f) {
		if (fgets(comm, sizeof(comm), f)) {
			comm[strcspn(comm, "\n")] = '\0';
		}
		fclose(f);
	}
	enabled = strstr(comm, "soffice") != NULL || strstr(comm, "libreoffice") != NULL ||
		strstr(comm, "gimp") != NULL;
	return enabled != 0;
}

static char *request_path(GDBusConnection *bus, const char *token) {
	const char *sender = g_dbus_connection_get_unique_name(bus);
	char *id = g_strdup(sender && *sender == ':' ? sender + 1 : sender ? sender : "");
	for (char *p = id; *p; p++) {
		if (*p == '.' || *p == ':') {
			*p = '_';
		}
	}
	char *path = g_strdup_printf("/org/freedesktop/portal/desktop/request/%s/%s", id, token);
	g_free(id);
	return path;
}

static void free_request(struct portal_request *request) {
	if (request->subscription) {
		g_dbus_connection_signal_unsubscribe(request->bus, request->subscription);
	}
	if (request->dialog) {
		g_object_unref(request->dialog);
	}
	g_object_unref(request->bus);
	g_free(request->path);
	g_free(request);
}

/* gtk_dialog_run() shows the dialog again after the application's own show;
 * keep it hidden until the portal answers. */
static void hide_while_pending(GtkWidget *widget, gpointer data) {
	(void)data;
	if (g_object_get_data(G_OBJECT(widget), "zacos9-portal-pending")) {
		gtk_widget_hide(widget);
	}
}

static void finish_if_done(struct portal_request *request) {
	if (request->call_done && request->response_done) {
		free_request(request);
	}
}

static void portal_response(GDBusConnection *bus, const char *sender, const char *path,
		const char *interface, const char *signal, GVariant *parameters, gpointer data) {
	(void)bus;
	(void)sender;
	(void)path;
	(void)interface;
	(void)signal;
	struct portal_request *request = data;
	guint32 response = 2;
	GVariant *results = NULL;
	g_variant_get(parameters, "(u@a{sv})", &response, &results);
	if (response == 0 && results) {
		GVariant *uris = g_variant_lookup_value(results, "uris", G_VARIANT_TYPE_STRING_ARRAY);
		if (uris) {
			GtkFileChooser *chooser = GTK_FILE_CHOOSER(request->dialog);
			gtk_file_chooser_unselect_all(chooser);
			const gsize n = g_variant_n_children(uris);
			for (gsize i = 0; i < n; i++) {
				const char *uri = NULL;
				g_variant_get_child(uris, i, "&s", &uri);
				if (uri && *uri) {
					if (i == 0 && gtk_file_chooser_get_action(chooser) == GTK_FILE_CHOOSER_ACTION_SAVE) {
						gtk_file_chooser_set_uri(chooser, uri);
					} else {
						gtk_file_chooser_select_uri(chooser, uri);
					}
				}
			}
			g_variant_unref(uris);
		}
	}
	g_clear_pointer(&results, g_variant_unref);
	if (request->dialog) {
		g_object_set_data(G_OBJECT(request->dialog), "zacos9-portal-pending", NULL);
		gtk_dialog_response(GTK_DIALOG(request->dialog),
			response == 0 ? GTK_RESPONSE_ACCEPT : GTK_RESPONSE_CANCEL);
	}
	request->response_done = TRUE;
	finish_if_done(request);
}

static void portal_call_done(GObject *source, GAsyncResult *result, gpointer data) {
	struct portal_request *request = data;
	GError *error = NULL;
	GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
	if (!reply) {
		g_warning("ZacOS portal file chooser failed: %s", error->message);
		g_error_free(error);
		/* Let the application show its own GTK dialog again. */
		if (request->dialog) {
			g_object_set_data(G_OBJECT(request->dialog), "zacos9-portal-pending", NULL);
			gtk_widget_show(GTK_WIDGET(request->dialog));
		}
		request->response_done = TRUE;
		request->call_done = TRUE;
		finish_if_done(request);
		return;
	}
	const char *path = NULL;
	g_variant_get(reply, "(&o)", &path);
	if (path && g_strcmp0(path, request->path) != 0 && !request->response_done) {
		/* The frontend chose another request path: listen there instead. */
		g_dbus_connection_signal_unsubscribe(request->bus, request->subscription);
		g_free(request->path);
		request->path = g_strdup(path);
		request->subscription = g_dbus_connection_signal_subscribe(request->bus,
			"org.freedesktop.portal.Desktop", "org.freedesktop.portal.Request",
			"Response", request->path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
			portal_response, request, NULL);
	}
	g_variant_unref(reply);
	request->call_done = TRUE;
	finish_if_done(request);
}

static void start_request(GtkFileChooserDialog *dialog) {
	GError *error = NULL;
	GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
	if (!bus) {
		g_warning("ZacOS portal file chooser has no session bus: %s",
			error ? error->message : "unknown error");
		g_clear_error(&error);
		gtk_widget_show(GTK_WIDGET(dialog));
		return;
	}
	GtkFileChooser *chooser = GTK_FILE_CHOOSER(dialog);
	const GtkFileChooserAction action = gtk_file_chooser_get_action(chooser);
	const gboolean save = action == GTK_FILE_CHOOSER_ACTION_SAVE ||
		action == GTK_FILE_CHOOSER_ACTION_CREATE_FOLDER;
	const gboolean directory = action == GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER ||
		action == GTK_FILE_CHOOSER_ACTION_CREATE_FOLDER;

	char token[64];
	snprintf(token, sizeof(token), "zacos9_gtk_%ld_%u", (long)getpid(), ++next_token);

	struct portal_request *request = g_new0(struct portal_request, 1);
	request->dialog = g_object_ref(dialog);
	request->bus = bus;
	request->path = request_path(bus, token);
	request->subscription = g_dbus_connection_signal_subscribe(bus,
		"org.freedesktop.portal.Desktop", "org.freedesktop.portal.Request",
		"Response", request->path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
		portal_response, request, NULL);

	GVariantBuilder options;
	g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
	g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token));
	g_variant_builder_add(&options, "{sv}", "modal", g_variant_new_boolean(TRUE));
	if (gtk_file_chooser_get_select_multiple(chooser)) {
		g_variant_builder_add(&options, "{sv}", "multiple", g_variant_new_boolean(TRUE));
	}
	if (directory) {
		g_variant_builder_add(&options, "{sv}", "directory", g_variant_new_boolean(TRUE));
	}
	if (save) {
		char *name = gtk_file_chooser_get_current_name(chooser);
		if (name && *name) {
			g_variant_builder_add(&options, "{sv}", "current_name", g_variant_new_string(name));
		}
		g_free(name);
	}
	char *folder = gtk_file_chooser_get_current_folder(chooser);
	if (folder && *folder) {
		g_variant_builder_add(&options, "{sv}", "current_folder",
			g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, folder, strlen(folder) + 1, 1));
	}
	g_free(folder);

	const char *title = gtk_window_get_title(GTK_WINDOW(dialog));
	char *fallback = NULL;
	if (!title || !*title) {
		fallback = g_strdup(save ? "Save" : "Open");
		title = fallback;
	}
	g_dbus_connection_call(bus, "org.freedesktop.portal.Desktop",
		"/org/freedesktop/portal/desktop", "org.freedesktop.portal.FileChooser",
		save ? "SaveFile" : "OpenFile",
		g_variant_new("(ss@a{sv})", "", title, g_variant_builder_end(&options)),
		G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL,
		portal_call_done, request);
	g_free(fallback);
}

gboolean zacos9_portal_picker_intercept(GtkWidget *widget) {
	if (!GTK_IS_FILE_CHOOSER_DIALOG(widget)) {
		return FALSE;
	}
	if (g_object_get_data(G_OBJECT(widget), "zacos9-portal-picker")) {
		return TRUE;
	}
	if (!portal_picker_enabled()) {
		return FALSE;
	}
	g_object_set_data(G_OBJECT(widget), "zacos9-portal-picker", GINT_TO_POINTER(1));
	g_object_set_data(G_OBJECT(widget), "zacos9-portal-pending", GINT_TO_POINTER(1));
	g_signal_connect(widget, "map", G_CALLBACK(hide_while_pending), NULL);
	gtk_widget_hide(widget);
	start_request(GTK_FILE_CHOOSER_DIALOG(widget));
	return TRUE;
}
