//! Dialog Manager and standard ControlRecord helpers.
//!
//! A dialog is a guest-visible dialog port plus a parsed item table. Items use
//! the classic DITL memory layout: a two-byte count minus one followed by
//! `placeholder(4) Rect(8) type(1) len(1) data(len) [pad]`. Control items get
//! standard `ControlRecord` handles; text items get handles to Str255 bytes.

use crate::port;
use crate::quickdraw::{self, Rect, BLACK_INDEX};
use crate::Toolbox;

const ITEM_DISABLE: i16 = 128;
const ITEM_STATTEXT: i16 = 8;
const ITEM_EDITTEXT: i16 = 16;
const ITEM_ICON: i16 = 32;
const ITEM_PICT: i16 = 64;

pub(crate) const CTRL_RECT: u32 = 8;
pub(crate) const CTRL_VIS: u32 = 16;
pub(crate) const CTRL_HILITE: u32 = 17;
pub(crate) const CTRL_VALUE: u32 = 18;
pub(crate) const CTRL_MIN: u32 = 20;
pub(crate) const CTRL_MAX: u32 = 22;
pub(crate) const CTRL_ACTION: u32 = 32;
pub(crate) const CTRL_RFCON: u32 = 36;
pub(crate) const CTRL_TITLE: u32 = 40;
pub(crate) const CTRL_SIZE: u32 = 300;

#[derive(Debug, Clone)]
pub(crate) struct DialogItem {
    pub raw_type: i16,
    pub item_type: i16,
    pub enabled: bool,
    pub hidden: bool,
    pub item_box: Rect,
    pub text: Vec<u8>,
    pub handle: u32,
    pub is_control: bool,
}

#[derive(Debug)]
pub(crate) struct DialogState {
    pub ptr: u32,
    pub pixels: u32,
    pub pixmap: u32,
    pub device: u32,
    pub color_table: u32,
    pub owns_color_table: bool,
    pub global: Rect,
    pub title: Vec<u8>,
    pub items: Vec<DialogItem>,
    pub def_item: i16,
}

fn pascal_bytes(mem: &mut ad_memory::Memory, ptr: u32) -> Vec<u8> {
    if ptr == 0 {
        return Vec::new();
    }
    let len = mem.read_u8(ptr);
    mem.read_bytes(ptr.wrapping_add(1), usize::from(len))
}

pub(crate) fn write_pascal_bytes(mem: &mut ad_memory::Memory, ptr: u32, bytes: &[u8]) {
    if ptr == 0 {
        return;
    }
    let n = bytes.len().min(255);
    mem.write_u8(ptr, n as u8);
    mem.write_bytes(ptr.wrapping_add(1), &bytes[..n]);
}

impl Toolbox {
    /// Allocate a standard `ControlRecord` handle.
    #[allow(clippy::too_many_arguments)]
    pub(crate) fn make_control_handle(
        &mut self,
        owner: u32,
        bounds: Rect,
        title: &[u8],
        visible: bool,
        value: i16,
        min: i16,
        max: i16,
        proc_id: i16,
        ref_con: u32,
    ) -> u32 {
        let handle = self.mem.new_handle(CTRL_SIZE, true);
        if handle == 0 {
            return 0;
        }
        self.controls.push(handle);
        if let Some(p) = self.mem.deref_handle(handle) {
            self.mem.write_u32(p, 0);
            self.mem.write_u32(p.wrapping_add(4), owner);
            bounds.write(&mut self.mem, p.wrapping_add(CTRL_RECT));
            self.mem
                .write_u8(p.wrapping_add(CTRL_VIS), u8::from(visible) * 0xFF);
            self.mem.write_u8(p.wrapping_add(CTRL_HILITE), 0);
            self.mem.write_u16(p.wrapping_add(CTRL_VALUE), value as u16);
            self.mem.write_u16(p.wrapping_add(CTRL_MIN), min as u16);
            self.mem.write_u16(p.wrapping_add(CTRL_MAX), max as u16);
            // contrlDefProc is a Handle; no CDEF code is needed for our
            // drawing, so keep it zero but remember the requested proc ID.
            self.mem.write_u32(p.wrapping_add(24), 0);
            self.mem.write_u32(p.wrapping_add(28), 0);
            self.mem.write_u32(p.wrapping_add(CTRL_ACTION), 0);
            self.mem.write_u32(p.wrapping_add(CTRL_RFCON), ref_con);
            let n = title.len().min(255);
            self.mem.write_u8(p.wrapping_add(CTRL_TITLE), n as u8);
            self.mem
                .write_bytes(p.wrapping_add(CTRL_TITLE + 1), &title[..n]);
            let _ = proc_id;
        }
        handle
    }

