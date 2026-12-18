//! Classic List Manager (Pack0) state and operations.
//!
//! Lists are guest-visible handles pointing at a `ListRec` laid out with the
//! standard System 6/7 offsets.  Cell contents, selection and scrolling are
//! owned by the host in a side table so the exposed guest structure stays
//! valid while cells are added, edited, selected and drawn into the list's
//! port (normally a dialog or window offscreen port).

use std::collections::{BTreeMap, BTreeSet};

use crate::events::SHIFT_KEY;
use crate::quickdraw::{Rect, BLACK_INDEX};
use crate::Toolbox;

// Guest `ListRec` offsets.
const REC_RVIEW: u32 = 0;
const REC_PORT: u32 = 8;
const REC_INDENT: u32 = 12;
const REC_CELL_SIZE: u32 = 16;
const REC_VISIBLE: u32 = 20;
const REC_VSCROLL: u32 = 28;
const REC_HSCROLL: u32 = 32;
const REC_SEL_FLAGS: u32 = 36;
const REC_ACTIVE: u32 = 37;
const REC_LIST_FLAGS: u32 = 39;
const REC_CLIK_TIME: u32 = 40;
const REC_CLIK_LOC: u32 = 44;
const REC_MOUSE_LOC: u32 = 48;
const REC_CLICK_LOOP: u32 = 52;
const REC_LAST_CLICK: u32 = 56;
const REC_REFCON: u32 = 60;
const REC_LIST_DEF_PROC: u32 = 64;
const REC_USER_HANDLE: u32 = 68;
const REC_DATA_BOUNDS: u32 = 72;
const REC_CELLS: u32 = 80;
const REC_MAX_INDEX: u32 = 84;
const REC_CELL_ARRAY: u32 = 86;

const REC_SIZE: u32 = 512;

// Selection flags.
const L_ONLY_ONE: u8 = 0x80;
const L_NO_EXTEND: u8 = 0x10;

#[derive(Debug)]
pub(crate) struct ListState {
    pub handle: u32,
    pub rec: u32,
    pub port: u32,
    pub r_view: Rect,
    pub data_bounds: Rect,
    pub cell_v: i16,
    pub cell_h: i16,
    pub scroll_v: i16,
    pub scroll_h: i16,
    pub active: bool,
    pub cells: BTreeMap<(i16, i16), Vec<u8>>,
    pub selection: BTreeSet<(i16, i16)>,
    pub last_click: (i16, i16),
    pub clik_time: u32,
    pub cells_handle: u32,
}

impl ListState {
    fn rows(&self) -> (i16, i16) {
        if self.data_bounds.bottom > self.data_bounds.top {
            (self.data_bounds.top, self.data_bounds.bottom)
        } else {
            (self.data_bounds.top, self.data_bounds.top)
        }
    }

    fn cols(&self) -> (i16, i16) {
        if self.data_bounds.right > self.data_bounds.left {
            (self.data_bounds.left, self.data_bounds.right)
        } else {
            (self.data_bounds.left, self.data_bounds.left)
        }
    }

    fn visible_rows(&self) -> i16 {
        let height = self.r_view.height().max(1) as i32;
        let cell = i32::from(self.cell_v.max(1));
        ((height + cell - 1) / cell).max(1).min(i32::from(i16::MAX)) as i16
    }

    fn visible_cols(&self) -> i16 {
        let width = self.r_view.width().max(1) as i32;
        let cell = i32::from(self.cell_h.max(1));
        ((width + cell - 1) / cell).max(1).min(i32::from(i16::MAX)) as i16
    }

    fn cell_origin(&self, row: i16, col: i16) -> (i16, i16) {
        let x = i32::from(self.r_view.left)
            + i32::from(col - self.scroll_h) * i32::from(self.cell_h.max(1));
        let y = i32::from(self.r_view.top)
            + i32::from(row - self.scroll_v) * i32::from(self.cell_v.max(1));
        (x as i16, y as i16)
    }
}

impl Toolbox {
    pub(crate) fn list_index(&self, handle: u32) -> Option<usize> {
        self.lists.iter().position(|list| list.handle == handle)
    }

