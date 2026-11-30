#include "store.h"

#include <QCloseEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QWheelEvent>
#include <QPainter>
#include <QImageReader>
#include <algorithm>

#include "alert.h"
#include "appdb.h"
#include "pixels.h"
#include "settings.h"
#include "tr.h"

static constexpr int W = 620, H = 400;
static constexpr int MARGIN = 10;
static constexpr uint32_t FACE = GRAY(0xD), PANE = GRAY(0xE);
static constexpr int CAT_W = 155;
static constexpr int GAP = 10;
static constexpr int DETAIL_H = 150;
static constexpr int LIST_BOTTOM = H - MARGIN - DETAIL_H - GAP;
static constexpr int ICON_SIZE = 32;
static constexpr int SWEEP_MS = 30; /* the busy sweep's frame interval */
static constexpr int STYLE_BTN_W = 150; /* the preset button, beside Install/Remove */

/* The real icon of an installed item, matched by the package dpkg says
 * it is (see appdb.h's AppEntry::origin): empty if it isn't installed,
 * has no GUI entry of its own, or nothing resolved. Never looked up for
 * an item that isn't installed: nothing on disk to find it from yet. */
static std::vector<uint32_t> installedIcon(const StoreItem &item) {
	if (item.packages.isEmpty()) {
		return {};
	}
	const QString origin = (item.source == "flathub" ? "flatpak:" : "dpkg:") + item.packages.first();
	for (const AppEntry &app : appList()) {
		if (app.origin == origin && !app.icon32.empty()) {
			return app.icon32;
		}
	}
	return {};
}

StoreWindow::StoreWindow() {
	setWindowTitle(tr9("Software"));
	setFixedSize(W, H);

	m_categories = storeCategories();
	if (!m_categories.contains("Extras")) {
		m_categories << "Extras";
	}
	m_allItems = storeItems();
	for (const StoreItem &item : m_allItems) {
		if (item.source == "extra") {
			m_shippedExtras.push_back(item);
		}
	}
	m_categories << "All Applications" << "Flathub" << "Additional Sources";
	m_categoryList.frame = QRect(MARGIN, 64, CAT_W, LIST_BOTTOM - 64);
	m_itemList.frame =
		QRect(MARGIN + CAT_W + GAP, 64, W - MARGIN - (MARGIN + CAT_W + GAP), LIST_BOTTOM - 64);
	m_search.rect = QRect(70, MARGIN, W - 80 - MARGIN, PL_EDIT_H);
	m_search.edited = [this] { if (!m_busy) { filterItems(); } };
	m_host.edits = { &m_search };
	m_includeFlathub = PanelCheckbox("Include Flathub applications", QPoint(MARGIN, 38));
	char include[16];
	m_includeFlathub.on = !pl_setting("store-include-flathub", include, sizeof(include)) ||
		QString::fromUtf8(include) == "1";
	m_includeFlathub.toggled = [this](bool on) { includeFlathub(on); };
	m_host.checks = { &m_includeFlathub };
	m_categoryList.setItems(m_categories);
	m_categoryList.picked = [this](int row) { selectCategory(row); };
	m_itemList.picked = [this](int row) { selectItem(row); };

	m_actionButton = PanelButton("Install", QRect(W - MARGIN - 90, H - MARGIN - 20, 90, 20));
	m_actionButton.clicked = [this] { act(); };
	m_styleButton = PanelButton("Preset", QRect(W - MARGIN - 90 - 8 - STYLE_BTN_W, H - MARGIN - 20,
		STYLE_BTN_W, 20));
	m_styleButton.clicked = [this] { actStyle(); };
	m_sourceButton = PanelButton("Enable Flathub", QRect(MARGIN + CAT_W + GAP, 152, 155, 20));
	m_sourceButton.clicked = [this] { configureSource(); };
	m_refreshButton = PanelButton("Refresh", QRect(W - MARGIN - 90, 152, 90, 20));
	m_refreshButton.clicked = [this] {
		bool ok;
		QString error;
		m_flathubEnabled = flathubEnabled(&ok, &error);
		if (!ok) {
			m_status = error;
			update();
			return;
		}
		m_flathubLoaded = false;
		m_debianLoaded = false;
		loadSource("debian");
	};
	m_host.buttons = { &m_actionButton };

	m_sweep.setInterval(SWEEP_MS);
	m_sweep.callOnTimeout([this] {
		m_sweepPos += 0.03;
		if (m_sweepPos > 1.3) {
			m_sweepPos = -0.3;
		}
		update();
	});
	m_catalogTimeout.setSingleShot(true);
	m_catalogTimeout.setInterval(120000);
	m_catalogTimeout.callOnTimeout([this] {
		m_catalogTimedOut = true;
		m_catalog.kill();
	});
	connect(&m_catalog, &QProcess::finished, this, [this] { finishCatalog(); });
	connect(&m_catalog, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
		if (error == QProcess::FailedToStart) {
			finishCatalog();
		}
	});

	if (m_categories.isEmpty() || m_allItems.empty()) {
		m_status = "The software catalog could not be read.";
		m_actionButton.enabled = false;
	} else {
		m_categoryList.select(0, true); /* "Featured" */
	}
}