    fn alloc_offscreen_port(&mut self, local: Rect) -> Option<(u32, u32, u32, u32, u32, bool)> {
        let width = local.width().max(1) as u32;
        let height = local.height().max(1) as u32;
        let pixels = self.mem.new_ptr(width.saturating_mul(height), true);
        if pixels == 0 {
            return None;
        }
        let pm = self.mem.new_handle(port::pixmap::SIZE, true);
        if pm == 0 {
            self.mem.dispose_ptr(pixels);
            return None;
        }
        let pmp = self.mem.deref_handle(pm).unwrap_or(0);
        self.mem
            .write_u32(pmp.wrapping_add(port::pixmap::BASE_ADDR), pixels);
        self.mem.write_u16(
            pmp.wrapping_add(port::pixmap::ROW_BYTES),
            (width as u16) | 0x8000,
        );
        local.write(&mut self.mem, pmp.wrapping_add(port::pixmap::BOUNDS));
        self.mem
            .write_u16(pmp.wrapping_add(port::pixmap::PM_VERSION), 0);
        self.mem
            .write_u16(pmp.wrapping_add(port::pixmap::PACK_TYPE), 0);
        self.mem
            .write_u32(pmp.wrapping_add(port::pixmap::H_RES), 72 << 16);
        self.mem
            .write_u32(pmp.wrapping_add(port::pixmap::V_RES), 72 << 16);
        self.mem
            .write_u16(pmp.wrapping_add(port::pixmap::PIXEL_TYPE), 0);
        self.mem
            .write_u16(pmp.wrapping_add(port::pixmap::PIXEL_SIZE), 8);
        self.mem
            .write_u16(pmp.wrapping_add(port::pixmap::CMP_COUNT), 1);
        self.mem
            .write_u16(pmp.wrapping_add(port::pixmap::CMP_SIZE), 8);

        let src = self.screen.color_table;
        let size = self.mem.handle_size(src).unwrap_or(0).max(8);
        let ct = self.mem.new_handle(size, true);
        if let (Some(src_data), Some(dst_data)) =
            (self.mem.deref_handle(src), self.mem.deref_handle(ct))
        {
            let bytes = self.mem.read_bytes(src_data, size as usize);
            self.mem.write_bytes(dst_data, &bytes);
        }
        self.mem
            .write_u32(pmp.wrapping_add(port::pixmap::PM_TABLE), ct);

        let gd = self.mem.new_handle(port::gdevice::SIZE, true);
        let gdp = self.mem.deref_handle(gd).unwrap_or(0);
        self.mem
            .write_u16(gdp.wrapping_add(port::gdevice::GD_TYPE), 2);
        self.mem
            .write_u16(gdp.wrapping_add(port::gdevice::GD_RES_PREF), 4);
        self.mem.write_u16(
            gdp.wrapping_add(port::gdevice::GD_FLAGS),
            port::gd_flags::ACTIVE | port::gd_flags::CLUT_TYPE,
        );
        self.mem
            .write_u32(gdp.wrapping_add(port::gdevice::GD_PMAP), pm);
        local.write(&mut self.mem, gdp.wrapping_add(port::gdevice::GD_RECT));
        self.mem
            .write_u32(gdp.wrapping_add(port::gdevice::GD_MODE), 0);

        let port_ptr = self.mem.new_ptr(port::port::SIZE.max(256), true);
        if port_ptr == 0 {
            self.mem.dispose_handle(pm);
            self.mem.dispose_handle(gd);
            self.mem.dispose_handle(ct);
            self.mem.dispose_ptr(pixels);
            return None;
        }
        for i in 0..port::port::SIZE {
            self.mem.write_u8(port_ptr.wrapping_add(i), 0);
        }
        self.mem
            .write_u32(port_ptr.wrapping_add(port::port::PORT_BITS), pm);
        self.mem.write_u16(port_ptr.wrapping_add(6), 0xC000);
        local.write(&mut self.mem, port_ptr.wrapping_add(port::port::PORT_RECT));
        let vis = quickdraw::QuickDraw::full_screen_region(&mut self.mem);
        let clip = quickdraw::QuickDraw::full_screen_region(&mut self.mem);
        self.mem
            .write_u32(port_ptr.wrapping_add(port::port::VIS_RGN), vis);
        self.mem
            .write_u32(port_ptr.wrapping_add(port::port::CLIP_RGN), clip);
        self.mem
            .write_u16(port_ptr.wrapping_add(port::port::PN_SIZE), 1);
        self.mem
            .write_u16(port_ptr.wrapping_add(port::port::PN_SIZE + 2), 1);
        self.mem
            .write_u16(port_ptr.wrapping_add(port::port::PN_MODE), 8);
        self.mem
            .write_u16(port_ptr.wrapping_add(port::port::PN_VIS), 0);
        self.mem
            .write_u16(port_ptr.wrapping_add(port::port::TX_FONT), 0);
        self.mem
            .write_u16(port_ptr.wrapping_add(port::port::TX_MODE), 0);
        self.mem
            .write_u16(port_ptr.wrapping_add(port::port::TX_SIZE), 12);
        self.mem
            .write_u32(port_ptr.wrapping_add(port::port::FG_COLOR), 33);
        self.mem
            .write_u32(port_ptr.wrapping_add(port::port::BK_COLOR), 30);
        self.mem
            .write_u32(port_ptr.wrapping_add(port::port::GRAF_PROCS), 0);
        Some((port_ptr, pixels, pm, gd, ct, true))
    }

