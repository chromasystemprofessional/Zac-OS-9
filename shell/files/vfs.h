#pragma once

#include <QString>
#include <QStringList>
#include <functional>
#include <memory>
#include <vector>

#include "icons.h"
#include "items.h"

/*
 * The Macintosh view of this computer.
 *
 * The Finder shows a startup disk holding a System Folder, Applications
 * and Documents, instead of Debian's Unix hierarchy. Nothing on disk is
 * moved, renamed or hidden to achieve it: this is a model the Finder
 * draws from, and /usr, /etc and the rest are untouched and still
 * reachable (see vfsUnixVolumeShown).
 *
 * Virtual paths look like "vfs:/system-folder/fonts". They name nodes by
 * a stable id, never by display name, so renaming an item keeps its
 * window, its icon's place and its remembered layout. Ids also survive
 * package upgrades, because an application's id is its desktop file ID.
 *
 * A node either holds children of its own (curated or generated) or
 * stands for a real directory. Opening one that stands for a real
 * directory opens that directory, and from there everything is an
 * ordinary file: the virtual layer is only as deep as the curated part.
 */

enum class VKind {
	Volume,     /* the startup disk itself */
	ExternalVolume, /* a mounted ZacOS 9 disk, shown as a read-only disk */
	Folder,     /* a curated folder; children come from the registry */
	Backed,     /* stands for a real directory */
	Apps,       /* generated: the installed applications */
	Panels,     /* generated: ZacOS 9's control panels */
	PanelsDisabled, /* generated: the control panels the user turned off */
	CollarModules,     /* generated: The Collar's modules */
	CollarModulesDisabled, /* generated: The Collar's modules the user turned off */
	HelpBooks,     /* generated: the Help Center's books */
	Voices,        /* generated: speech-dispatcher's voices */
	KeyboardLayouts, /* generated: X keyboard layouts */
	Keychains,     /* generated: Secret Service keychains */
	AppFolder,  /* generated: one application's folder */
	Launcher,   /* generated: starts an application or a control panel */
	Unix,       /* the real filesystem root, for inspecting Debian */
	Resource,   /* lazily generated, provider-backed read-only information */
	Fonts,      /* installed font faces, backed by Fontconfig */
	Font,       /* one face; several may share an installation file */
};

struct VNode {
	QString id;      /* stable and unique; '/' separates it from its parent */
	QString name;    /* what the Finder shows */
	VKind kind = VKind::Folder;
	QString backing; /* Backed: the real directory it stands for */
	pl_icon_kind icon = PL_ICON_FOLDER;
	bool visible = true;
	bool user = false; /* made by the user on the startup disk */
	bool readOnly = false; /* an external ZacOS 9 disk: presentation only */
	QString externalMount, externalVolumeName, externalVersion;
	int order = 0;   /* ties in the Finder's by-name order */
	/* Apps: keep only these XDG categories (empty means all), then drop
	 * anything in `excludeCategories`. */
	QStringList categories, excludeCategories;
	/* Launcher: an application's desktop file ID, and its Desktop Action
	 * if this is one; or a program of ours to run, with its arguments. */
	QString appId, actionId, program;
	QStringList args;
	/* A control panel's desktop entry ID, for turning it off and on. */
	QString panelId;
	/* Resource: a fixed provider id and provider-generated item key.
	 * These are never source paths or commands from the registry. */
	QString resourceProvider, resourceKey;
	bool resourceDirectory = false;
	QStringList resourceMetadata;
	QString builtinAction;
	int fontFaceIndex = 0;

	QString parentId() const {
		const int slash = id.lastIndexOf('/');
		return slash < 0 ? QString() : id.left(slash);
	}
};

/* Virtual paths. "vfs:/" is the startup disk. */
bool vfsIsVirtual(const QString &path);
QString vfsRoot();
QString vfsPathFor(const QString &id);
QString vfsIdOf(const QString &path);

/* The node at `path`, or nullptr if there isn't one. */
const VNode *vfsNode(const QString &path);
/* `path`'s children as Finder items, in the Finder's by-name order. */
std::vector<std::unique_ptr<Item>> vfsList(const QString &path);
/* What `path` shows when opened: a real directory for a Backed node (it
 * is created if missing), else empty, meaning a virtual window. */
QString vfsOpensAs(const QString &path);
/* The name the Finder shows for a virtual path. */
QString vfsName(const QString &path);
QString vfsShownName(const QString &path);
/* Starts the application or control panel a Launcher node names. */
bool vfsLaunch(const QString &path);
/* The real file or directory this item stands for, for Get Info: a
 * Backed node's directory, or an application's desktop entry. Empty for
 * the curated and generated folders, which stand for nothing on disk. */
QString vfsRealCounterpart(const QString &path);
/* Where a read-only virtual folder keeps the user's aliases: a real
 * directory under the user's data, or empty when the folder can't hold
 * them. The folder's own contents stay read-only; vfsList shows these
 * aliases with them. */
QString vfsAliasDirectory(const QString &path);
/* The aliases in that overlay changed: reload the virtual views. */
void vfsAliasesChanged();
/* The other way: the Macintosh view's node that stands for this real
 * folder (Home for $HOME, say), or empty. */
QString vfsPathBacking(const QString &directory);
/* Safe resource access: only generated aliases from the fixed providers
 * may return a source path. Metadata-only resources have no counterpart. */
