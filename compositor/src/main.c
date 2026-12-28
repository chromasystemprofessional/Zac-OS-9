#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/util/log.h>

#include "linearalloc.h"
#include "locate.h"
#include "logfilter.h"
#include "primarygpu.h"
#include <wlr/types/wlr_gamma_control_v1.h>
void output_set_gamma(struct wl_listener *, void *);
#include "startup.h"
#include "access.h"
#include "server.h"
#include "snapshot.h"
#include "settings.h"

static void usage(const char *argv0) {
	printf("Usage: %s [-d] [-S scale] [-s startup-command]\n"
		"  -d  verbose (debug) logging\n"
		"  -S  integer output scale, 1-4 (default: $ZACOS9_SCALE or 1)\n",
		argv0);
}

pid_t spawn(const char *command) {
	const pid_t pid = fork();
	if (pid == 0) {
		setsid();
		/* The compositor blocks SIGTERM and SIGINT for its own event
		 * loop. Its children run their own lives and must not inherit
		 * that mask: a component told to quit has to hear SIGTERM. */
		sigset_t empty;
		sigemptyset(&empty);
		sigprocmask(SIG_SETMASK, &empty, NULL);
		execl("/bin/sh", "/bin/sh", "-c", command, (void *)NULL);
		_exit(127);
	}
	return pid;
}

/* Start a shell component (menu bar, Finder): $env_var if set (empty
 * disables it), else next to our own binary (installed) or in the build
 * tree (pl_sibling_program()), else from $PATH. `args` (may be empty) are
 * appended to its command line as they are. A NULL env_var always runs
 * our own program. */
pid_t spawn_component(const char *env_var, const char *program, const char *args) {
	const char *env = env_var ? getenv(env_var) : NULL;
	if (env) {
		if (*env) {
			char cmd[PATH_MAX + 256];
			snprintf(cmd, sizeof(cmd), "%s%s", env, args);
			return spawn(cmd);
		}
		return -1;
	}
	char path[PATH_MAX];
	if (pl_sibling_program(program, path, sizeof(path))) {
		char quoted[PATH_MAX + 80];
		snprintf(quoted, sizeof(quoted), "exec '%s'%s", path, args);
		return spawn(quoted);
	}
	char cmd[256];
	snprintf(cmd, sizeof(cmd), "exec %s%s", program, args);
	return spawn(cmd);
}

/* The menu bar, the Sniffer and the Collar are the desktop itself: if one
 * crashes, the session loses part of itself for good (and its process sits
 * in the table as a zombie, since nothing else reaps it). Watch their pids
 * on a timer, the way lock.c brings zacos9-lock back. */
#define SHELL_CHECK_MS 2000
#define SHELL_MAX_RESTARTS 5

struct shell_child {
	const char *env;
	const char *program;
	pid_t pid;
	unsigned deaths; /* restarts in a row that died before the next check */
	bool in_frontdesk;
	bool in_finder;
};

static struct shell_child shell_children[] = {
	{ "ZACOS9_MENUBAR", "zacos9-menubar", 0, 0, true, true },
	{ "ZACOS9_FINDER", "zacos9-finder", 0, 0, false, true },
	{ "ZACOS9_COLLAR", "zacos9-collar", 0, 0, true, true },
	{ "ZACOS9_FRONTDESK", "zacos9-frontdesk", 0, 0, true, false },
};

static struct wl_event_source *shell_timer;

/* ---- leaving -------------------------------------------------------------

   Log Out asks this process to exit rather than asking logind to terminate
   the whole session. SDDM's helper lives in the session too, and when
   logind kills it along with the desktop, SDDM has no helper to report the
   session's end and no greeter comes back; the display manager does start
   one when its session process (this one) exits. Publish the pid under the
   Wayland socket's name so the shutdown helper can find this session's
   compositor, not a nested test's. */

static char quit_pid_path[PATH_MAX + 64];

static void write_quit_pid(void) {
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	const char *display = getenv("WAYLAND_DISPLAY");
	if (!runtime || !display || !*runtime || !*display) {
		return;
	}
	snprintf(quit_pid_path, sizeof(quit_pid_path), "%s/zacos9-wm-%s.pid", runtime, display);
	FILE *f = fopen(quit_pid_path, "w");
	if (!f) {
		quit_pid_path[0] = '\0';
		return;
	}
	fprintf(f, "%d\n", (int)getpid());
	fclose(f);
}

