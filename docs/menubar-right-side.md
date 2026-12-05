# The menu bar's right side: gauges and order

Two gauges at the left of the menu bar's right side, each turned on in Zac
Menu Options ▸ Menu Bar (`menubar-cpu` and `menubar-network` in
desktop.conf, `true`; off by default). `shell/menubar/gauges.c`.

- **CPU**: an icon title 15 pixels high, a bar per core, filled from the
  bottom as busy as the core was over the last second (`/proc/stat`:
  everything but idle and iowait), on a grey track: blue up to 50%, yellow
  up to 80%, red above (`gauges_cpu_color`). The bars are 5 pixels wide
  for up to 4 cores, 3 for up to 8, then 2, a pixel apart, so the title
  grows with the cores (`mbar_title.icon_w`; 4 cores 23 pixels, 8 31, 16
  47); past 32 cores two or more share a bar (the busiest shows), and the
  title stays 95 pixels (`gauges_cpu_width`). Its menu: the average and
  each core (up to 16), then Open Pedigree….
- **Network**: `↓1.2M ↑34K`: bytes a second in and out over every
  interface but loopback (`/proc/net/dev`), always with a unit (B, K, M,
  G). The title is drawn in pieces at fixed places (`mb_menu.cells`,
  `mbar_title.cells`), as figures in a monospaced font: each arrow, then a
  field as wide as `888K`, filled from its right edge, the unit in a column
  as wide as the widest unit, each digit in one as wide as the widest digit
  (centred), the point in its own. The arrows and units never move, and
  the title's width stays the same. Its menu: the rates in KB/s or MB/s,
  then Open TCP/IP…, or Connections Now… when the WhiteGate firewall
  (packaged apart) is installed: `whitegate --show now`.

By default they are at the left of the right side, before the clock, so
their changing widths move nothing else. A 1-second timer reads `/proc`
only while one is on (`arm_gauges`, again when desktop.conf changes), and
only when what they show changed (`gauges_changed`: the bars' heights and
colours, the figures) are the gauges' titles made again and the bar
repainted (`menus_refresh_gauges`); with a menu open the reading waits, and
with bars on several screens the whole bar is built again.
`ZACOS9_PROC_STAT` and `ZACOS9_PROC_NET_DEV` point the readings elsewhere
for test `menubar-gauges`.

## The right side's order

With the gauges on, the right side holds more, and what sits next to the
clock is the user's choice. The titles at the right of the bar but the
Application menu (always last) can be put in another order: hold down
Option and drag one (the menu opens on the press; when Option is down while
the button is held, it closes and the title follows the pointer, taking the
place of the next one over once past its middle). The clock and Sticky
Keys, which have no menu, move with a plain drag of 6 pixels; the clock
clicked still flips between time and date. The menu bar learns about
Option from the keyboard focus its menu overlay gets, so a title with a
menu is moved only once its menu has opened.

The order is kept in desktop.conf as `menubar-order`, the titles' ids
(`mb_menu.id`: `cpu`, `network`, `clock`, `sticky`, `keyboard`, `input`),
comma separated (`shell/menubar/order.c`). `menus_rebuild` puts the titles
in that order; one not named stays just after the one it followed when
built. Saving keeps the places of titles not on the bar just then (a gauge
turned off), after the title they followed. Test `menubar-order`.