void StoreWindow::selectCategory(int row) {
	if (m_busy) {
		return;
	}
	if (row < 0 || row >= m_categories.size()) {
		return;
	}
	if (m_categories[row] == "Extras") {
		loadExtrasCatalog();
	}
	m_status.clear();
	m_host.buttons = sourcesPage() ? std::vector<PanelButton *>{ &m_sourceButton, &m_refreshButton }
		: std::vector<PanelButton *>{ &m_actionButton };
	if (sourcesPage() || m_categories[row] == "Flathub" || m_includeFlathub.on) {
		bool ok;
		QString error;
		m_flathubEnabled = flathubEnabled(&ok, &error);
		m_sourceButton.label = std::make_unique<Text>(
			m_flathubEnabled ? "Disable Flathub" : "Enable Flathub", 147, PL_FONT_SYSTEM);
		if (!ok) {
			filterItems();
			m_status = error;
			update();
			return;
		}
	}
	filterItems();
	if (m_categories[row] == "All Applications" && !m_debianLoaded) {
		loadSource("debian");
	} else if (m_categories[row] == "Flathub") {
		if (!m_flathubEnabled) {
			m_status = "Enable Flathub in Additional Sources to browse its applications.";
		} else if (!m_flathubLoaded) {
			loadSource("flathub");
		}
	} else if (!sourcesPage() && m_categories[row] != "Featured" && m_includeFlathub.on &&
			m_flathubEnabled && !m_flathubLoaded) {
		/* Featured is the curated catalog only, so it never waits on Flathub. */
		loadSource("flathub");
	}
	update();
}

void StoreWindow::includeFlathub(bool on) {
	if (!pl_setting_set("store-include-flathub", on ? "1" : "0")) {
		m_includeFlathub.on = !on;
		m_status = "Unable to save the Flathub browsing preference.";
		qWarning().noquote() << m_status;
		update();
		return;
	}
	selectCategory(m_categoryList.state.selected);
}

bool StoreWindow::sourcesPage() const {
	return m_categoryList.state.selected >= 0 &&
		m_categories.value(m_categoryList.state.selected) == "Additional Sources";
}

void StoreWindow::filterItems(const QString &selectId) {
	m_shown.clear();
	const QString category = m_categories.value(m_categoryList.state.selected);
	const QString query = m_search.text.trimmed();
	for (const StoreItem &item : m_allItems) {
		const bool visibleSource = item.source != "flathub" ||
			(m_flathubEnabled && (m_includeFlathub.on || category == "Flathub"));
		const bool inCategory = visibleSource && (category == "All Applications" ? true
			: category == "Flathub" ? item.source == "flathub" && m_flathubEnabled
			: category == "Featured" ? item.featured : item.category == category);
		if (inCategory && (query.isEmpty() || item.name.contains(query, Qt::CaseInsensitive) ||
				item.blurb.contains(query, Qt::CaseInsensitive) ||
				item.packages.join(' ').contains(query, Qt::CaseInsensitive))) {
			m_shown.push_back(&item);
		}
	}
	QStringList names;
	int keep = -1;
	for (size_t i = 0; i < m_shown.size(); i++) {
		names << m_shown[i]->name;
		if (!selectId.isEmpty() && m_shown[i]->id == selectId) {
			keep = static_cast<int>(i);
		}
	}
	m_itemList.setItems(names);
	if (!m_shown.empty()) {
		m_itemList.select(keep >= 0 ? keep : 0, true);
	} else {
		m_itemList.state.selected = -1;
		m_actionButton.enabled = false;
	}
	update();
}