static void remove_quit_pid(void) {
	if (quit_pid_path[0]) {
		unlink(quit_pid_path);
		quit_pid_path[0] = '\0';
	}
}

static int quit_signal(int signal, void *data) {
	(void)signal;
	struct plat_server *server = data;
	wl_display_terminate(server->display);
	return 0;
}

static int watch_shell(void *data) {
	(void)data;
	int delay = SHELL_CHECK_MS;
	for (size_t i = 0; i < sizeof(shell_children) / sizeof(shell_children[0]); i++) {
		struct shell_child *c = &shell_children[i];
		if (c->pid <= 0) {
			continue; /* disabled on purpose ($VAR=""), or it wouldn't start */
		}
		if (waitpid(c->pid, NULL, WNOHANG) == 0) {
			c->deaths = 0; /* it has stayed up through a whole check */
			continue;
		}
		/* Exited, or already reaped. Give up on a run of quick deaths: a
		 * broken build must not fill the disk with core dumps. */
		if (++c->deaths >= SHELL_MAX_RESTARTS) {
			wlr_log(WLR_ERROR, "shell: %s keeps going away; leaving it stopped",
				c->program);
			c->pid = 0;
			continue;
		}
		wlr_log(WLR_ERROR, "shell: %s went away; starting it again", c->program);
		c->pid = spawn_component(c->env, c->program, "");
		if (c->pid <= 0) {
			c->pid = 0; /* disabled or couldn't start: don't keep trying */
			continue;
		}
		/* Something that dies at once must not be relaunched in a tight
		 * loop: back off until it has had time to come up. */
		if (c->deaths > 1) {
			delay = 10000;
		}
	}
	wl_event_source_timer_update(shell_timer, delay);
	return 0;
}

static void shell_children_start(struct plat_server *server) {
	for (size_t i = 0; i < sizeof(shell_children) / sizeof(shell_children[0]); i++) {
		struct shell_child *c = &shell_children[i];
		if (server->frontdesk ? !c->in_frontdesk : !c->in_finder) {
			c->pid = 0;
			continue;
		}
		const char *override = getenv(c->env);
		c->pid = spawn_component(c->env, c->program, "");
		if (override && *override) {
			/* A replacement command (a test's stand-in, or the user's own)
			 * is somebody else's to run: leave its lifetime alone. */
			c->pid = 0;
		}
	}
	shell_timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display),
		watch_shell, NULL);
	wl_event_source_timer_update(shell_timer, SHELL_CHECK_MS);
}

/* Our desktop entries (app names for the menu bar) live in ../share next
 * to this binary: build/share in a build tree, /usr/share when installed.
 * Put that first in XDG_DATA_DIRS for every client we start. */
static void share_our_data(void) {
	char exe[PATH_MAX];
	ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (len <= 0) {
		return;
	}
	exe[len] = '\0';
	char *slash = strrchr(exe, '/');
	if (!slash) {
		return;
	}
	*slash = '\0';
	const char *old = getenv("XDG_DATA_DIRS");
	char dirs[2 * PATH_MAX];
	snprintf(dirs, sizeof(dirs), "%s/../share:%s", exe,
		old && *old ? old : "/usr/local/share:/usr/share");
	setenv("XDG_DATA_DIRS", dirs, 1);
}

static char **main_argv;

static void restart_self(const char *why) {
	wlr_log(WLR_ERROR, "%s", why);
	if (main_argv) {
		execv("/proc/self/exe", main_argv);
		if (main_argv[0]) {
			execvp(main_argv[0], main_argv);
		}
	}
	wlr_log(WLR_ERROR, "could not restart: %s", strerror(errno));
}

/* output.c calls this when every screen has been turned off. A chosen card
 * order that cannot cross-render leaves no output at all; restarting once in
 * the firmware's order brings the session up on the screens it knows. */
void render_fallback_restart(void) {
	if (!render_fallback_begin()) {
		return;
	}
	restart_self("no screen could be shown; restarting with the firmware's card order");
}

