#pragma once

#include <gtk/gtk.h>

/* Sends a GTK file chooser dialog to the ZacOS FileChooser portal. Returns
 * TRUE when it took the dialog over (the dialog is hidden and answered from
 * the portal's response), FALSE to let GTK show it. */
gboolean zacos9_portal_picker_intercept(GtkWidget *widget);
