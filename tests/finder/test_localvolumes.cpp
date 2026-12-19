#include <gio/gio.h>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <cassert>
#include <functional>

#include "localvolumes.h"
#include "netvolumes.h"

std::vector<NetVolume> netVolumes() { return {}; }

/* The test has no real optical device; every test volume is a disc. */
MediaKind mediaKindForDevice(const QString &, QString *backingImage) {
	if (backingImage) {
		backingImage->clear();
	}
	return MediaKind::OpticalAudio;
}

struct TestVolume {
	GObject parent;
	bool ready, mounted, fail;
	int attempts;
};
struct TestVolumeClass { GObjectClass parent; };
static void volumeInterface(GVolumeIface *iface);
G_DEFINE_TYPE_WITH_CODE(TestVolume, test_volume, G_TYPE_OBJECT,
	G_IMPLEMENT_INTERFACE(G_TYPE_VOLUME, volumeInterface))
static void test_volume_init(TestVolume *) {}
static void test_volume_class_init(TestVolumeClass *) {}

static void volumeInterface(GVolumeIface *iface) {
	iface->get_name = [](GVolume *) { return g_strdup("Test USB"); };
	iface->get_identifier = [](GVolume *, const char *kind) -> char * {
		return g_strcmp0(kind, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE) == 0
			? g_strdup("/dev/sdz1") : nullptr;
	};
	iface->can_mount = [](GVolume *volume) -> gboolean {
		return reinterpret_cast<TestVolume *>(volume)->ready;
	};
	iface->get_mount = [](GVolume *) -> GMount * { return nullptr; };
	/* No drive: a volume without one counts as removable (mountIfNeeded). */
	iface->get_drive = [](GVolume *) -> GDrive * { return nullptr; };
	iface->mount_fn = [](GVolume *volume, GMountMountFlags, GMountOperation *,
			GCancellable *cancel, GAsyncReadyCallback callback, gpointer data) {
		auto *test = reinterpret_cast<TestVolume *>(volume);
		++test->attempts;
		GTask *task = g_task_new(volume, cancel, callback, data);
		g_idle_add([](gpointer value) -> gboolean {
			auto *task = G_TASK(value);
			auto *volume = reinterpret_cast<TestVolume *>(g_task_get_source_object(task));
			if (volume->fail) {
				g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "Test unreadable disk");
			} else {
				volume->mounted = true;
				g_task_return_boolean(task, TRUE);
			}
			g_object_unref(task);
			return G_SOURCE_REMOVE;
		}, task);
	};
	iface->mount_finish = [](GVolume *, GAsyncResult *result, GError **error) -> gboolean {
		return g_task_propagate_boolean(G_TASK(result), error);
	};
}

struct TestMonitor { GVolumeMonitor parent; };
struct TestMonitorClass { GVolumeMonitorClass parent; };
static TestVolume *volume;
static TestMonitor *monitor;
G_DEFINE_TYPE(TestMonitor, test_monitor, G_TYPE_VOLUME_MONITOR)
static void test_monitor_init(TestMonitor *) {}
static void test_monitor_class_init(TestMonitorClass *type) {
	auto *klass = G_VOLUME_MONITOR_CLASS(type);
	klass->get_volumes = [](GVolumeMonitor *) -> GList * {
		return g_list_append(nullptr, g_object_ref(volume));
	};
	klass->get_mounts = [](GVolumeMonitor *) -> GList * { return nullptr; };
}

/* Override discovery only in this test executable: no real storage is touched. */
extern "C" GVolumeMonitor *g_volume_monitor_get(void) {
	return G_VOLUME_MONITOR(g_object_ref(monitor));
}

static bool waitFor(const std::function<bool()> &ready, int ms = 2000) {
	QElapsedTimer elapsed;
	elapsed.start();
	while (!ready() && elapsed.elapsed() < ms) {
		QCoreApplication::processEvents();
		QThread::msleep(5);
	}
	return ready();
}