    /// `_NewDialog`/`_GetNewDialog`: create a dialog port and parse its DITL
    /// item list from guest memory.
    pub(crate) fn create_dialog(
        &mut self,
        global: Rect,
        items_handle: u32,
        title: Vec<u8>,
        visible: bool,
        def_item: i16,
    ) -> u32 {
        let local = Rect::new(
            0,
            0,
            global.height().max(1) as i16,
            global.width().max(1) as i16,
        );
        let Some((ptr, pixels, pixmap, device, color_table, owns_ct)) =
            self.alloc_offscreen_port(local)
        else {
            return 0;
        };
        self.mem.write_u16(
            ptr.wrapping_add(0x74),
            u16::from(visible),
        );
        self.mem.write_u16(ptr.wrapping_add(0x78), 0);
        self.mem
            .write_u32(ptr.wrapping_add(156), items_handle);
        self.mem
            .write_u16(ptr.wrapping_add(168), def_item as u16);

        let mut items = Vec::new();
        if items_handle != 0 {
            if let Some(base) = self.mem.deref_handle(items_handle) {
                let size = self.mem.handle_size(items_handle).unwrap_or(0);
                let end = base.saturating_add(size);
                let mut p = base;
                if p.saturating_add(2) <= end {
                    let count = i32::from(self.mem.read_u16(p) as i16) + 1;
                    p = p.wrapping_add(2);
                    for _ in 0..count.max(0) {
                        if p.saturating_add(14) > end {
                            break;
                        }
                        p = p.wrapping_add(4); // item handle placeholder
                        let item_box = Rect::read(&mut self.mem, p);
                        p = p.wrapping_add(8);
                        let raw = self.mem.read_u8(p) as i16;
                        p = p.wrapping_add(1);
                        let len = u32::from(self.mem.read_u8(p));
                        p = p.wrapping_add(1);
                        if p.saturating_add(len) > end {
                            break;
                        }
                        let data = self.mem.read_bytes(p, len as usize);
                        p = p.wrapping_add(len);
                        if len & 1 != 0 {
                            p = p.wrapping_add(1);
                        }
                        let enabled = raw & ITEM_DISABLE == 0;
                        let item_type = raw & !ITEM_DISABLE;
                        let is_control = (4..=7).contains(&item_type);
                        let text = if item_type == ITEM_ICON || item_type == ITEM_PICT {
                            Vec::new()
                        } else {
                            data
                        };
                        let handle = if is_control {
                            self.make_control_handle(
                                ptr, item_box, &text, true, 0, 0, 1, 0, 0,
                            )
                        } else {
                            let h = self.mem.new_handle(text.len() as u32 + 1, true);
                            if let Some(dst) = self.mem.deref_handle(h) {
                                self.mem.write_u8(dst, text.len().min(255) as u8);
                                self.mem.write_bytes(
                                    dst.wrapping_add(1),
                                    &text[..text.len().min(255)],
                                );
                            }
                            h
                        };
                        items.push(DialogItem {
                            raw_type: raw,
                            item_type,
                            enabled,
                            hidden: false,
                            item_box,
                            text,
                            handle,
                            is_control,
                        });
                    }
                }
            }
        }
        self.dialogs.push(DialogState {
            ptr,
            pixels,
            pixmap,
            device,
            color_table,
            owns_color_table: owns_ct,
            global,
            title,
            items,
            def_item,
        });
        ptr
    }