/* The first visit to Extras shows the cached list at once and asks the
 * extras repository for a newer one in the background. A failed fetch
 * leaves the cache and the shipped list as they are. */
void StoreWindow::loadExtrasCatalog() {
	if (!m_extrasCacheLoaded) {
		m_extrasCacheLoaded = true;
		const QByteArray cached = readExtrasCatalogCache();
		if (!cached.isEmpty()) {
			std::vector<StoreItem> items;
			QString error;
			if (parseExtrasCatalog(cached, &items, &error)) {
				mergeExtras(items);
			} else {
				qWarning().noquote() << error;
			}
		}
	}
	if (m_extrasStarted) {
		return;
	}
	m_extrasStarted = true;
	QNetworkRequest request{ QUrl(extrasCatalogUrl()) };
	request.setRawHeader("Accept", "application/json");
	request.setRawHeader("User-Agent", "zacos9-store");
	request.setTransferTimeout(15000);
	QNetworkReply *reply = m_network.get(request);
	connect(reply, &QNetworkReply::finished, this, [this, reply] {
		m_extrasFetched = true;
		if (reply->error() == QNetworkReply::NoError) {
			const QByteArray json = reply->readAll();
			std::vector<StoreItem> items;
			QString error;
			if (parseExtrasCatalog(json, &items, &error)) {
				if (!writeExtrasCatalogCache(json)) {
					qWarning() << "The extras catalog couldn't be cached.";
				}
				mergeExtras(items);
			} else {
				qWarning().noquote() << error;
			}
		} else {
			qWarning() << "The extras catalog couldn't be read:" << reply->errorString();
		}
		reply->deleteLater();
	});
}

/* Rebuilds the extras from the shipped list and the remote catalog: a
 * remote row replaces the shipped one with the same id or extra name,
 * and rows only found remotely are added after it. Non-extra items are
 * untouched; a remote row that would collide with one is ignored. */
void StoreWindow::mergeExtras(const std::vector<StoreItem> &items) {
	const QString selected = currentItem() ? currentItem()->id : QString();
	std::vector<StoreItem> merged;
	merged.reserve(m_allItems.size() + items.size());
	for (const StoreItem &item : m_allItems) {
		if (item.source != "extra") {
			merged.push_back(item);
		}
	}
	std::vector<bool> used(items.size(), false);
	for (const StoreItem &shipped : m_shippedExtras) {
		size_t remote = items.size();
		for (size_t i = 0; i < items.size(); i++) {
			if (!used[i] && (items[i].id == shipped.id || items[i].extra == shipped.extra)) {
				remote = i;
				break;
			}
		}
		if (remote < items.size()) {
			merged.push_back(items[remote]);
			used[remote] = true;
		} else {
			merged.push_back(shipped);
		}
	}
	for (size_t i = 0; i < items.size(); i++) {
		if (used[i]) {
			continue;
		}
		const StoreItem &item = items[i];
		const bool collision = std::any_of(merged.begin(), merged.end(),
			[&item](const StoreItem &other) {
				return other.id == item.id ||
					(other.source != "extra" && other.packages.contains(item.packages.first()));
			});
		if (!collision) {
			merged.push_back(item);
		}
	}
	m_allItems = std::move(merged);
	filterItems(selected);
}