bool vfsResourceOpenPath(const QString &path, QString *sourcePath);
bool vfsResourceDetails(const QString &path, QStringList *details,
		QString *kind = nullptr, QString *location = nullptr,
		QString *source = nullptr, QString *access = nullptr);
QString vfsBuiltinAction(const QString &path);

/* Folders of the user's own on the startup disk (New Folder in its window).
 * Each stands for a real directory, so it holds files like any folder.
 * vfsNewFolder returns its path ("" on failure). A user folder is thrown
 * away with vfsDeleteUserFolder, which refuses one that isn't empty. */
QString vfsNewFolder();
bool vfsIsUserFolder(const QString &path);
bool vfsDeleteUserFolder(const QString &path);

/* Renames and labels on virtual items are metadata: they are kept in the
 * registry, so they outlast package upgrades and reboots. Both return
 * false when the item can't carry them. */
bool vfsRename(const QString &path, const QString &newName);
/* Does a sibling of `path` already show this name? The Finder won't let
 * two items in one folder share a name. */
bool vfsNameTaken(const QString &path, const QString &name);
int vfsLabel(const QString &path);
bool vfsSetLabel(const QString &path, int label);

/* What the Finder will allow. Curated folders and package-managed
 * applications can be renamed but never moved, copied or thrown away,
 * so no Finder gesture can damage what a package owns. */
bool vfsCanRename(const QString &path);
bool vfsCanDelete(const QString &path);
/* Is `path` an application's folder in Applications (or Utilities)? The
 * only virtual item the Trash gesture does anything to. */
bool vfsIsAppFolder(const QString &path);
/* Removes an application's folder from the Finder: metadata only, kept
 * in the registry like a rename. The package is never touched, nothing
 * is uninstalled, and the application comes back as soon as the
 * registry's override is cleared (vfsShowAllHidden) or edited by hand. */
bool vfsHideApplication(const QString &path);
/* Brings back every application hidden this way. */
void vfsShowAllHidden();
/* Can items be dropped into this virtual folder? A Backed one, Fonts,
 * Applications (where a dropped install file is installed), Startup Items
 * (where a dropped application is set to open at login), Sounds (where a
 * dropped recording becomes an alert sound), the System Folder itself
 * (theme files are routed to Theme Files) and the two Control Panels and
 * Extensions folders (which turn an item on or off). */
bool vfsAcceptsDrops(const QString &path);
/* The System Folder itself: drops onto it are routed (theme files go to
 * Appearance > Theme Files with Mac OS 9's message). */
bool vfsIsSystemFolder(const QString &path);
/* Startup Items: the folder itself, the desktop-file ID one of its items
 * stands for ("" for anything else), and where the folder is. */
bool vfsIsStartupItems(const QString &path);
QString vfsStartupItemId(const QString &path);
QString vfsStartupItemsPath();
/* Is this the Applications folder? */
bool vfsIsApplications(const QString &path);
/* Control Panels, and the (Disabled) folder the ones turned off go to. */
bool vfsIsControlPanels(const QString &path);
bool vfsIsControlPanelsDisabled(const QString &path);
/* The desktop entry a control panel item stands for ("" for anything else):
 * "zacos9-mouse.desktop". */
QString vfsPanelId(const QString &path);
bool vfsIsCollarModules(const QString &path);
bool vfsIsCollarModulesDisabled(const QString &path);
QString vfsCollarModuleId(const QString &path);
/* Extensions, and the (Disabled) folder the ones turned off go to. */
bool vfsIsExtensions(const QString &path);
bool vfsIsExtensionsDisabled(const QString &path);
/* The catalog key an extension item stands for ("" for anything else):
 * "bluetooth". */
QString vfsModuleKey(const QString &path);
/* The Sounds folder, or its User collection: where an alert sound dragged
 * in is installed. */
bool vfsIsSounds(const QString &path);
bool vfsIsFonts(const QString &path);
QString vfsFontFile(const QString &path);
void vfsFontsChanged();

/* The real filesystem, shown as a second disk for inspecting Debian.
 * Off by default, so the Finder's ordinary views never show Unix. */
bool vfsUnixVolumeShown();
void vfsSetUnixVolumeShown(bool shown);
/* The startup disk's name and icon, for the desktop. */
QString vfsVolumeName();

/* Mounted ZacOS 9 disks shown with the same Applications / System Folder /
 * Home layout as the startup disk, read-only. The desktop registers what it
 * finds; vfsZacosVolumeRoot returns the synthetic root path, or empty. */
struct VfsZacosVolume {
	QString mountPath, name, version;
};
void vfsSetZacosVolumes(const std::vector<VfsZacosVolume> &volumes);
QString vfsZacosVolumeRoot(const QString &mountPath);
bool vfsIsZacosVolumeRoot(const QString &path);

/* Re-read the registry and the installed applications. */
void vfsRefresh();
/* Call `f` when the virtual hierarchy changes (an application was
 * installed or removed, or the registry was edited). Returns a token:
 * pass it to vfsOffChange() before the receiver goes away. */
int vfsOnChange(std::function<void()> f);
void vfsOffChange(int token);
/* Where the registry lives; it is created with the default mapping the
 * first time the Finder runs. */
QString vfsRegistryPath();