    pub(crate) fn dialog_index(&self, ptr: u32) -> Option<usize> {
        self.dialogs.iter().position(|d| d.ptr == ptr)
    }

    pub(crate) fn dispose_dialog(&mut self, ptr: u32) {
        let Some(idx) = self.dialog_index(ptr) else {
            return;
        };
        let dialog = self.dialogs.remove(idx);
        if self.cur_port == ptr {
            let screen = self.screen.port;
            self.set_port(screen);
        }
        for item in &dialog.items {
            if item.handle != 0 {
                self.mem.dispose_handle(item.handle);
            }
        }
        self.mem.dispose_ptr(dialog.pixels);
        self.mem.dispose_handle(dialog.pixmap);
        self.mem.dispose_handle(dialog.device);
        if dialog.owns_color_table {
            self.mem.dispose_handle(dialog.color_table);
        }
        self.mem.dispose_ptr(dialog.ptr);
    }

    pub(crate) fn draw_dialog(&mut self, ptr: u32) {
        let Some(idx) = self.dialog_index(ptr) else {
            return;
        };
        let items = self.dialogs[idx].items.clone();
        let title = self.dialogs[idx].title.clone();
        let global = self.dialogs[idx].global;
        let local = Rect::new(
            0,
            0,
            global.height().clamp(1, i32::from(i16::MAX)) as i16,
            global.width().clamp(1, i32::from(i16::MAX)) as i16,
        );
        let old_port = self.cur_port;
        self.set_port(ptr);
        let black = BLACK_INDEX;
        let white = 0u8;
        self.qd.fill_rect_direct(&mut self.mem, &local, white);
        self.qd.frame_rect_direct(&mut self.mem, &local, black);
        if !title.is_empty() {
            self.qd.draw_text_direct(
                &mut self.mem,
                10,
                14,
                &title,
                black,
            );
        }
        for item in &items {
            if item.hidden {
                continue;
            }
            if item.is_control {
                self.qd.frame_rect_direct(&mut self.mem, &item.item_box, black);
                if item.item_type == 4 && !item.enabled {
                    // Disabled button: still framed, text drawn lighter by omission.
                }
                let text_h = item.item_box.left.saturating_add(4);
                let text_v = item.item_box.top.saturating_add(13);
                self.qd
                    .draw_text_direct(&mut self.mem, text_h, text_v, &item.text, black);
            } else if item.item_type == ITEM_STATTEXT || item.item_type == ITEM_EDITTEXT {
                if item.item_type == ITEM_EDITTEXT {
                    self.qd
                        .frame_rect_direct(&mut self.mem, &item.item_box, black);
                }
                let text_h = item.item_box.left.saturating_add(2);
                let text_v = item.item_box.top.saturating_add(12);
                self.qd
                    .draw_text_direct(&mut self.mem, text_h, text_v, &item.text, black);
            }
        }
        self.set_port(old_port);
    }

    pub(crate) fn show_dialog_item(&mut self, ptr: u32, item_no: i16, show: bool) {
        let Some(idx) = self.dialog_index(ptr) else {
            return;
        };
        if item_no >= 1 {
            if let Some(item) = self.dialogs[idx].items.get_mut((item_no - 1) as usize) {
                item.hidden = !show;
            }
        }
    }

    pub(crate) fn dialog_item(&self, ptr: u32, item_no: i16) -> Option<DialogItem> {
        let idx = self.dialog_index(ptr)?;
        if item_no < 1 {
            return None;
        }
        self.dialogs[idx]
            .items
            .get((item_no - 1) as usize)
            .cloned()
    }

    pub(crate) fn dialog_set_item(
        &mut self,
        ptr: u32,
        item_no: i16,
        raw_type: i16,
        handle: u32,
        item_box: Rect,
    ) {
        let Some(idx) = self.dialog_index(ptr) else {
            return;
        };
        if item_no >= 1 {
            if let Some(item) = self.dialogs[idx].items.get_mut((item_no - 1) as usize) {
                item.raw_type = raw_type;
                item.item_type = raw_type & !ITEM_DISABLE;
                item.enabled = raw_type & ITEM_DISABLE == 0;
                item.handle = handle;
                item.item_box = item_box;
            }
        }
    }