void StoreWindow::loadSource(const QString &source) {
	if (m_busy) {
		return;
	}
	m_loadingSource = source;
	m_busy = true;
	m_search.enabled = false;
	m_includeFlathub.enabled = false;
	m_sourceButton.enabled = m_refreshButton.enabled = m_actionButton.enabled = false;
	m_catalogTimedOut = false;
	m_status = "Loading " + (source == "debian" ? QString("Debian applications") : QString("Flathub")) + "...";
	m_sweep.start();
	m_catalog.start(softwareCatalogHelper(), { source });
	m_catalogTimeout.start();
	update();
}

void StoreWindow::finishCatalog() {
	m_catalogTimeout.stop();
	m_sweep.stop();
	m_busy = false;
	m_search.enabled = true;
	m_includeFlathub.enabled = true;
	m_sourceButton.enabled = m_refreshButton.enabled = true;
	QString error;
	std::vector<StoreItem> discovered;
	const bool ok = !m_catalogTimedOut && m_catalog.error() != QProcess::FailedToStart &&
		m_catalog.exitStatus() == QProcess::NormalExit && m_catalog.exitCode() == 0;
	if (!ok) {
		error = m_catalogTimedOut ? "Software discovery timed out."
			: m_catalog.error() == QProcess::FailedToStart ? m_catalog.errorString()
			: QString::fromUtf8(m_catalog.readAllStandardError()).trimmed();
		if (error.isEmpty()) {
			error = "Software discovery failed.";
		}
	} else if (parseSoftwareCatalog(m_catalog.readAllStandardOutput(), m_loadingSource, &discovered, &error)) {
		m_shown.clear();
		m_allItems.erase(std::remove_if(m_allItems.begin(), m_allItems.end(),
			[this](const StoreItem &item) {
				return item.source == m_loadingSource &&
					(item.source == "flathub" || item.category.isEmpty());
			}), m_allItems.end());
		for (StoreItem &item : discovered) {
			const bool duplicate = std::any_of(m_allItems.begin(), m_allItems.end(),
				[&item](const StoreItem &existing) {
					return existing.source == item.source && existing.packages == item.packages;
				});
			if (!duplicate) {
				m_allItems.push_back(std::move(item));
			}
		}
		if (m_loadingSource == "debian") {
			m_debianLoaded = true;
		} else {
			m_flathubLoaded = true;
		}
	}
	filterItems();
	m_status = error;
	if (!error.isEmpty()) {
		qWarning().noquote() << error;
	} else if (discovered.empty()) {
		m_status = "No desktop applications found. Refresh package metadata in Software Update.";
	}
	if (error.isEmpty() && m_loadingSource == "debian" && m_flathubEnabled &&
			!m_flathubLoaded && (m_includeFlathub.on || sourcesPage())) {
		loadSource("flathub");
	}
	update();
}

void StoreWindow::configureSource() {
	if (m_busy) {
		return;
	}
	const bool enabling = !m_flathubEnabled;
	if (!Alert::ask(enabling
			? "Enable Flathub for your account? This downloads metadata from flathub.org. "
			  "Applications are installed separately from Debian packages."
			: "Disable Flathub browsing and updates? Installed applications and their data are kept.",
			enabling ? "Enable" : "Disable", "Cancel")) {
		return;
	}
	m_busy = true;
	m_status = enabling ? "Enabling Flathub..." : "Disabling Flathub...";
	update();
	bool ok = false;
	QString error;
	if (enabling) {
		runFlatpak({ "remote-add", "--if-not-exists", "--from", "flathub",
			"https://dl.flathub.org/repo/flathub.flatpakrepo" }, &ok, &error);
		if (ok) {
			runFlatpak({ "remote-modify", "--enable", "flathub" }, &ok, &error);
		}
	} else {
		runFlatpak({ "remote-modify", "--disable", "flathub" }, &ok, &error);
	}
	m_busy = false;
	m_flathubLoaded = false;
	if (ok) {
		selectCategory(m_categoryList.state.selected);
	} else {
		m_status = error;
		update();
	}
}

const StoreItem *StoreWindow::currentItem() const {
	const int row = m_itemList.state.selected;
	return row >= 0 && row < static_cast<int>(m_shown.size()) ? m_shown[row] : nullptr;
}

void StoreWindow::selectItem(int row) {
	(void)row;
	refreshInstalled();
	update();
}

