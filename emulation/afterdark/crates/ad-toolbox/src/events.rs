//! Event Manager queue primitives.
//!
//! The After Dark screen saver has no user input, so the queue starts empty
//! and the old `answer_no_event` behavior remains the default. Hosts that do
//! have input (ZacCard's XCMD helper, tests) inject [`EventRecord`]s here; the
//! Event Manager traps serve them with the same matching, peek/pop and flush
//! semantics the Toolbox defines.

use std::collections::VecDeque;

use ad_memory::Memory;

/// Classic Mac `EventRecord` values.
pub const NULL_EVT: i16 = 0;
pub const MOUSE_DOWN: i16 = 1;
pub const MOUSE_UP: i16 = 2;
pub const KEY_DOWN: i16 = 3;
pub const KEY_UP: i16 = 4;
pub const AUTO_KEY: i16 = 5;
pub const UPDATE_EVT: i16 = 6;
pub const DISK_EVT: i16 = 7;
pub const ACTIVATE_EVT: i16 = 8;
pub const OS_EVT: i16 = 15;

/// Event modifier bits.
pub const ACTIVE_FLAG: u16 = 1 << 0;
pub const BTN_STATE: u16 = 1 << 7;
pub const CMD_KEY: u16 = 1 << 8;
pub const SHIFT_KEY: u16 = 1 << 9;
pub const ALPHA_LOCK: u16 = 1 << 10;
pub const OPTION_KEY: u16 = 1 << 11;
pub const CONTROL_KEY: u16 = 1 << 12;

/// Raw host event input: `(what, message, h, v, modifiers)`.
pub type RawHostEvent = (i16, u32, i16, i16, u16);

/// A 16-byte classic Mac `EventRecord`.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct EventRecord {
    pub what: i16,
    pub message: u32,
    pub when: u32,
    pub where_h: i16,
    pub where_v: i16,
    pub modifiers: u16,
}

impl EventRecord {
    #[must_use]
    pub fn new(
        what: i16,
        message: u32,
        when: u32,
        h: i16,
        v: i16,
        modifiers: u16,
    ) -> Self {
        Self {
            what,
            message,
            when,
            where_h: h,
            where_v: v,
            modifiers,
        }
    }

    /// The bit this event type occupies in an EventMask (`1 << what`).
    #[must_use]
    pub fn mask_bit(self) -> u16 {
        if (0..16).contains(&self.what) {
            1u16 << (self.what as u16)
        } else {
            0
        }
    }

    /// Read an `EventRecord` from emulated memory.
    pub fn read(mem: &mut Memory, at: u32) -> Self {
        Self {
            what: mem.read_u16(at) as i16,
            message: mem.read_u32(at.wrapping_add(2)),
            when: mem.read_u32(at.wrapping_add(6)),
            where_v: mem.read_u16(at.wrapping_add(10)) as i16,
            where_h: mem.read_u16(at.wrapping_add(12)) as i16,
            modifiers: mem.read_u16(at.wrapping_add(14)),
        }
    }

    /// Write this record into an emulated `EventRecord`.
    pub fn write(self, mem: &mut Memory, at: u32) {
        mem.write_u16(at, self.what as u16);
        mem.write_u32(at.wrapping_add(2), self.message);
        mem.write_u32(at.wrapping_add(6), self.when);
        mem.write_u16(at.wrapping_add(10), self.where_v as u16);
        mem.write_u16(at.wrapping_add(12), self.where_h as u16);
        mem.write_u16(at.wrapping_add(14), self.modifiers);
    }
}

/// System event queue. The Event Manager keeps events in chronological order
/// and returns the oldest event whose type is enabled by the mask.
#[derive(Debug, Default)]
pub struct EventQueue {
    queue: VecDeque<EventRecord>,
}

impl EventQueue {
    pub fn post(&mut self, event: EventRecord) {
        self.queue.push_back(event);
    }

    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.queue.is_empty()
    }

    pub fn clear(&mut self) {
        self.queue.clear();
    }

    /// Oldest event whose type bit is set in `mask`.
    #[must_use]
    pub fn peek(&self, mask: u16) -> Option<EventRecord> {
        self.queue
            .iter()
            .copied()
            .find(|event| event.mask_bit() & mask != 0)
    }

    /// Remove and return the oldest event whose type bit is set in `mask`.
    pub fn take(&mut self, mask: u16) -> Option<EventRecord> {
        let index = self
            .queue
            .iter()
            .position(|event| event.mask_bit() & mask != 0)?;
        self.queue.remove(index)
    }

    /// `_FlushEvents(whichMask, stopMask)`: discard matching events in
    /// chronological order until an event matching `stop_mask` is reached.
    pub fn flush(&mut self, which_mask: u16, stop_mask: u16) {
        let mut kept = VecDeque::with_capacity(self.queue.len());
        let mut stopping = false;
        while let Some(event) = self.queue.pop_front() {
            let bit = event.mask_bit();
            if stopping {
                kept.push_back(event);
            } else if stop_mask & bit != 0 {
                stopping = true;
                kept.push_back(event);
            } else if which_mask & bit == 0 {
                kept.push_back(event);
            }
        }
        self.queue = kept;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ev(what: i16) -> EventRecord {
        EventRecord::new(what, 0, 0, 0, 67, 0)
    }

    #[test]
    fn queue_peek_take_and_mask_filter() {
        let mut queue = EventQueue::default();
        queue.post(ev(MOUSE_DOWN));
        queue.post(ev(KEY_DOWN));
        queue.post(ev(MOUSE_UP));
        assert_eq!(queue.peek(1 << 3).map(|e| e.what), Some(KEY_DOWN));
        assert_eq!(queue.peek(1 << 1).map(|e| e.what), Some(MOUSE_DOWN));
        assert_eq!(queue.peek(1 << 4), None);
        let mouse_mask = (1 << 1) | (1 << 2);
        assert_eq!(queue.take(mouse_mask).map(|e| e.what), Some(MOUSE_DOWN));
        assert_eq!(queue.take(mouse_mask).map(|e| e.what), Some(MOUSE_UP));
        assert_eq!(queue.take(mouse_mask), None);
        assert_eq!(queue.take(1 << 3).map(|e| e.what), Some(KEY_DOWN));
        assert!(queue.is_empty());
    }

    #[test]
    fn flush_stops_at_the_first_stop_event() {
        let mut queue = EventQueue::default();
        queue.post(ev(KEY_DOWN));
        queue.post(ev(MOUSE_DOWN));
        queue.post(ev(KEY_UP));
        queue.post(ev(MOUSE_UP));
        queue.flush(0xFFFF, 1 << 4);
        assert_eq!(queue.take(0xFFFF).map(|e| e.what), Some(KEY_UP));
        assert_eq!(queue.take(0xFFFF).map(|e| e.what), Some(MOUSE_UP));
        assert!(queue.is_empty());
    }
}