    fn sync_list_bounds(&mut self, idx: usize) {
        let rec = self.lists[idx].rec;
        let data = self.lists[idx].data_bounds;
        data.write(&mut self.mem, rec.wrapping_add(REC_DATA_BOUNDS));
        let (rows_first, rows_last) = self.lists[idx].rows();
        let (cols_first, cols_last) = self.lists[idx].cols();
        let rows = i32::from(rows_last).saturating_sub(i32::from(rows_first)).max(0);
        let cols = i32::from(cols_last).saturating_sub(i32::from(cols_first)).max(0);
        let max_index = rows.saturating_mul(cols).min(i32::from(i16::MAX)).max(0) as i16;
        self.mem
            .write_u16(rec.wrapping_add(REC_MAX_INDEX), max_index as u16);
        let vis_rows = self.lists[idx].visible_rows();
        let vis_cols = self.lists[idx].visible_cols();
        let sv = self.lists[idx].scroll_v;
        let sh = self.lists[idx].scroll_h;
        let visible = Rect::new(sv, sh, sv.saturating_add(vis_rows), sh.saturating_add(vis_cols));
        visible.write(&mut self.mem, rec.wrapping_add(REC_VISIBLE));
        let _ = REC_CELL_ARRAY;
    }

    /// `_LNew`: allocate a guest `ListHandle` and ListRec, copy its geometry
    /// and initial data bounds, and install the host-side state.
    #[allow(clippy::too_many_arguments)]
    pub(crate) fn list_new(
        &mut self,
        r_view_ptr: u32,
        data_bounds_ptr: u32,
        cell_size: u32,
        the_window: u32,
        draw_it: bool,
        has_grow: bool,
        scroll_horiz: bool,
        scroll_vert: bool,
    ) -> u32 {
        let r_view = if r_view_ptr != 0 {
            Rect::read(&mut self.mem, r_view_ptr)
        } else {
            Rect::new(0, 0, 100, 100)
        };
        let data_bounds = if data_bounds_ptr != 0 {
            Rect::read(&mut self.mem, data_bounds_ptr)
        } else {
            Rect::new(0, 0, 1, 1)
        };
        // A Point passed by value is stored as {v, h} in memory, so the high
        // word of the packed stack argument is the row height.
        let mut cell_v = (cell_size >> 16) as u16 as i16;
        let mut cell_h = (cell_size & 0xFFFF) as u16 as i16;
        if cell_v <= 0 {
            cell_v = 16;
        }
        if cell_h <= 0 {
            cell_h = 100;
        }
        let port = if the_window != 0 {
            the_window
        } else {
            self.cur_port
        };
        let handle = self.mem.new_handle(REC_SIZE, true);
        if handle == 0 {
            return 0;
        }
        let rec = self.mem.deref_handle(handle).unwrap_or(0);
        if rec == 0 {
            self.mem.dispose_handle(handle);
            return 0;
        }
        let cells_handle = self.mem.new_handle(2, true);
        let scroll_v = data_bounds.top;
        let scroll_h = data_bounds.left;

        r_view.write(&mut self.mem, rec.wrapping_add(REC_RVIEW));
        self.mem.write_u32(rec.wrapping_add(REC_PORT), port);
        self.mem.write_u16(rec.wrapping_add(REC_INDENT), 0);
        self.mem.write_u16(rec.wrapping_add(REC_INDENT + 2), 0);
        self.mem
            .write_u16(rec.wrapping_add(REC_CELL_SIZE), cell_v as u16);
        self.mem
            .write_u16(rec.wrapping_add(REC_CELL_SIZE + 2), cell_h as u16);
        data_bounds.write(&mut self.mem, rec.wrapping_add(REC_VISIBLE));
        self.mem.write_u32(rec.wrapping_add(REC_VSCROLL), 0);
        self.mem.write_u32(rec.wrapping_add(REC_HSCROLL), 0);
        self.mem.write_u8(rec.wrapping_add(REC_SEL_FLAGS), 0);
        self.mem.write_u8(rec.wrapping_add(REC_ACTIVE), 1);
        self.mem.write_u8(rec.wrapping_add(REC_LIST_FLAGS), 0);
        self.mem
            .write_u32(rec.wrapping_add(REC_CLIK_TIME), self.ticks);
        self.mem.write_u16(rec.wrapping_add(REC_CLIK_LOC), 0);
        self.mem.write_u16(rec.wrapping_add(REC_CLIK_LOC + 2), 0);
        self.mem.write_u16(rec.wrapping_add(REC_MOUSE_LOC), 0);
        self.mem.write_u16(rec.wrapping_add(REC_MOUSE_LOC + 2), 0);
        self.mem.write_u32(rec.wrapping_add(REC_CLICK_LOOP), 0);
        self.mem.write_u16(rec.wrapping_add(REC_LAST_CLICK), 0);
        self.mem.write_u16(rec.wrapping_add(REC_LAST_CLICK + 2), 0);
        self.mem.write_u32(rec.wrapping_add(REC_REFCON), 0);
        self.mem.write_u32(rec.wrapping_add(REC_LIST_DEF_PROC), 0);
        self.mem.write_u32(rec.wrapping_add(REC_USER_HANDLE), 0);
        data_bounds.write(&mut self.mem, rec.wrapping_add(REC_DATA_BOUNDS));
        self.mem.write_u32(rec.wrapping_add(REC_CELLS), cells_handle);
        self.mem.write_u16(rec.wrapping_add(REC_MAX_INDEX), 0);
        // Initialise the variable-length cellArray terminator area so code
        // that sanity-checks the record sees zeroed storage.
        for i in 0..32u32 {
            self.mem.write_u16(rec.wrapping_add(REC_CELL_ARRAY + i * 2), 0);
        }

        let _ = (draw_it, has_grow, scroll_horiz, scroll_vert);
        self.lists.push(ListState {
            handle,
            rec,
            port,
            r_view,
            data_bounds,
            cell_v,
            cell_h,
            scroll_v,
            scroll_h,
            active: true,
            cells: BTreeMap::new(),
            selection: BTreeSet::new(),
            last_click: (0, 0),
            clik_time: self.ticks,
            cells_handle,
        });
        let idx = self.lists.len() - 1;
        self.sync_list_bounds(idx);
        handle
    }

