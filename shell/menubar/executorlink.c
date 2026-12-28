/*
 * Executor 2000's menus in the menu bar.
 *
 * Executor processes connect to a Unix socket named after the Wayland
 * display and publish their Mac menu bar as a short line protocol:
 *
 *   PID <pid>
 *   B <gen>
 *   M <index> <menuID> <title>
 *   I <menuIndex> <itemNo> <submenuIndex> <flags> <key> <label>
 *   T <index>
 *   E <gen>
 *
 * Fields are tab separated; backslash escapes tab, newline, carriage return
 * and backslash.  flags bit 0 is enabled, bit 1 checked, bit 2 separator.
 * Choosing an item sends "S <menuID> <itemNo>" back, and Executor runs the
 * command through its normal Mac menu selection.
 */
#define _GNU_SOURCE 1

#include <errno.h>
#include <poll.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "menubar.h"

#define EX_MAX_CLIENTS 16
#define EX_MAX_FIELDS 12

struct ex_item {
	int item_no;
	int submenu;
	unsigned flags;
	char *key, *label;
};

struct ex_menu {
	int index, menu_id;
	char *title;
	struct ex_item *items;
	int n_items, cap_items;
};

struct ex_snapshot {
	int gen;
	struct ex_menu *menus;
	int n_menus, cap_menus;
	int *top;
	int n_top, cap_top;
};

struct ex_client {
	int fd;
	int pid;
	char *buffer;
	size_t length, capacity;
	struct ex_snapshot *snapshot, *building;
};

static int listen_fd = -1;
static uint32_t active_pid;
static struct ex_client clients[EX_MAX_CLIENTS];

static const char *socket_directory(void) {
	const char *run = getenv("XDG_RUNTIME_DIR");
	return run && *run ? run : "/tmp";
}

static bool socket_path(char *out, size_t size) {
	const char *display = getenv("WAYLAND_DISPLAY");
	if (!display || !*display) {
		display = "wayland-0";
	}
	const char *parts[] = { socket_directory(), "/zacos9-menubar-", display, ".sock" };
	if (size == 0) {
		return false;
	}
	size_t used = 0;
	for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
		for (const char *p = parts[i]; *p; p++) {
			if (used + 1 >= size) {
				out[0] = '\0';
				return false;
			}
			out[used++] = i == 2 && *p == '/' ? '_' : *p;
		}
	}
	out[used] = '\0';
	return true;
}

static void free_snapshot(struct ex_snapshot *snap) {
	if (!snap) {
		return;
	}
	for (int i = 0; i < snap->n_menus; i++) {
		free(snap->menus[i].title);
		for (int j = 0; j < snap->menus[i].n_items; j++) {
			free(snap->menus[i].items[j].key);
			free(snap->menus[i].items[j].label);
		}
		free(snap->menus[i].items);
	}
	free(snap->menus);
	free(snap->top);
	free(snap);
}

static struct ex_menu *snapshot_menu(struct ex_snapshot *snap, int index) {
	if (!snap || index < 1) {
		return NULL;
	}
	for (int i = 0; i < snap->n_menus; i++) {
		if (snap->menus[i].index == index) {
			return &snap->menus[i];
		}
	}
	return NULL;
}

static struct ex_menu *new_menu_entry(struct ex_snapshot *snap, int index) {
	for (int i = 0; i < snap->n_menus; i++) {
		if (snap->menus[i].index == index) {
			return &snap->menus[i];
		}
	}
	if (snap->n_menus == snap->cap_menus) {
		int cap = snap->cap_menus ? snap->cap_menus * 2 : 8;
		struct ex_menu *menus = realloc(snap->menus, (size_t)cap * sizeof(*menus));
		if (!menus) {
			return NULL;
		}
		snap->menus = menus;
		snap->cap_menus = cap;
	}
	struct ex_menu *menu = &snap->menus[snap->n_menus++];
	memset(menu, 0, sizeof(*menu));
	menu->index = index;
	return menu;
}

static void snapshot_add_top(struct ex_snapshot *snap, int index) {
	if (snap->n_top == snap->cap_top) {
		int cap = snap->cap_top ? snap->cap_top * 2 : 8;
		int *top = realloc(snap->top, (size_t)cap * sizeof(*top));
		if (!top) {
			return;
		}
		snap->top = top;
		snap->cap_top = cap;
	}
	snap->top[snap->n_top++] = index;
}

static char *unescape(const char *text) {
	char *out = malloc(strlen(text) + 1);
	if (!out) {
		return NULL;
	}
	char *dst = out;
	for (const char *p = text; *p; p++) {
		if (*p != '\\' || !p[1]) {
			*dst++ = *p;
			continue;
		}
		p++;
		switch (*p) {
		case 't': *dst++ = '\t'; break;
		case 'n': *dst++ = '\n'; break;
		case 'r': *dst++ = '\r'; break;
		default: *dst++ = *p; break;
		}
	}
	*dst = '\0';
	return out;
}