    pub(crate) fn dialog_get_item_text(&mut self, handle: u32, out: u32) {
        if out == 0 {
            return;
        }
        for dialog in &self.dialogs {
            for item in &dialog.items {
                if item.handle == handle {
                    write_pascal_bytes(&mut self.mem, out, &item.text);
                    return;
                }
            }
        }
        if let Some(base) = self.mem.deref_handle(handle) {
            let len = self.mem.read_u8(base);
            if len > 0 || self.mem.handle_size(handle).unwrap_or(0) > 1 {
                let bytes = self.mem.read_bytes(base.wrapping_add(1), usize::from(len));
                write_pascal_bytes(&mut self.mem, out, &bytes);
                return;
            }
        }
        self.mem.write_u8(out, 0);
    }

    pub(crate) fn dialog_set_item_text(&mut self, handle: u32, text_ptr: u32) {
        let bytes = pascal_bytes(&mut self.mem, text_ptr);
        let mut n = bytes.len().min(255);
        for dialog in &mut self.dialogs {
            for item in &mut dialog.items {
                if item.handle == handle {
                    if item.is_control {
                        item.text = bytes[..n].to_vec();
                        if let Some(p) = self.mem.deref_handle(handle) {
                            self.mem.write_u8(p.wrapping_add(CTRL_TITLE), n as u8);
                            self.mem.write_bytes(
                                p.wrapping_add(CTRL_TITLE + 1),
                                &bytes[..n],
                            );
                        }
                    } else if handle != 0 {
                        // A text item is a Handle to a Str255.  SetIText may
                        // install a longer string than the DITL supplied, so
                        // grow the handle first; writing past its old block
                        // corrupts whatever the allocator placed next to it.
                        let need = n as u32 + 1;
                        let current = self.mem.handle_size(handle).unwrap_or(0);
                        if current < need && !self.mem.resize_handle(handle, need) {
                            n = usize::try_from(current.saturating_sub(1))
                                .unwrap_or(0)
                                .min(n);
                        }
                        item.text = bytes[..n].to_vec();
                        if let Some(p) = self.mem.deref_handle(handle) {
                            self.mem.write_u8(p, n as u8);
                            self.mem.write_bytes(p.wrapping_add(1), &bytes[..n]);
                        }
                    } else {
                        item.text.clear();
                    }
                    return;
                }
            }
        }
    }

    pub(crate) fn find_dialog_item(&self, ptr: u32, h: i16, v: i16) -> i16 {
        let Some(idx) = self.dialog_index(ptr) else {
            return -1;
        };
        let dialog = &self.dialogs[idx];
        let lh = i32::from(h) - i32::from(dialog.global.left);
        let lv = i32::from(v) - i32::from(dialog.global.top);
        let (Ok(h16), Ok(v16)) = (i16::try_from(lh), i16::try_from(lv)) else {
            return -1;
        };
        for (i, item) in dialog.items.iter().enumerate() {
            if item.hidden {
                continue;
            }
            if item.item_box.contains(h16, v16) {
                return i as i16;
            }
        }
        -1
    }