    pub(crate) fn list_dispose(&mut self, handle: u32) {
        let Some(idx) = self.list_index(handle) else {
            return;
        };
        let state = self.lists.remove(idx);
        if state.cells_handle != 0 {
            self.mem.dispose_handle(state.cells_handle);
        }
        // Older callers sometimes pass the dereferenced ListPtr instead of the
        // handle; only dispose it as a handle when it really is one.
        if self.mem.handle_size(handle).is_some() {
            self.mem.dispose_handle(handle);
        }
    }

    pub(crate) fn list_add_row(
        &mut self,
        handle: u32,
        count: i16,
        row_num: i16,
    ) -> i16 {
        let Some(idx) = self.list_index(handle) else {
            return 0;
        };
        let old_bottom = self.lists[idx].data_bounds.bottom;
        let top = self.lists[idx].data_bounds.top;
        let actual = if row_num > old_bottom {
            old_bottom
        } else {
            row_num.max(top)
        };
        let count = count.max(0);
        if count > 0 {
            let cells = std::mem::take(&mut self.lists[idx].cells);
            let mut shifted = BTreeMap::new();
            for ((row, col), data) in cells {
                let new_row = if row >= actual {
                    row.saturating_add(count)
                } else {
                    row
                };
                shifted.insert((new_row, col), data);
            }
            self.lists[idx].cells = shifted;

            let selection = std::mem::take(&mut self.lists[idx].selection);
            let mut shifted_sel = BTreeSet::new();
            for (row, col) in selection {
                let new_row = if row >= actual {
                    row.saturating_add(count)
                } else {
                    row
                };
                shifted_sel.insert((new_row, col));
            }
            self.lists[idx].selection = shifted_sel;

            self.lists[idx].data_bounds.bottom = old_bottom.saturating_add(count);
        }
        self.sync_list_bounds(idx);
        actual
    }

    pub(crate) fn list_set_cell(
        &mut self,
        handle: u32,
        row: i16,
        col: i16,
        data: Vec<u8>,
    ) {
        let Some(idx) = self.list_index(handle) else {
            return;
        };
        self.lists[idx].cells.insert((row, col), data);
        self.sync_list_bounds(idx);
        self.list_draw_cell(handle, row, col);
    }