/* When GLES2 cannot import one driver's buffer into the other, some screens
 * still fail in the firmware's order. The Vulkan renderers can sample the
 * other card's linear DMA-BUF, so try that next. */
void render_vulkan_restart(void) {
	if (!render_vulkan_begin()) {
		return;
	}
	restart_self("multi-GPU frame copy failed; restarting with the Vulkan renderer");
}

/* Last resort: pixman keeps at least the primary card's screens on. */
void render_pixman_restart(void) {
	if (!render_pixman_begin()) {
		return;
	}
	restart_self("multi-GPU frame copy failed; restarting with the pixman software renderer");
}

int main(int argc, char *argv[]) {
	main_argv = argv;
	enum wlr_log_importance log_level = WLR_ERROR;
	char *startup_cmd = NULL;
	float scale = prefs_parse_scale(getenv("ZACOS9_SCALE"), 1);
	bool scale_explicit = getenv("ZACOS9_SCALE") != NULL;

	int c;
	while ((c = getopt(argc, argv, "dS:s:h")) != -1) {
		switch (c) {
		case 'd':
			log_level = WLR_DEBUG;
			break;
		case 'S':
			scale = prefs_parse_scale(optarg, 1);
			scale_explicit = true;
			break;
		case 's':
			startup_cmd = optarg;
			break;
		default:
			usage(argv[0]);
			return 0;
		}
	}
	if (optind < argc) {
		usage(argv[0]);
		return 0;
	}
	logfilter_init(log_level);

	struct plat_server server = {0};
	server.output_scale = scale;
	server.scale_explicit = scale_explicit;
	const char *shell = getenv("ZACOS9_SHELL");
	server.frontdesk = shell && strcmp(shell, "frontdesk") == 0;
	const char *eachScreen = getenv("ZACOS9_FRONTDESK_EACH_SCREEN");
	server.frontdesk_each_screen = server.frontdesk && eachScreen &&
		strcmp(eachScreen, "1") == 0;
	server.display = wl_display_create();
	server.gamma_manager = wlr_gamma_control_manager_v1_create(server.display);
	if (server.gamma_manager) {
		server.set_gamma.notify = output_set_gamma;
		wl_signal_add(&server.gamma_manager->events.set_gamma, &server.set_gamma);
	}

	/* Which card renders. The firmware's order (the boot VGA card, usually
	 * the one with a display plugged in at power-on) is left alone unless
	 * render-gpu=largest in the settings or ZACOS9_RENDER_GPU=largest. */
	char render_gpu[32];
	const char *choice = getenv("ZACOS9_RENDER_GPU");
	if (!choice || !*choice) {
		choice = pl_setting("render-gpu", render_gpu, sizeof(render_gpu)) ?
			render_gpu : "";
	}
	char *gpus = NULL;
	if (strcmp(choice, "largest") == 0) {
		gpus = primary_gpu_devices(true);
	} else if (strcmp(choice, "discrete") == 0) {
		gpus = primary_gpu_devices_discrete();
	}
	if (gpus) {
		/* Tiled and block-linear buffers can't be imported by another
		 * card's renderer; linear ones can, so the frames cross GPUs
		 * whichever way render-gpu puts them. */
		setenv("WLR_EGL_NO_MODIFIERS", "1", 0);
		setenv("WLR_DRM_DEVICES", gpus, 1);
		setenv("ZACOS9_RENDER_APPLIED", "1", 1);
		wlr_log(WLR_INFO, "WLR_DRM_DEVICES=%s", gpus);
		free(gpus);
	}

	server.backend = wlr_backend_autocreate(
			wl_display_get_event_loop(server.display), &server.session);
	if (!server.backend) {
		wlr_log(WLR_ERROR, "failed to create wlr_backend");
		return 1;
	}

	server.renderer = wlr_renderer_autocreate(server.backend);
	if (!server.renderer) {
		if (getenv("ZACOS9_RENDER_VULKAN") && render_pixman_begin()) {
			restart_self("Vulkan renderer failed; restarting with the pixman software renderer");
		}
		wlr_log(WLR_ERROR, "failed to create wlr_renderer");
		return 1;
	}
	wlr_renderer_init_wl_display(server.renderer, server.display);

	server.allocator = wlr_allocator_autocreate(server.backend, server.renderer);
	if (!server.allocator) {
		if (getenv("ZACOS9_RENDER_VULKAN") && render_pixman_begin()) {
			restart_self("Vulkan allocator failed; restarting with the pixman software renderer");
		}
		wlr_log(WLR_ERROR, "failed to create wlr_allocator");
		return 1;
	}
	if (getenv("ZACOS9_RENDER_VULKAN") && !getenv("ZACOS9_RENDER_PIXMAN") &&
			server.session && primary_gpu_multiple()) {
		/* GBM may choose the primary card's tiled layout even when linear is
		 * allowed; the other card's Vulkan renderer can only sample the
		 * linear layout. */
		struct wlr_allocator *linear = linear_allocator_wrap(server.allocator);
		if (linear) {
			server.allocator = linear;
		}
	}
	if (getenv("ZACOS9_RENDER_PIXMAN")) {
		fprintf(stderr, "zacos9-wm: using the pixman software renderer\n");
	} else if (getenv("ZACOS9_RENDER_VULKAN")) {
		fprintf(stderr, "zacos9-wm: using the Vulkan renderer\n");
	}

	/* Which card that is, at any log level: the first card in
	 * WLR_DRM_DEVICES, or the firmware's own order. A screen that stays
	 * dark is usually about this (docs/hardware.md). */
	if (server.session) {
		const int fd = wlr_backend_get_drm_fd(server.backend);
		char link[64], node[PATH_MAX];
		snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
		const ssize_t len = fd < 0 ? -1 : readlink(link, node, sizeof(node) - 1);
		if (len > 0) {
			node[len] = '\0';
			fprintf(stderr, "zacos9-wm: rendering on %s\n", node);
		}
	}

	/* Version 6: clients follow wl_surface.preferred_buffer_scale, which we
	 * update when a panel changes the scale (prefs.c). */
	server.compositor = wlr_compositor_create(server.display, 6, server.renderer);
	wlr_subcompositor_create(server.display);
	wlr_viewporter_create(server.display);
	/* 1.25, 1.5, 1.75: programs that take it draw at exactly the scale;
	 * ZacOS's own pixel art too, each 1x pixel one or two whole screen
	 * pixels (lib/draw.c pl_snap; Qt's unsmoothed images likewise). */
	server.fractional_scale = wlr_fractional_scale_manager_v1_create(server.display, 1);
	wlr_data_device_manager_create(server.display);
	/* wl-copy and wl-paste (Screen Snapshot puts its picture on the
	 * clipboard) set and read the clipboard without a window of their own. */
	wlr_data_control_manager_v1_create(server.display);
	/* Lets `grim` capture screenshots for visual checks. */
	wlr_screencopy_manager_v1_create(server.display);

	server.output_layout = wlr_output_layout_create(server.display);
	wlr_xdg_output_manager_v1_create(server.display, server.output_layout);
	server.scene = wlr_scene_create();
	server.scene_layout = wlr_scene_attach_output_layout(
			server.scene, server.output_layout);

	/* Bottom layer: the desktop. Mac OS 8/9 uses a pattern here; until we draw
	 * our own pattern asset, a flat Platinum-era blue-violet stands in. */
	const float desk[4] = {
		0x66 / 255.0f, 0x66 / 255.0f, 0xCC / 255.0f, 1.0f,
	};
	server.desktop = wlr_scene_rect_create(&server.scene->tree, 16384, 16384, desk);
	/* Screens may sit left of or above the first one: centre the rect on the origin. */
	wlr_scene_node_set_position(&server.desktop->node, -8192, -8192);
	struct wlr_scene_tree *root = &server.scene->tree;
	server.shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND] = wlr_scene_tree_create(root);
	server.shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM] = wlr_scene_tree_create(root);
	server.view_layer = wlr_scene_tree_create(root);
	server.ontop_layer = wlr_scene_tree_create(root);
	server.popup_layer = wlr_scene_tree_create(root);
	server.shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_TOP] = wlr_scene_tree_create(root);
	server.fullscreen_layer = wlr_scene_tree_create(root);
	server.dialog_layer = wlr_scene_tree_create(root);
	server.unmanaged_layer = wlr_scene_tree_create(root);
	server.shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY] = wlr_scene_tree_create(root);
	server.overlay_layer = wlr_scene_tree_create(root);
	server.lock_layer = wlr_scene_tree_create(root);
	server.saver_layer = wlr_scene_tree_create(root);
	server.night_layer = wlr_scene_tree_create(root);
	outline_init(&server.outline, server.overlay_layer);
	tracks_init(&server);

	/* GTK3 asks for decorations through the older KDE protocol. */
	wlr_server_decoration_manager_set_default_mode(
		wlr_server_decoration_manager_create(server.display),
		WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);

	wl_list_init(&server.views);
	server.foreign_toplevel_mgr = wlr_foreign_toplevel_manager_v1_create(server.display);
	layers_init(&server);
	gtk_shell_init(&server);
	platinum_shell_init(&server);
	output_init(&server);
	snapshot_init(&server);
	xdg_init(&server);
	input_init(&server);
	access_init(&server);
	prefs_init(&server);
	lock_init(&server);
	idle_init(&server);
	xwayland_output_init(&server);

	const char *socket = wl_display_add_socket_auto(server.display);
	if (!socket) {
		wlr_backend_destroy(server.backend);
		return 1;
	}
	server.socket = socket;

	if (!wlr_backend_start(server.backend)) {
		wlr_backend_destroy(server.backend);
		wl_display_destroy(server.display);
		return 1;
	}

	/* The DRM backend creates its outputs inside start. None at all after a
	 * chosen card order means every one of them failed its first commit. */
	if (server.session && wl_list_empty(&server.outputs)) {
		render_fallback_restart();
	}
	if (server.session && server.failed_outputs > 0) {
		render_vulkan_restart();
		render_pixman_restart();
	}

	setenv("WAYLAND_DISPLAY", socket, true);
	/* After the socket and Xwayland's output global: Xwayland's own Wayland
	 * client needs both (xwayland.c). */
	xwayland_init(&server);
	/* The shutdown helper asks this process to leave; see quit_signal. */
	write_quit_pid();
	struct wl_event_loop *loop = wl_display_get_event_loop(server.display);
	wl_event_loop_add_signal(loop, SIGTERM, quit_signal, &server);
	wl_event_loop_add_signal(loop, SIGINT, quit_signal, &server);
	pl_sound_event("startup");
	prefs_write_outputs(&server);
	share_our_data();
	startup_begin(&server);
	shell_children_start(&server);
	/* Keeping screens awake for apps that ask over D-Bus: in a real session
	 * only, or a nested or test one would take the host's bus names. */
	if (server.session || getenv("ZACOS9_INHIBIT")) {
		spawn_component("ZACOS9_INHIBIT", "zacos9-inhibit", "");
	}
	/* On a live medium, open the installer automatically; on a freshly
	 * installed system (zacos9-install leaves the flag), the Setup Assistant.
	 * Not behind the login window (session/zacos9-greeter), as nobody yet. */
	if (!getenv("ZACOS9_LOGIN_WINDOW")) {
		struct stat st_live;
		if (stat("/run/live", &st_live) == 0 && S_ISDIR(st_live.st_mode)) {
			spawn("exec zacos9-installer");
		} else if (access("/var/lib/zacos9/setup-pending", F_OK) == 0) {
			spawn("exec zacos9-setup");
		}
	}
	if (startup_cmd) {
		spawn(startup_cmd);
	}

	fprintf(stderr, "zacos9-wm running (WAYLAND_DISPLAY=%s). "
		"Quit with Ctrl+Alt+Backspace or by closing its window.\n", socket);
	wl_display_run(server.display);

	remove_quit_pid();
	input_cancel_grab(&server);
	wl_display_destroy_clients(server.display);
	lock_finish(&server);
	if (server.xwayland) {
		wlr_xwayland_destroy(server.xwayland);
	}
	wlr_scene_node_destroy(&server.scene->tree.node);
	wlr_xcursor_manager_destroy(server.cursor_mgr);
	wlr_cursor_destroy(server.cursor);
	wlr_allocator_destroy(server.allocator);
	wlr_renderer_destroy(server.renderer);
	wlr_backend_destroy(server.backend);
	wl_display_destroy(server.display);
	return 0;
}