    /// Draw a classic Control Manager scrollbar (and a plain frame for other
    /// controls) into its owner window's backing port.  Pyramids' TextWindow
    /// relies on ShowControl/DrawControls/SetControlValue to make and move its
    /// vertical scrollbar.
    pub(crate) fn draw_control(&mut self, control: u32) {
        let Some(p) = self.mem.deref_handle(control) else {
            return;
        };
        if self.mem.read_u8(p.wrapping_add(CTRL_VIS)) == 0 {
            return;
        }
        let owner = self.mem.read_u32(p.wrapping_add(4));
        let bounds = Rect::read(&mut self.mem, p.wrapping_add(CTRL_RECT));
        if bounds.width() < 4 || bounds.height() < 4 {
            return;
        }
        let old_port = self.cur_port;
        if owner != 0 {
            self.set_port(owner);
        }
        let black = quickdraw::BLACK_INDEX;
        let white = 0u8;
        self.qd.fill_rect_direct(&mut self.mem, &bounds, white);
        self.qd.frame_rect_direct(&mut self.mem, &bounds, black);
        if bounds.width() <= 24 && bounds.height() >= 32 {
            // Vertical scrollbar: up/down arrows, track, and a thumb.
            let cx = bounds.left + (bounds.width() / 2) as i16;
            let arrow_w: i16 = ((bounds.width() / 2).clamp(3, 6)) as i16;
            let top_y = bounds.top.saturating_add(3);
            for i in 0..arrow_w {
                let half = i;
                let r = Rect::new(
                    top_y + i,
                    cx - half,
                    top_y + i + 1,
                    cx + half + 1,
                );
                self.qd.fill_rect_direct(&mut self.mem, &r, black);
            }
            let bottom_y = bounds.bottom.saturating_sub(3).saturating_sub(arrow_w);
            for i in 0..arrow_w {
                let half = arrow_w - 1 - i;
                let r = Rect::new(
                    bottom_y + i,
                    cx - half,
                    bottom_y + i + 1,
                    cx + half + 1,
                );
                self.qd.fill_rect_direct(&mut self.mem, &r, black);
            }
            let track_top = bounds.top.saturating_add(16);
            let track_bottom = bounds.bottom.saturating_sub(16);
            let track_h = track_bottom.saturating_sub(track_top);
            if track_h >= 4 {
                let value = i32::from(self.mem.read_u16(p.wrapping_add(CTRL_VALUE)) as i16);
                let min = i32::from(self.mem.read_u16(p.wrapping_add(CTRL_MIN)) as i16);
                let max = i32::from(self.mem.read_u16(p.wrapping_add(CTRL_MAX)) as i16);
                let thumb_h = (track_h / 4).clamp(8, 24).min(track_h);
                let frac = if max > min {
                    ((value - min) as f64 / f64::from(max - min)).clamp(0.0, 1.0)
                } else {
                    0.0
                };
                let thumb_top = track_top
                    + ((track_h - thumb_h) as f64 * frac).round() as i16;
                let thumb = Rect::new(
                    thumb_top,
                    bounds.left.saturating_add(1),
                    thumb_top.saturating_add(thumb_h),
                    bounds.right.saturating_sub(1),
                );
                self.qd.frame_rect_direct(&mut self.mem, &thumb, black);
                // Classic Mac gray thumb: 50% checker inside the frame.
                for y in (thumb.top + 2..thumb.bottom - 1).step_by(2) {
                    for x in (thumb.left + 2..thumb.right - 1).step_by(2) {
                        let dot = Rect::new(y, x, y + 1, x + 1);
                        self.qd.fill_rect_direct(&mut self.mem, &dot, black);
                    }
                }
            }
            // Arrow separators.
            let top_sep = Rect::new(
                bounds.top.saturating_add(16),
                bounds.left,
                bounds.top.saturating_add(17),
                bounds.right,
            );
            self.qd.fill_rect_direct(&mut self.mem, &top_sep, black);
            let bot_sep = Rect::new(
                bounds.bottom.saturating_sub(17),
                bounds.left,
                bounds.bottom.saturating_sub(16),
                bounds.right,
            );
            self.qd.fill_rect_direct(&mut self.mem, &bot_sep, black);
        }
        if owner != 0 {
            self.set_port(old_port);
        }
    }

    /// Draw and show a dialog if it is visible and not yet rendered.
    pub(crate) fn dialog_ensure_drawn(&mut self, ptr: u32) {
        if self.dialog_index(ptr).is_some()
            && self.mem.read_u16(ptr.wrapping_add(0x74)) != 0
        {
            self.draw_dialog(ptr);
        }
    }

    /// Copy every visible dialog's offscreen bitmap onto the 640x480 screen
    /// buffer used by the helper's screen readback.
    pub fn composite_dialogs(&mut self, pixels: &mut [u8], width: usize, height: usize) {
        let dialogs: Vec<(u32, Rect, u32)> = self
            .dialogs
            .iter()
            .map(|d| (d.ptr, d.global, d.pixels))
            .collect();
        for (ptr, global, base) in dialogs {
            if self.mem.read_u16(ptr.wrapping_add(0x74)) == 0
                || self.mem.read_u16(ptr.wrapping_add(0x78)) != 0
            {
                continue;
            }
            let w = global.width().max(0) as usize;
            let h = global.height().max(0) as usize;
            if w == 0 || h == 0 {
                continue;
            }
            let row_bytes = w;
            for y in 0..h {
                let gy = i32::from(global.top) + y as i32;
                if gy < 0 || gy >= height as i32 {
                    continue;
                }
                for x in 0..w {
                    let gx = i32::from(global.left) + x as i32;
                    if gx < 0 || gx >= width as i32 {
                        continue;
                    }
                    let v = self
                        .mem
                        .read_u8(base.wrapping_add((y * row_bytes + x) as u32));
                    pixels[gy as usize * width + gx as usize] = v;
                }
            }
        }
    }