    pub(crate) fn list_draw_cell(&mut self, handle: u32, row: i16, col: i16) {
        let Some(idx) = self.list_index(handle) else {
            return;
        };
        let list = &self.lists[idx];
        let (rows_first, rows_last) = list.rows();
        let (cols_first, cols_last) = list.cols();
        if row < rows_first || row >= rows_last || col < cols_first || col >= cols_last {
            return;
        }
        let vis_first = list.scroll_v;
        let vis_rows = list.visible_rows();
        let vis_col_first = list.scroll_h;
        let vis_cols = list.visible_cols();
        if row < vis_first
            || row >= vis_first.saturating_add(vis_rows)
            || col < vis_col_first
            || col >= vis_col_first.saturating_add(vis_cols)
        {
            return;
        }
        let (x, y) = list.cell_origin(row, col);
        let cell_w = i32::from(list.cell_h.max(1));
        let cell_h = i32::from(list.cell_v.max(1));
        let rect = Rect::new(
            y,
            x,
            i16::try_from(i32::from(y) + cell_h).unwrap_or(i16::MAX),
            i16::try_from(i32::from(x) + cell_w).unwrap_or(i16::MAX),
        );
        let selected = list.active && list.selection.contains(&(row, col));
        let data = list.cells.get(&(row, col)).cloned().unwrap_or_default();
        let port = list.port;
        let (text_h, baseline) = (
            x.saturating_add(1),
            y.saturating_add(list.cell_v.saturating_sub(4).max(1)),
        );
        let old_port = self.cur_port;
        if port != 0 {
            self.set_port(port);
        }
        let white = 0u8;
        let black = BLACK_INDEX;
        self.qd.fill_rect_direct(
            &mut self.mem,
            &rect,
            if selected { black } else { white },
        );
        if !data.is_empty() {
            self.qd.draw_text_direct(
                &mut self.mem,
                text_h,
                baseline,
                &data,
                if selected { white } else { black },
            );
        }
        if port != 0 {
            self.set_port(old_port);
        }
    }

    pub(crate) fn list_draw_all(&mut self, handle: u32) {
        let Some(idx) = self.list_index(handle) else {
            return;
        };
        let list = &self.lists[idx];
        let (rows_first, rows_last) = list.rows();
        let (cols_first, cols_last) = list.cols();
        let r_view = list.r_view;
        let port = list.port;
        let row_start = list.scroll_v.max(rows_first);
        let row_end = list
            .scroll_v
            .saturating_add(list.visible_rows())
            .min(rows_last);
        let col_start = list.scroll_h.max(cols_first);
        let col_end = list
            .scroll_h
            .saturating_add(list.visible_cols())
            .min(cols_last);
        let cells = list.cells.clone();
        let selection = list.selection.clone();
        let active = list.active;
        let cell_v = list.cell_v.max(1);
        let cell_h = list.cell_h.max(1);
        let old_port = self.cur_port;
        if port != 0 {
            self.set_port(port);
        }
        let white = 0u8;
        let black = BLACK_INDEX;
        self.qd.fill_rect_direct(&mut self.mem, &r_view, white);
        if active {
            for row in row_start..row_end {
                for col in col_start..col_end {
                    let (x, y) = self.lists[idx].cell_origin(row, col);
                    let rect = Rect::new(
                        y,
                        x,
                        i16::try_from(i32::from(y) + i32::from(cell_v)).unwrap_or(i16::MAX),
                        i16::try_from(i32::from(x) + i32::from(cell_h)).unwrap_or(i16::MAX),
                    );
                    let selected = selection.contains(&(row, col));
                    self.qd.fill_rect_direct(
                        &mut self.mem,
                        &rect,
                        if selected { black } else { white },
                    );
                    if let Some(data) = cells.get(&(row, col)) {
                        if !data.is_empty() {
                            self.qd.draw_text_direct(
                                &mut self.mem,
                                x.saturating_add(1),
                                y.saturating_add(cell_v.saturating_sub(4).max(1)),
                                data,
                                if selected { white } else { black },
                            );
                        }
                    }
                }
            }
        }
        // Draw the view outline only if the list is empty, to keep the
        // enclosing dialog/window shape visible in screenshots.
        if port != 0 {
            self.set_port(old_port);
        }
    }

    pub(crate) fn list_set_select(
        &mut self,
        handle: u32,
        set_it: bool,
        row: i16,
        col: i16,
    ) {
        let Some(idx) = self.list_index(handle) else {
            return;
        };
        let (rows_first, rows_last) = self.lists[idx].rows();
        let (cols_first, cols_last) = self.lists[idx].cols();
        if row < rows_first || row >= rows_last || col < cols_first || col >= cols_last {
            return;
        }
        if set_it {
            self.lists[idx].selection.insert((row, col));
        } else {
            self.lists[idx].selection.remove(&(row, col));
        }
        self.list_draw_cell(handle, row, col);
    }