static struct ex_client *client_for_fd(int fd) {
	for (size_t i = 0; i < sizeof(clients) / sizeof(clients[0]); i++) {
		if (clients[i].fd == fd) {
			return &clients[i];
		}
	}
	return NULL;
}

static void drop_client(struct ex_client *client) {
	if (client->fd >= 0) {
		close(client->fd);
	}
	free(client->buffer);
	free_snapshot(client->snapshot);
	free_snapshot(client->building);
	memset(client, 0, sizeof(*client));
	client->fd = -1;
}

static bool process_line(struct ex_client *client, char *line) {
	char *fields[EX_MAX_FIELDS];
	int count = 0;
	char *p = line;
	while (count < EX_MAX_FIELDS) {
		fields[count++] = p;
		char *tab = strchr(p, '\t');
		if (!tab) {
			break;
		}
		*tab = '\0';
		p = tab + 1;
	}
	if (count == 0 || fields[0][0] == '\0') {
		return false;
	}
	switch (fields[0][0]) {
	case 'P':
		if (count >= 2) {
			client->pid = atoi(fields[1]);
		}
		return false;
	case 'B':
		free_snapshot(client->building);
		client->building = calloc(1, sizeof(*client->building));
		if (client->building && count >= 2) {
			client->building->gen = atoi(fields[1]);
		}
		return false;
	case 'M':
		if (client->building && count >= 4) {
			int index = atoi(fields[1]);
			struct ex_menu *menu = new_menu_entry(client->building, index);
			if (menu) {
				menu->menu_id = atoi(fields[2]);
				free(menu->title);
				menu->title = unescape(fields[3]);
			}
		}
		return false;
	case 'T':
		if (client->building && count >= 2) {
			snapshot_add_top(client->building, atoi(fields[1]));
		}
		return false;
	case 'I':
		if (client->building && count >= 7) {
			struct ex_menu *menu = snapshot_menu(client->building, atoi(fields[1]));
			if (!menu) {
				menu = new_menu_entry(client->building, atoi(fields[1]));
			}
			if (menu) {
				if (menu->n_items == menu->cap_items) {
					int cap = menu->cap_items ? menu->cap_items * 2 : 16;
					struct ex_item *items = realloc(menu->items,
						(size_t)cap * sizeof(*items));
					if (!items) {
						return false;
					}
					menu->items = items;
					menu->cap_items = cap;
				}
				struct ex_item *item = &menu->items[menu->n_items++];
				memset(item, 0, sizeof(*item));
				item->item_no = atoi(fields[2]);
				item->submenu = atoi(fields[3]);
				item->flags = (unsigned)strtoul(fields[4], NULL, 10);
				item->key = unescape(fields[5]);
				item->label = unescape(fields[6]);
			}
		}
		return false;
	case 'E':
		if (client->building && client->pid > 0) {
			free_snapshot(client->snapshot);
			client->snapshot = client->building;
			client->building = NULL;
			return true;
		}
		break;
	default:
		break;
	}
	return false;
}

static bool read_client(struct ex_client *client) {
	for (;;) {
		char chunk[2048];
		ssize_t n = recv(client->fd, chunk, sizeof(chunk), 0);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			return false;
		}
		if (n <= 0) {
			drop_client(client);
			return true;
		}
		if (client->length + (size_t)n + 1 > client->capacity) {
			size_t cap = client->capacity ? client->capacity * 2 : 2048;
			while (cap < client->length + (size_t)n + 1) {
				cap *= 2;
			}
			char *buffer = realloc(client->buffer, cap);
			if (!buffer) {
				return false;
			}
			client->buffer = buffer;
			client->capacity = cap;
		}
		memcpy(client->buffer + client->length, chunk, (size_t)n);
		client->length += (size_t)n;
		client->buffer[client->length] = '\0';
		bool changed = false;
		char *start = client->buffer;
		char *newline;
		while ((newline = strchr(start, '\n'))) {
			*newline = '\0';
			changed |= process_line(client, start);
			start = newline + 1;
		}
		size_t rest = (size_t)(client->buffer + client->length - start);
		memmove(client->buffer, start, rest);
		client->length = rest;
		if (changed) {
			return true;
		}
	}
}