    /// `_ModalDialog`: process queued events until an item is hit. With an
    /// empty event queue it returns itemHit = 0 so non-interactive probes end
    /// deterministically instead of spinning.
    pub(crate) fn modal_dialog(&mut self, item_hit_ptr: u32) {
        let mut hit: i16 = 0;
        // A non-interactive probe with no queued or scheduled input should
        // return deterministically. If the host scheduled input for a future
        // tick, run the clock forward until it arrives (bounded), so scripted
        // clicks can reach ModalDialog after ShowList's FlushEvents call.
        let mut idle_ticks = 0u32;
        loop {
            self.drain_live_events();
            let Some(event) = self.event_queue.take(0xFFFF) else {
                if !self.scheduled_events.is_empty() {
                    if idle_ticks >= 100_000 {
                        break;
                    }
                    self.tick();
                    idle_ticks = idle_ticks.saturating_add(1);
                    continue;
                }
                if self.has_live_event_queue() && idle_ticks < 600_000 {
                    std::thread::sleep(std::time::Duration::from_millis(1));
                    idle_ticks = idle_ticks.saturating_add(1);
                    continue;
                }
                break;
            };
            match event.what {
                crate::events::MOUSE_DOWN => {
                    let Some(idx) = self.dialogs.iter().position(|d| {
                        self.mem.read_u16(d.ptr.wrapping_add(0x74)) != 0
                    }) else {
                        continue;
                    };
                    let ptr = self.dialogs[idx].ptr;
                    let global = self.dialogs[idx].global;
                    // Dialog-local coordinates let us notice clicks in a list
                    // hosted by a userItem. This is the List Manager work a
                    // ModalDialog filterProc performs.
                    let local_h = i16::try_from(i32::from(event.where_h) - i32::from(global.left));
                    let local_v = i16::try_from(i32::from(event.where_v) - i32::from(global.top));
                    if let (Ok(local_h), Ok(local_v)) = (local_h, local_v) {
                        if self
                            .click_list_on_port(ptr, local_v, local_h, event.modifiers as i16)
                            .is_some()
                        {
                            continue;
                        }
                    }
                    let found = self.find_dialog_item(ptr, event.where_h, event.where_v);
                    if found >= 0 {
                        let item_no = found + 1;
                        let enabled = self.dialogs[idx]
                            .items
                            .get(found as usize)
                            .is_some_and(|item| item.enabled);
                        if enabled {
                            hit = item_no;
                            break;
                        }
                    }
                }
                crate::events::KEY_DOWN => {
                    let ch = (event.message & 0xFF) as u8;
                    if ch == 13 || ch == 3 || ch == 10 {
                        let def = self
                            .dialogs
                            .iter()
                            .rev()
                            .find(|d| self.mem.read_u16(d.ptr.wrapping_add(0x74)) != 0)
                            .map_or(0, |d| d.def_item);
                        hit = if def > 0 { def } else { 1 };
                        break;
                    }
                }
                crate::events::UPDATE_EVT => {
                    if let Some(d) = self
                        .dialogs
                        .iter()
                        .find(|d| d.ptr == event.message)
                    {
                        let ptr = d.ptr;
                        self.draw_dialog(ptr);
                    }
                }
                _ => {}
            }
        }
        if item_hit_ptr != 0 {
            self.mem.write_u16(item_hit_ptr, hit as u16);
        }
    }

    /// Update a dialog's global placement (`MoveWindow`).
    pub(crate) fn move_dialog(&mut self, ptr: u32, h: i16, v: i16) -> bool {
        let Some(idx) = self.dialog_index(ptr) else {
            return false;
        };
        let width = self.dialogs[idx].global.width();
        let height = self.dialogs[idx].global.height();
        let height = i16::try_from(height).unwrap_or(i16::MAX);
        let width = i16::try_from(width).unwrap_or(i16::MAX);
        self.dialogs[idx].global =
            Rect::new(v, h, v.saturating_add(height), h.saturating_add(width));
        true
    }
}