    pub(crate) fn list_get_select(
        &mut self,
        handle: u32,
        next: bool,
        cell_ptr: u32,
    ) -> bool {
        if cell_ptr == 0 {
            return false;
        }
        let start_v = self.mem.read_u16(cell_ptr) as i16;
        let start_h = self.mem.read_u16(cell_ptr.wrapping_add(2)) as i16;
        let Some(idx) = self.list_index(handle) else {
            return false;
        };
        let (rows_first, rows_last) = self.lists[idx].rows();
        let (cols_first, cols_last) = self.lists[idx].cols();
        let is_selected = |state: &ListState, row: i16, col: i16| {
            state.selection.contains(&(row, col))
        };
        let found = if !next {
            is_selected(&self.lists[idx], start_v, start_h).then_some((start_v, start_h))
        } else {
            let rows_begin = start_v.max(rows_first);
            let mut found = None;
            'outer: for row in rows_begin..rows_last {
                let cols_begin = if row == start_v {
                    start_h.max(cols_first)
                } else {
                    cols_first
                };
                for col in cols_begin..cols_last {
                    if is_selected(&self.lists[idx], row, col) {
                        found = Some((row, col));
                        break 'outer;
                    }
                }
            }
            found
        };
        if let Some((row, col)) = found {
            self.mem.write_u16(cell_ptr, row as u16);
            self.mem.write_u16(cell_ptr.wrapping_add(2), col as u16);
            true
        } else {
            false
        }
    }

    /// Shared click handling for `LClick` and the Dialog Manager list filter.
    pub(crate) fn list_click(
        &mut self,
        handle: u32,
        pt_v: i16,
        pt_h: i16,
        modifiers: i16,
    ) -> bool {
        let Some(idx) = self.list_index(handle) else {
            return false;
        };
        let r_view = self.lists[idx].r_view;
        if !r_view.contains(pt_h, pt_v) {
            return false;
        }
        let cell_v = i32::from(self.lists[idx].cell_v.max(1));
        let cell_h = i32::from(self.lists[idx].cell_h.max(1));
        let row = self.lists[idx].scroll_v
            + ((i32::from(pt_v) - i32::from(r_view.top)) / cell_v) as i16;
        let col = self.lists[idx].scroll_h
            + ((i32::from(pt_h) - i32::from(r_view.left)) / cell_h) as i16;
        let (rows_first, rows_last) = self.lists[idx].rows();
        let (cols_first, cols_last) = self.lists[idx].cols();
        if row < rows_first
            || row >= rows_last
            || col < cols_first
            || col >= cols_last
        {
            return false;
        }
        let rec = self.lists[idx].rec;
        let sel_flags = self.mem.read_u8(rec.wrapping_add(REC_SEL_FLAGS));
        let only_one = sel_flags & L_ONLY_ONE != 0;
        let no_extend = sel_flags & L_NO_EXTEND != 0;
        let shift = (modifiers as u16) & SHIFT_KEY != 0;
        let target = (row, col);
        let now = self.ticks;
        let previous = self.lists[idx].last_click;
        let previous_time = self.lists[idx].clik_time;
        let double_click = previous == target && now.wrapping_sub(previous_time) <= 30;

        if only_one || !shift || no_extend {
            self.lists[idx].selection.clear();
            self.lists[idx].selection.insert(target);
        } else if self.lists[idx].selection.contains(&target) {
            self.lists[idx].selection.remove(&target);
        } else {
            self.lists[idx].selection.insert(target);
        }
        self.lists[idx].last_click = target;
        self.lists[idx].clik_time = now;
        self.mem
            .write_u32(rec.wrapping_add(REC_CLIK_TIME), now);
        self.mem.write_u16(rec.wrapping_add(REC_LAST_CLICK), row as u16);
        self.mem
            .write_u16(rec.wrapping_add(REC_LAST_CLICK + 2), col as u16);
        // The local click coordinates are stored as Point {v, h}.
        self.mem
            .write_u16(rec.wrapping_add(REC_CLIK_LOC), pt_v as u16);
        self.mem
            .write_u16(rec.wrapping_add(REC_CLIK_LOC + 2), pt_h as u16);
        self.mem
            .write_u16(rec.wrapping_add(REC_MOUSE_LOC), pt_v as u16);
        self.mem
            .write_u16(rec.wrapping_add(REC_MOUSE_LOC + 2), pt_h as u16);
        self.list_draw_all(handle);
        double_click
    }

    /// Locate a list attached to `port` whose view contains local point
    /// `(v, h)` and process a click on it.  Used by ModalDialog in place of
    /// invoking a guest filter procedure.
    pub(crate) fn click_list_on_port(
        &mut self,
        port: u32,
        pt_v: i16,
        pt_h: i16,
        modifiers: i16,
    ) -> Option<bool> {
        let handle = self
            .lists
            .iter()
            .find(|list| list.port == port && list.r_view.contains(pt_h, pt_v))
            .map(|list| list.handle)?;
        Some(self.list_click(handle, pt_v, pt_h, modifiers))
    }

    pub(crate) fn list_search(
        &mut self,
        handle: u32,
        data_ptr: u32,
        data_len: i16,
        cell_ptr: u32,
    ) -> bool {
        if cell_ptr == 0 {
            return false;
        }
        let len = usize::try_from(data_len.max(0)).unwrap_or(0);
        let pattern = if data_ptr == 0 {
            Vec::new()
        } else {
            self.mem.read_bytes(data_ptr, len)
        };
        let start_v = self.mem.read_u16(cell_ptr) as i16;
        let start_h = self.mem.read_u16(cell_ptr.wrapping_add(2)) as i16;
        let Some(idx) = self.list_index(handle) else {
            return false;
        };
        let (rows_first, rows_last) = self.lists[idx].rows();
        let (cols_first, cols_last) = self.lists[idx].cols();
        let matches = |cell: &[u8]| -> bool {
            if cell.len() != pattern.len() {
                return false;
            }
            cell.iter()
                .zip(pattern.iter())
                .all(|(a, b)| a.eq_ignore_ascii_case(b))
        };
        let rows_begin = start_v.max(rows_first);
        let mut found = None;
        'outer: for row in rows_begin..rows_last {
            let cols_begin = if row == start_v {
                start_h.max(cols_first)
            } else {
                cols_first
            };
            for col in cols_begin..cols_last {
                let cell = self.lists[idx]
                    .cells
                    .get(&(row, col))
                    .map_or(&[][..], Vec::as_slice);
                if matches(cell) {
                    found = Some((row, col));
                    break 'outer;
                }
            }
        }
        if let Some((row, col)) = found {
            self.mem.write_u16(cell_ptr, row as u16);
            self.mem.write_u16(cell_ptr.wrapping_add(2), col as u16);
            true
        } else {
            false
        }
    }

    pub(crate) fn list_auto_scroll(&mut self, handle: u32) {
        let Some(idx) = self.list_index(handle) else {
            return;
        };
        let first = self.lists[idx]
            .selection
            .iter()
            .copied()
            .min_by_key(|&(row, col)| (row, col));
        if let Some((row, col)) = first {
            let vis_rows = self.lists[idx].visible_rows();
            let vis_cols = self.lists[idx].visible_cols();
            let mut sv = self.lists[idx].scroll_v;
            let mut sh = self.lists[idx].scroll_h;
            if row < sv {
                sv = row;
            } else if row >= sv.saturating_add(vis_rows) {
                sv = row.saturating_sub(vis_rows).saturating_add(1);
            }
            if col < sh {
                sh = col;
            } else if col >= sh.saturating_add(vis_cols) {
                sh = col.saturating_sub(vis_cols).saturating_add(1);
            }
            self.lists[idx].scroll_v = sv;
            self.lists[idx].scroll_h = sh;
            self.sync_list_bounds(idx);
        }
        self.list_draw_all(handle);
    }

    pub(crate) fn list_activate(&mut self, handle: u32, active: bool) {
        let Some(idx) = self.list_index(handle) else {
            return;
        };
        self.lists[idx].active = active;
        let rec = self.lists[idx].rec;
        self.mem
            .write_u8(rec.wrapping_add(REC_ACTIVE), u8::from(active));
        self.list_draw_all(handle);
    }
}