int main(int argc, char **argv) {
	qputenv("QT_NO_GLIB", "1");
	qputenv("XDG_CURRENT_DESKTOP", "ZacOS9");
	QCoreApplication app(argc, argv);
	const QString container = "/run/media/zacos9-mac/1001/8-18";
	const QByteArray record = R"({"device":"/dev/sdb2","volumes":[
		{"name":"Chromasystem SSD","path":"/run/media/zacos9-mac/1001/8-18/4"},
		{"name":"Chromasystem SSD - Data","path":"/run/media/zacos9-mac/1001/8-18/6"},
		{"name":"Unmounted","path":"/run/media/zacos9-mac/1001/8-18/9"},
		{"name":"Foreign","path":"/media/foreign"}]})";
	const auto named = localVolumeMacNames(record, container,
		{ container + "/4", container + "/6", "/media/foreign" });
	assert(named.size() == 2);
	assert(named[0].name == "Chromasystem SSD" && named[0].path == container + "/4");
	assert(named[1].name == "Chromasystem SSD - Data" && named[1].path == container + "/6");
	assert(named[0].macDevice == "/dev/sdb2" && named[0].ejectable);
	const QByteArray single = R"({"device":"/dev/sdb2",
		"path":"/run/media/zacos9-mac/1001/8-18",
		"paths":["/run/media/zacos9-mac/1001/8-18"],
		"name":"National Parks of America"})";
	const auto singleNamed = localVolumeMacNames(single, container, { container });
	assert(singleNamed.size() == 1);
	assert(singleNamed[0].name == "National Parks of America" &&
		singleNamed[0].path == container && singleNamed[0].macDevice == "/dev/sdb2");
	assert(localVolumeMacNames(single, container, {}).empty());
	assert(localVolumeMacRomanLabel(QString("HyperAtlas") + QChar(0x00AA) + " World")
		== QString("HyperAtlas") + QChar(0x2122) + " World");
	assert(localVolumeMacRomanLabel(QString("Caf") + QChar(0x008E))
		== QString("Caf") + QChar(0x00E9));
	assert(localVolumeMacRomanLabel("Plain ASCII") == "Plain ASCII");
	/* An installed ZacOS 9 disk is recognized by its own marker, and only
	 * when dpkg confirms the package. */
	{
		QTemporaryDir disk;
		assert(disk.isValid());
		const auto write = [&](const QString &relative, const QByteArray &body) {
			const QString path = disk.path() + relative;
			QDir().mkpath(QFileInfo(path).absolutePath());
			QFile file(path);
			assert(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			file.write(body);
		};
		write("/etc/zacos9/disk-name", "External HD\n");
		write("/var/lib/dpkg/status",
			"Package: other\nStatus: install ok installed\nVersion: 1\n\n"
			"Package: zacos9\nStatus: install ok installed\nVersion: 0.1.70\n\n");
		QString name, version;
		assert(localVolumeZacosInfo(disk.path(), &name, &version));
		assert(name == "External HD" && version == "0.1.70");
		write("/var/lib/dpkg/status",
			"Package: zacos9\nStatus: deinstall ok config-files\nVersion: 0.1.70\n\n");
		assert(!localVolumeZacosInfo(disk.path()));
		write("/var/lib/dpkg/status", "Package: zacos9\nVersion: 0.1.70\n\n");
		assert(!localVolumeZacosInfo(disk.path()));
	}
	assert(localVolumePathShown("/run/media/adam/Untitled"));
	assert(localVolumePathShown("/media/adam/Untitled"));
	assert(localVolumePathShown("/runner/files"));
	assert(!localVolumePathShown("/home/adam"));
	assert(!localVolumePathShown("/home"));
	assert(!localVolumePathShown("/"));
	assert(!localVolumePathShown("/run/user/1000/gvfs"));
	assert(!localVolumePathShown("/proc"));
	assert(!localVolumePathShown("/sys/devices"));
	assert(!localVolumePathShown("/dev"));
	assert(!localVolumePathShown("/snap/app"));
	volume = static_cast<TestVolume *>(g_object_new(test_volume_get_type(), nullptr));
	monitor = static_cast<TestMonitor *>(g_object_new(test_monitor_get_type(), nullptr));
	/* An unmounted optical volume is still listed for the desktop. */
	const std::vector<LocalVolume> media = localVolumes();
	const auto found = std::find_if(media.begin(), media.end(),
		[](const LocalVolume &volume) { return volume.device == "/dev/sdz1"; });
	assert(found != media.end());
	assert(found->path == "media:/dev/sdz1");
	assert(!found->mounted);
	assert(found->kind == MediaKind::OpticalAudio);
	/* A block-device mount GIO doesn't know (an /etc/fstab data disk)
	 * still reaches the desktop. This machine's data disk is one; on a
	 * machine with no extra mounts the loop has nothing to check. */
	for (const QStorageInfo &storage : QStorageInfo::mountedVolumes()) {
		const QString path = QDir::cleanPath(storage.rootPath());
		const QString device = storage.device();
		if (!storage.isValid() || !storage.isReady() || !QFileInfo(path).isDir() ||
				!localVolumePathShown(path) || !device.startsWith("/dev/") ||
				path == "/boot" || path.startsWith("/boot/") ||
				storage.fileSystemType() == "squashfs") {
			continue;
		}
		const auto mountedStorage = std::find_if(media.begin(), media.end(),
			[&path](const LocalVolume &volume) { return volume.path == path; });
		assert(mountedStorage != media.end());
		assert(mountedStorage->mounted && mountedStorage->mediaPresent);
	}
	int failures = 0, refreshes = 0;
	localVolumesOnChange([&] { ++refreshes; });
	localVolumesOnMountFailed([&](const QString &path) {
		assert(path == "/dev/sdz1");
		++failures;
	});
	localVolumesMountAll();
	assert(volume->attempts == 0);
	g_signal_emit_by_name(monitor, "volume-added", volume);
	assert(volume->attempts == 0);
	volume->ready = true;
	g_signal_emit_by_name(monitor, "volume-changed", volume);
	g_signal_emit_by_name(monitor, "volume-changed", volume);
	assert(volume->attempts == 1);
	assert(waitFor([] { return volume->mounted; }));
	/* Volume-added/changed also refresh the desktop (an audio CD or blank
	 * disc has no mount to announce it), and the successful mount does
	 * once more. */
	assert(waitFor([&] { return refreshes >= 2; }));
	g_signal_emit_by_name(monitor, "volume-changed", volume);
	assert(volume->attempts == 1);
	g_signal_emit_by_name(monitor, "volume-removed", volume);
	volume->mounted = false;
	volume->fail = true;
	g_signal_emit_by_name(monitor, "volume-added", volume);
	/* A failure is tried once more a moment later, then read-only through
	 * UDisks, which knows no /dev/sdz1: only then is it reported. */
	assert(waitFor([] { return volume->attempts == 2; }) && failures == 0);
	assert(waitFor([] { return volume->attempts == 3; }, 5000));
	assert(waitFor([&] { return failures == 1; }, 5000));
	g_signal_emit_by_name(monitor, "volume-changed", volume);
	assert(volume->attempts == 3);
	g_signal_emit_by_name(monitor, "volume-removed", volume);
	volume->fail = false;
	localVolumeInhibitMount("/dev/sdz", true);
	g_signal_emit_by_name(monitor, "volume-added", volume);
	localVolumeMountDevice("/dev/sdz");
	assert(volume->attempts == 3);
	localVolumeInhibitMount("/dev/sdz", false);
	assert(waitFor([] { return volume->mounted; }));
	assert(volume->attempts == 4);
	return 0;
}