void StoreWindow::refreshInstalled() {
	m_catalogIcon.clear();
	const StoreItem *item = currentItem();
	if (!item) {
		return;
	}
	if (item->source == "flathub") {
		bool ok;
		QString error;
		m_installed = flatpakInstalled(item->packages.first(), &ok, &error);
		if (!ok) {
			m_status = error;
			m_actionButton.enabled = false;
			return;
		}
	} else {
		bool ok;
		QString error;
		m_installed = packagesInstalled(item->packages, &ok, &error);
		if (!ok) {
			m_status = error;
			m_actionButton.enabled = false;
			return;
		}
	}
	m_actionButton.label = std::make_unique<Text>(m_installed ? "Remove" : "Install",
		m_actionButton.rect.width() - 8, PL_FONT_SYSTEM);
	m_actionButton.enabled = true;
	m_status.clear();
	if (!item->iconPath.isEmpty()) {
		QImageReader reader(item->iconPath);
		const QSize size = reader.size();
		if (size.isValid() && size.width() <= 1024 && size.height() <= 1024) {
			const QImage image = reader.read().scaled(ICON_SIZE, ICON_SIZE,
				Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
			if (!image.isNull()) {
				m_catalogIcon.reserve(ICON_SIZE * ICON_SIZE);
				for (int y = 0; y < ICON_SIZE; ++y) {
					for (int x = 0; x < ICON_SIZE; ++x) {
						m_catalogIcon.push_back(image.pixel(x, y));
					}
				}
			}
		}
		if (m_catalogIcon.empty()) {
			qWarning().noquote() << "Unable to read application icon:" << item->iconPath;
		}
	}

	/* A look-and-feel preset, once the application is there to use it. */
	const bool preset = m_installed && !item->styleId.isEmpty();
	m_styleOn = preset && styleIsOn(item->styleId);
	if (preset) {
		m_styleButton.label = std::make_unique<Text>(m_styleOn ? item->styleReset : item->styleLabel,
			m_styleButton.rect.width() - 8, PL_FONT_SYSTEM);
		m_styleButton.enabled = true;
		m_host.buttons = { &m_styleButton, &m_actionButton };
	} else {
		m_host.buttons = { &m_actionButton };
	}
}

void StoreWindow::actStyle() {
	const StoreItem *item = currentItem();
	if (!item || m_busy || item->styleId.isEmpty()) {
		return;
	}
	const QString id = item->id;
	const QString styleId = item->styleId;
	const bool turningOff = m_styleOn;
	m_busy = true;
	m_actionButton.enabled = false;
	m_styleButton.enabled = false;
	m_status = QString(turningOff ? "Switching to %1…" : "Switching to %1…")
		.arg(turningOff ? item->styleReset : item->styleLabel);
	m_sweepPos = 0;
	m_sweep.start();
	update();

	bool ok = false;
	QString err;
	runStyleHelper({ turningOff ? "reset" : "apply", styleId }, &ok, &err);

	m_sweep.stop();
	m_busy = false;
	if (currentItem() && currentItem()->id == id) {
		refreshInstalled();
	}
	/* After the refresh, which clears the status line. */
	if (!ok) {
		m_status = err.isEmpty() ? "That didn't work." : err;
	}
	update();
}

void StoreWindow::act() {
	const StoreItem *item = currentItem();
	if (!item || m_busy) {
		return;
	}
	if (m_installed) {
		if (!Alert::ask(QStringLiteral("Remove “%1”? This removes it from your "
				"computer; your documents are not touched.").arg(item->name),
				"Remove", "Cancel")) {
			return;
		}
	}
	const QString name = item->name;
	const QStringList packages = item->packages;
	const QString id = item->id;
	const QString source = item->source;
	const QString start = item->extraStart;
	const StoreItem chosen = *item;
	const bool wasInstalled = m_installed;
	/* Resolve this before removing the package, while its desktop entry
	 * still exists: the alias is deleted only if it still points there. */
	const QString aliasTarget = wasInstalled ? extraDesktopFile(chosen) : QString();
	m_busy = true;
	m_actionButton.enabled = false;
	m_styleButton.enabled = false;
	m_status = (wasInstalled ? "Removing " : "Installing ") + name + "…";
	m_sweepPos = 0;
	m_sweep.start();
	update();

	bool ok = false;
	QString err;
	if (source == "flathub") {
		runFlatpak(wasInstalled
			? QStringList{ "uninstall", "--noninteractive", "--", packages.first() }
			: QStringList{ "install", "--noninteractive", "flathub", packages.first() }, &ok, &err);
	} else if (source == "extra" && !wasInstalled) {
		ok = installExtra(chosen, &err);
		/* Its package starts it at every login; this is the first one. */
		if (ok && !start.isEmpty()) {
			QProcess::startDetached(start, {});
		}
	} else {
		runAppstoreHelper(QStringList{ wasInstalled ? "remove" : "install" } + packages, &ok, &err);
	}

	QString postError;
	if (ok && source == "extra") {
		if (wasInstalled) {
			removeExtraDesktopAlias(chosen, aliasTarget);
		} else {
			/* An alias that can't be made doesn't undo the install: say
			 * so in the status line, under the installed item. */
			createExtraDesktopAlias(chosen, &postError);
		}
	}

	m_sweep.stop();
	m_busy = false;
	/* The catalog list may be showing a different item by the time a
	 * slow install finishes; only touch its button if it's still this
	 * one, so a quick click elsewhere isn't stomped on. */
	if (currentItem() && currentItem()->id == id) {
		refreshInstalled();
	}
	if (!ok) {
		m_status = err.isEmpty() ? "That didn't work." : err;
	} else if (!postError.isEmpty()) {
		m_status = postError;
	}
	update();
}

void StoreWindow::paintDetail(pl_canvas *c, uint32_t bg) const {
	const int top = LIST_BOTTOM + GAP;
	pl_hline(c, MARGIN, W - MARGIN - 1, top, GRAY(0x8));
	pl_hline(c, MARGIN, W - MARGIN - 1, top + 1, C_WHITE);
	const int inside = top + 14;
	const StoreItem *item = currentItem();
	if (!item) {
		if (!m_status.isEmpty()) {
			panelText(c, m_status, MARGIN, inside + 9, PL_FONT_VIEWS, GRAY(0x5));
		}
		return;
	}
	std::vector<uint32_t> icon = m_installed ? installedIcon(*item) : std::vector<uint32_t>{};
	if (icon.empty()) {
		icon = m_catalogIcon;
	}
	if (!icon.empty()) {
		pl_image_blend(c, MARGIN, inside, icon.data(), ICON_SIZE, ICON_SIZE, false);
	} else {
		pl_icon_paint(c, MARGIN, inside, PL_ICON_APPLICATION, ICON_SIZE, false);
	}
	const int textX = MARGIN + ICON_SIZE + 10;
	const int textW = W - MARGIN - 90 - 10 - textX;
	panelText(c, item->name, textX, inside + 11, PL_FONT_SYSTEM, C_BLACK, textW);
	int y = inside + 11 + 16;
	const int barY = H - MARGIN - 20 - 8 - PL_PROGRESS_H;
	for (const QString &line : panelWrap(item->blurb, textW, PL_FONT_VIEWS)) {
		if (y > barY - 8) {
			break;
		}
		panelText(c, line, textX, y, PL_FONT_VIEWS, GRAY(0x5));
		y += 12;
	}
	if (m_installed && !item->styleId.isEmpty()) {
		y += 4;
		for (const QString &line : panelWrap(item->styleBlurb, textW, PL_FONT_VIEWS)) {
			if (y > barY - 8) {
				break;
			}
			panelText(c, line, textX, y, PL_FONT_VIEWS, GRAY(0x5));
			y += 12;
		}
	}

	if (m_busy) {
		pl_progress_paint(c, textX, barY, W - MARGIN - 90 - 10 - textX, m_sweepPos,
			pl_accent_current());
	} else if (!m_status.isEmpty()) {
		panelText(c, m_status, textX, barY + PL_PROGRESS_H - 1, PL_FONT_VIEWS, GRAY(0x5));
	} else {
		QString state = (item->source == "flathub" ? "Flathub: " : item->source == "extra" ? "ZacOS Extras: "
			: "Debian: ") +
			QString(m_installed ? "Installed." : "Not installed.");
		if (m_styleOn) {
			state += " " + item->styleLabel + " is on.";
		}
		panelText(c, state, textX, barY + PL_PROGRESS_H - 1, PL_FONT_VIEWS, GRAY(0x5));
	}
	(void)bg;
}

void StoreWindow::paintEvent(QPaintEvent *) {
	Pixels px(W, H);
	pl_canvas *c = &px.c;
	pl_fill(c, 0, 0, W - 1, H - 1, FACE);
	panelText(c, "Search:", MARGIN, MARGIN + 14, PL_FONT_SYSTEM, C_BLACK);
	m_categoryList.paint(c, !m_busy);
	if (sourcesPage()) {
		const int x = MARGIN + CAT_W + GAP;
		panelText(c, "Debian applications", x, 78, PL_FONT_SYSTEM, C_BLACK);
		panelText(c, "Uses your configured APT repositories.", x, 94, PL_FONT_VIEWS, C_BLACK);
		panelText(c, "Flathub (optional, for this account)", x, 122, PL_FONT_SYSTEM, C_BLACK);
		panelText(c, m_flathubEnabled ? "Enabled." : "Disabled. No source is added until you enable it.",
			x, 140, PL_FONT_VIEWS, C_BLACK, W - x - MARGIN);
		if (!m_status.isEmpty()) {
			int y = 185;
			for (const QString &line : panelWrap(m_status, W - x - MARGIN, PL_FONT_VIEWS)) {
				panelText(c, line, x, y, PL_FONT_VIEWS, C_BLACK);
				y += 12;
			}
		}
	} else {
		m_itemList.paint(c, !m_busy);
		paintDetail(c, PANE);
	}
	m_host.paintControls(c, FACE);
	QPainter p(this);
	px.blit(p);
}

void StoreWindow::mousePressEvent(QMouseEvent *e) {
	if (m_busy) {
		return;
	}
	const QPoint pos = e->position().toPoint();
	if (m_categoryList.press(pos) || (!sourcesPage() && m_itemList.press(pos))) {
		m_host.setFocus(nullptr);
		update();
		return;
	}
	m_host.hostPress(e);
}

void StoreWindow::mouseMoveEvent(QMouseEvent *e) {
	if (m_busy) {
		return;
	}
	const QPoint pos = e->position().toPoint();
	if (m_categoryList.move(pos) | (!sourcesPage() && m_itemList.move(pos)) || m_host.hostMove(e)) {
		update();
	}
}

void StoreWindow::mouseReleaseEvent(QMouseEvent *e) {
	if (m_categoryList.release() | m_itemList.release() | m_host.hostRelease(e)) {
		update();
	}
}

void StoreWindow::wheelEvent(QWheelEvent *e) {
	if (m_busy) {
		return;
	}
	const QPoint pos = e->position().toPoint();
	const int dy = e->angleDelta().y();
	if (m_categoryList.wheel(pos, dy) || (!sourcesPage() && m_itemList.wheel(pos, dy))) {
		update();
	}
}

void StoreWindow::keyPressEvent(QKeyEvent *e) {
	if (m_busy) {
		return;
	}
	if ((e->modifiers() & Qt::ControlModifier) && e->key() == Qt::Key_W) {
		close();
		return;
	}
	if (!m_host.focus && !sourcesPage() && (e->key() == Qt::Key_Up || e->key() == Qt::Key_Down)) {
		if (m_itemList.key(e->key(), QString())) {
			update();
			return;
		}
	}
	if (m_host.hostKey(e)) {
		update();
	}
}

void StoreWindow::closeEvent(QCloseEvent *e) {
	if (m_busy) {
		/* apt is mid-transaction through the helper (a separate,
		 * detached process by the time pkexec has forked it): closing
		 * the window only stops watching it, never interrupts it, so a
		 * half-finished install can't leave dpkg's database locked. */
		e->accept();
		return;
	}
	e->accept();
}
