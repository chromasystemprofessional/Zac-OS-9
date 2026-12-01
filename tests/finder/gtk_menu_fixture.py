import gi
import sys

gi.require_version("Gtk", "3.0")
from gi.repository import Gtk, GLib, Gio

windows = []
late = []


def window(name):
    win = Gtk.Window(title=name)
    win.set_default_size(320, 180)
    box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
    bar = Gtk.MenuBar()
    title = Gtk.MenuItem.new_with_mnemonic("_File")
    menu = Gtk.Menu()
    action = Gtk.MenuItem.new_with_mnemonic("_" + name)
    action.connect("activate", lambda item: print("ACTIVATED " + name, flush=True))
    menu.append(action)
    title.set_submenu(menu)
    bar.append(title)
    box.pack_start(bar, False, False, 0)
    box.pack_start(Gtk.Label(label=name), True, True, 0)
    win.add(box)
    win.testbar = bar
    win.show_all()
    windows.append(win)


def command(stream, condition):
    line = stream.readline().strip()
    if line == "second":
        window("Second")
    elif line == "add":
        for win in late:
            title = Gtk.MenuItem.new_with_mnemonic("_File")
            menu = Gtk.Menu()
            action = Gtk.MenuItem.new_with_mnemonic("_Late")
            action.connect("activate", lambda item: print("ACTIVATED Late", flush=True))
            menu.append(action)
            title.set_submenu(menu)
            win.testbar.append(title)
            win.testbar.show_all()
    elif line == "remove":
        for win in late:
            for child in list(win.testbar.get_children()):
                win.testbar.remove(child)
    elif line == "close":
        windows.pop().destroy()
    elif line == "quit" or not line:
        Gtk.main_quit()
        return False
    elif line == "status":
        print("MENUBAR " + ("VISIBLE" if windows[-1].testbar.get_child_visible() else "HIDDEN"), flush=True)
    return True


if "--late" in sys.argv:
    # A window whose menu bar is packed before it has any items, like Claws
    # Mail's main window while it is being built.
    win = Gtk.Window(title="Late")
    win.set_default_size(320, 180)
    box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
    bar = Gtk.MenuBar()
    box.pack_start(bar, False, False, 0)
    box.pack_start(Gtk.Label(label="Late"), True, True, 0)
    win.add(box)
    win.testbar = bar
    win.show_all()
    windows.append(win)
    late.append(win)
    GLib.io_add_watch(sys.stdin, GLib.IO_IN | GLib.IO_HUP, command)
    Gtk.main()
elif "--app-window" in sys.argv:
    # GIMP 3's shape: an application window with a menu bar widget of its
    # own and no menu model for GTK to export.
    app = Gtk.Application(application_id="org.zacos9.AppWindowMenuTest")
    def activate(application):
        win = Gtk.ApplicationWindow(application=application, title="AppWindow")
        win.set_default_size(320, 180)
        bar = Gtk.MenuBar()
        title = Gtk.MenuItem.new_with_mnemonic("_Image")
        menu = Gtk.Menu()
        action = Gtk.MenuItem.new_with_mnemonic("_AppWindow")
        action.connect("activate", lambda item: print("ACTIVATED AppWindow", flush=True))
        menu.append(action)
        title.set_submenu(menu)
        bar.append(title)
        win.add(bar)
        win.show_all()
    app.connect("activate", activate)
    app.run([sys.argv[0]])
elif "--native" in sys.argv:
    app = Gtk.Application(application_id="org.zacos9.NativeMenuTest")
    def activate(application):
        action = Gio.SimpleAction.new("test", None)
        action.connect("activate", lambda *args: print("ACTIVATED Native", flush=True))
        application.add_action(action)
        submenu = Gio.Menu()
        submenu.append("_Native", "app.test")
        menu = Gio.Menu()
        menu.append_submenu("_File", submenu)
        application.set_menubar(menu)
        win = Gtk.ApplicationWindow(application=application, title="Native")
        win.set_default_size(320, 180)
        win.show_all()
    app.connect("activate", activate)
    app.run([sys.argv[0]])
else:
    window("First")
    GLib.io_add_watch(sys.stdin, GLib.IO_IN | GLib.IO_HUP, command)
    Gtk.main()
