/* The Zac Menu Options control panel (zacos9-controlpanel zacmenu). */
#include "controlpanel.h"

/* How many recent items the Zac menu lists (Mac OS 9's Apple Menu Options);
 * the menu bar reads them as it opens the menu (shell/menubar/recent.c). */
static const int RECENT_COUNTS[] = { 0, 5, 10, 15, 20, 30, 40 };

class ZacMenuOptionsPanel : public ControlPanel {
public:
	ZacMenuOptionsPanel() : ControlPanel(_("Zac Menu Options"), PANEL_H) {
		m_groups = { { G, G + GROUP_H, "Remember recently used items" },
			{ BAR_G, BAR_G + BAR_H, "Menu Bar" } };
		const char *const keys[] = { "recent-documents", "recent-applications", "recent-servers" };
		const char *const labels[] = { "Documents:", "Applications:", "Servers:" };
		for (int i = 0; i < 3; i++) {
			PanelPopup &p = m_counts[i];
			p.rect = QRect(M + IN + LABEL_W, G + 1 + PL_GROUP_MARGIN_TOP + i * ROW, 72, PL_POPUP_H);
			p.label = labels[i];
			const int value = settingInt(keys[i], 10);
			p.selected = 2;
			for (int k = 0; k < static_cast<int>(std::size(RECENT_COUNTS)); k++) {
				p.items.emplace_back(RECENT_COUNTS[k] ? QString::number(RECENT_COUNTS[k]) : QString("None"));
				if (RECENT_COUNTS[k] == value) {
					p.selected = k;
				}
			}
			const char *key = keys[i];
			p.chosen = [this, i, key](int row) {
				m_counts[i].selected = row;
				setInt(key, RECENT_COUNTS[row]);
				update();
			};
		}
		m_submenus = PanelCheckbox("Show recent items as submenus", QPoint(M + IN, G + GROUP_H + 6));
		m_submenus.on = settingInt("recent-submenus", 1) != 0;
		m_submenus.toggled = [this](bool enabled) {
			if (!pl_setting_set("recent-submenus", enabled ? "1" : "0")) {
				m_submenus.on = !enabled;
				m_notes = { "Could not save the recent-menu preference." };
				update();
				return;
			}
			m_notes = { "Turn this off to list recent items directly",
				"in the Zac menu, with their category." };
			update();
		};
		m_checks.push_back(&m_submenus);
		/* Activity gauges at the left of the menu bar's right side
		 * (shell/menubar/gauges.c). */
		const int by = BAR_G + 1 + PL_GROUP_MARGIN_TOP;
		m_cpu = PanelCheckbox("Show CPU activity", QPoint(M + IN, by));
		m_cpu.on = settingOn("menubar-cpu", false);
		m_cpu.hint = "Shows how busy each processor core is, as a bar per core, in the menu bar.";
		m_cpu.toggled = [](bool on) { setOn("menubar-cpu", on); };
		m_checks.push_back(&m_cpu);
		m_net = PanelCheckbox("Show network activity", QPoint(M + IN, by + 20));
		m_net.on = settingOn("menubar-network", false);
		m_net.hint = "Shows how much is coming in (↓) and going out (↑) over the network each second, in the menu bar.";
		m_net.toggled = [](bool on) { setOn("menubar-network", on); };
		m_checks.push_back(&m_net);
		m_notes = { "Turn this off to list recent items directly", "in the Zac menu, with their category." };
		/* Hint Bubbles. */
		m_submenus.hint = "Shows recent items in submenus of the Zac menu, rather than all in the menu itself.";
		for (PanelPopup &u : m_counts) {
			m_hintRects.push_back({ &u.rect, "Sets how many recent items the Zac menu remembers." });
		}
	}

protected:
	void paintExtra(pl_canvas *c) override {
		for (const PanelPopup &p : m_counts) {
			p.paint(c);
		}
	}
	bool pressExtra(QPoint pos, bool) override {
		for (PanelPopup &p : m_counts) {
			if (p.press(this, pos)) {
				return true;
			}
		}
		return false;
	}

private:
	static constexpr int G = 26, ROW = PL_POPUP_H + 8, LABEL_W = 120; /* room for アプリケーション: */
	static constexpr int GROUP_H = 1 + PL_GROUP_MARGIN_TOP + 3 * ROW - 8 + PL_GROUP_MARGIN;
	/* 10 px more than the bitmap letters needed: outline letters stand
	 * taller, and the notes' first line ran into the checkbox. */
	static constexpr int BAR_G = G + GROUP_H + 6 + 20 + 10;
	static constexpr int BAR_H = 1 + PL_GROUP_MARGIN_TOP + 2 * 20 + PL_GROUP_MARGIN;
	static constexpr int PANEL_H = BAR_G + BAR_H + 12 + 2 * 12 + 8 + 10;
	PanelPopup m_counts[3];
	PanelCheckbox m_submenus, m_cpu, m_net;
};

PANEL("zacmenu", N_("Zac Menu Options"), false, ZacMenuOptionsPanel);