static void accept_clients(void) {
	for (;;) {
		int fd = accept4(listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (fd < 0) {
			if (errno == EINTR) {
				continue;
			}
			return;
		}
		struct ex_client *slot = NULL;
		for (size_t i = 0; i < sizeof(clients) / sizeof(clients[0]); i++) {
			if (clients[i].fd < 0) {
				slot = &clients[i];
				break;
			}
		}
		if (!slot) {
			close(fd);
			continue;
		}
		memset(slot, 0, sizeof(*slot));
		slot->fd = fd;
	}
}

void executorlink_set_active_pid(uint32_t pid) {
	active_pid = pid;
}

int executorlink_poll_prepare(struct pollfd *fds, int max) {
	int n = 0;
	if (listen_fd >= 0 && n < max) {
		fds[n++] = (struct pollfd){ .fd = listen_fd, .events = POLLIN };
	}
	for (size_t i = 0; i < sizeof(clients) / sizeof(clients[0]) && n < max; i++) {
		if (clients[i].fd >= 0) {
			fds[n++] = (struct pollfd){ .fd = clients[i].fd, .events = POLLIN };
		}
	}
	return n;
}

bool executorlink_poll_dispatch(const struct pollfd *fds, int n) {
	bool changed = false;
	for (int i = 0; i < n; i++) {
		if (!fds[i].revents) {
			continue;
		}
		if (fds[i].fd == listen_fd) {
			if (listen_fd >= 0) {
				accept_clients();
			}
			continue;
		}
		struct ex_client *client = client_for_fd(fds[i].fd);
		if (client) {
			changed |= read_client(client);
		}
	}
	return changed;
}

static void add_items(struct mb_menu *dst, struct ex_snapshot *snap,
		struct ex_menu *menu, int pid, int depth) {
	if (!menu || depth > 16) {
		return;
	}
	for (int i = 0; i < menu->n_items; i++) {
		const struct ex_item *src = &menu->items[i];
		if (src->flags & 4) {
			menus_add_item(dst, NULL, 0, false, ACT_NONE, NULL);
			continue;
		}
		if (src->submenu > 0) {
			struct ex_menu *child = snapshot_menu(snap, src->submenu);
			if (!child) {
				continue;
			}
			struct mb_item *parent = menus_add_item(dst, src->label ? src->label : "",
				0, true, ACT_NONE, NULL);
			if (!parent) {
				continue;
			}
			parent->submenu = calloc(1, sizeof(*parent->submenu));
			if (parent->submenu) {
				add_items(parent->submenu, snap, child, pid, depth + 1);
			}
			continue;
		}
		char arg[64];
		char key = src->key && src->key[0] && !src->key[1] &&
			(unsigned char)src->key[0] >= 32 && (unsigned char)src->key[0] < 127
			? src->key[0] : 0;
		snprintf(arg, sizeof(arg), "%d:%d:%d", pid, menu->menu_id, src->item_no);
		struct mb_item *item = menus_add_item(dst, src->label ? src->label : "",
			key, (src->flags & 1) != 0, ACT_EXECUTOR_MENU, arg);
		if (item) {
			item->checked = (src->flags & 2) != 0;
		}
	}
}

static struct ex_client *active_client(void) {
	if (!active_pid) {
		return NULL;
	}
	for (size_t i = 0; i < sizeof(clients) / sizeof(clients[0]); i++) {
		if (clients[i].fd >= 0 && (uint32_t)clients[i].pid == active_pid) {
			return &clients[i];
		}
	}
	return NULL;
}

bool executorlink_add_menus(struct mb_menu *menus, int *n, int max) {
	struct ex_client *client = active_client();
	if (!client || !client->snapshot || client->snapshot->n_top == 0) {
		return false;
	}
	struct ex_snapshot *snap = client->snapshot;
	int before = *n;
	for (int i = 0; i < snap->n_top && *n < max; i++) {
		struct ex_menu *menu = snapshot_menu(snap, snap->top[i]);
		if (!menu) {
			continue;
		}
		struct mb_menu *dst = menus_new_menu(menus, n, menu->title ? menu->title : "");
		if (dst) {
			add_items(dst, snap, menu, client->pid, 0);
		}
	}
	return *n > before;
}

void executorlink_perform(const char *arg) {
	int pid = 0, menu_id = 0, item_no = 0;
	if (!arg || sscanf(arg, "%d:%d:%d", &pid, &menu_id, &item_no) != 3) {
		return;
	}
	for (size_t i = 0; i < sizeof(clients) / sizeof(clients[0]); i++) {
		if (clients[i].fd < 0 || clients[i].pid != pid) {
			continue;
		}
		char line[80];
		int len = snprintf(line, sizeof(line), "S\t%d\t%d\n", menu_id, item_no);
		if (len > 0) {
			ssize_t ignored = send(clients[i].fd, line, (size_t)len, MSG_NOSIGNAL);
			(void)ignored;
		}
		return;
	}
}

void executorlink_init(void) {
	for (size_t i = 0; i < sizeof(clients) / sizeof(clients[0]); i++) {
		clients[i].fd = -1;
	}
	if (listen_fd >= 0) {
		close(listen_fd);
		listen_fd = -1;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		return;
	}
	char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
	if (!socket_path(path, sizeof(path))) {
		close(fd);
		return;
	}
	unlink(path);
	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	memcpy(addr.sun_path, path, sizeof(addr.sun_path));
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
			chmod(path, 0600) < 0 || listen(fd, 8) < 0) {
		close(fd);
		unlink(path);
		return;
	}
	listen_fd = fd;
}
