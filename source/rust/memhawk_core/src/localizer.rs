use std::{cell::RefCell, rc::Rc, sync::Arc};

use crate::symbolizer::SymbolizedFrame;
use bitcode::{Decode, Encode};
use derive_more::{Add, AddAssign, From, Into};
use rustc_hash::FxHashMap;
use std::collections::hash_map::Entry;

#[derive(Debug, Clone, Copy, PartialEq, Eq, From, Into, Hash, Add, AddAssign, Encode, Decode)]
pub struct LocalizedFrameId(u32);

pub const ROOT_LOCALIZED_ID: LocalizedFrameId = LocalizedFrameId(0);
pub const MEMHAWK_ROOT_LOCALIZED_ID: LocalizedFrameId = LocalizedFrameId(1);
pub const UNKNOWN_LOCALIZED_ID: LocalizedFrameId = LocalizedFrameId(2);

#[derive(Debug, Clone, Hash, PartialEq, Eq, Encode, Decode)]
pub struct LocalizedName {
    pub name: String,
    pub location: String,
    pub library: Arc<String>,
}

pub trait OnFrameLocalized {
    fn on_new_name(&mut self, name: &LocalizedName, name_id: LocalizedFrameId);
}

#[derive(Debug, Clone, Copy, Encode, Decode)]
pub struct VecRange {
    start: u32,
    end: u32,
}

impl VecRange {
    pub fn new(origin: &[LocalizedFrameId], size: usize) -> Self {
        VecRange {
            start: origin.len() as u32,
            end: (origin.len() + size) as u32,
        }
    }

    pub fn slice<'a>(&self, origin: &'a [LocalizedFrameId]) -> &'a [LocalizedFrameId] {
        &origin[self.start as usize..self.end as usize]
    }
}

#[derive(Encode, Decode)]
pub struct RestorableState {
    addr_to_localized_range: FxHashMap<u64, VecRange>,
    localized_frames: Vec<LocalizedFrameId>,
    localized_names: FxHashMap<LocalizedName, LocalizedFrameId>,
    next_frame_id: LocalizedFrameId,
}

pub struct FrameLocalizer {
    addr_to_localized_range: FxHashMap<u64, VecRange>,
    // addr -> [<name_id>, ... <name_id>]
    localized_frames: Vec<LocalizedFrameId>,

    // name -> name_id
    localized_names: FxHashMap<LocalizedName, LocalizedFrameId>,

    subscription: Rc<RefCell<dyn OnFrameLocalized>>,

    next_frame_id: LocalizedFrameId,
}

#[derive(Debug, PartialEq, Eq)]
pub struct LocalizerStats {
    localized_addresses: usize,
    localized_frames: usize,
    localized_names: usize,
}

impl FrameLocalizer {
    pub fn new(subscription: Rc<RefCell<dyn OnFrameLocalized>>) -> Self {
        let mut localizer = Self {
            addr_to_localized_range: FxHashMap::default(),
            localized_frames: Vec::new(),
            localized_names: FxHashMap::default(),
            subscription,
            next_frame_id: UNKNOWN_LOCALIZED_ID + LocalizedFrameId::from(1),
        };

        localizer.add_predefined_node("root".to_owned(), ROOT_LOCALIZED_ID);
        localizer.add_predefined_node("memhawk".to_owned(), MEMHAWK_ROOT_LOCALIZED_ID);
        localizer.add_predefined_node("unknown".to_owned(), UNKNOWN_LOCALIZED_ID);
        localizer
    }

    pub fn stats(&self) -> LocalizerStats {
        LocalizerStats {
            localized_addresses: self.addr_to_localized_range.len(),
            localized_frames: self.localized_frames.len(),
            localized_names: self.localized_names.len(),
        }
    }

    fn add_predefined_node(&mut self, node_name: String, frame_id: LocalizedFrameId) {
        let localized_name = LocalizedName {
            name: node_name,
            location: "".to_owned(),
            library: Arc::default(),
        };
        self.subscription
            .borrow_mut()
            .on_new_name(&localized_name, frame_id);
        self.localized_names.insert(localized_name, frame_id);
    }

    pub fn save(&self) -> RestorableState {
        RestorableState {
            addr_to_localized_range: self.addr_to_localized_range.clone(),
            localized_frames: self.localized_frames.clone(),
            localized_names: self.localized_names.clone(),
            next_frame_id: self.next_frame_id,
        }
    }

    pub fn restore(
        state: RestorableState,
        subscription: Rc<RefCell<dyn OnFrameLocalized>>,
    ) -> Self {
        Self {
            addr_to_localized_range: state.addr_to_localized_range,
            localized_frames: state.localized_frames,
            localized_names: state.localized_names,
            subscription,
            next_frame_id: state.next_frame_id,
        }
    }

    pub fn get_frame_range(&self, addr: u64) -> Option<&VecRange> {
        self.addr_to_localized_range.get(&addr)
    }

    pub fn append_localized_range(&self, range: &VecRange, result: &mut Vec<LocalizedFrameId>) {
        assert!(
            self.localized_frames.len() >= range.end as usize,
            "Incorrect VecRange"
        );
        result.extend_from_slice(range.slice(&self.localized_frames))
    }

    pub fn process_symbolized_frame(&mut self, addr: u64, frame: SymbolizedFrame) -> VecRange {
        if frame.inlined.is_empty() {
            let range = VecRange::new(&self.localized_frames, 1);
            // use symbol itself
            let name = LocalizedName {
                name: frame.symbol_name,
                location: "?".to_owned(),
                library: frame.library_name,
            };
            self.add_new_localized_name(name);
            self.add_new_addr(addr, range);
            return range;
        }

        // process all inlined frames
        let range = VecRange::new(&self.localized_frames, frame.inlined.len());
        for inlined in frame.inlined {
            let name = LocalizedName {
                name: inlined.name,
                location: inlined.location,
                library: frame.library_name.clone(),
            };
            self.add_new_localized_name(name);
        }
        self.add_new_addr(addr, range);
        range
    }

    fn add_new_localized_name(&mut self, name: LocalizedName) {
        let name_id = match self.localized_names.entry(name) {
            Entry::Occupied(entry) => *entry.get(),
            Entry::Vacant(entry) => {
                let name_id = self.next_frame_id;
                let name = entry.key().clone();
                entry.insert(name_id);
                self.next_frame_id += LocalizedFrameId::from(1);
                self.subscription.borrow_mut().on_new_name(&name, name_id);
                name_id
            }
        };
        self.localized_frames.push(name_id);
    }

    fn add_new_addr(&mut self, vaddr: u64, range: VecRange) {
        self.addr_to_localized_range.insert(vaddr, range);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::symbolizer::InlinedFrame;

    #[derive(Default)]
    struct RecordingSubscription {
        names: Vec<(LocalizedName, LocalizedFrameId)>,
    }

    impl OnFrameLocalized for RecordingSubscription {
        fn on_new_name(&mut self, name: &LocalizedName, name_id: LocalizedFrameId) {
            self.names.push((name.clone(), name_id));
        }
    }

    fn new_localizer() -> (FrameLocalizer, Rc<RefCell<RecordingSubscription>>) {
        let subscription = Rc::new(RefCell::new(RecordingSubscription::default()));
        (FrameLocalizer::new(subscription.clone()), subscription)
    }

    fn frame(name: &str, library: &str) -> SymbolizedFrame {
        SymbolizedFrame {
            symbol_name: name.to_owned(),
            library_name: Arc::new(library.to_owned()),
            inlined: Vec::new(),
            offset: 0,
        }
    }

    #[test]
    fn localizes_inline_frames_in_order_and_reuses_names_across_addresses() {
        let (mut localizer, subscription) = new_localizer();
        let inline_frame = SymbolizedFrame {
            symbol_name: "ignored-symbol".to_owned(),
            library_name: Arc::new("libexample.so".to_owned()),
            inlined: vec![
                InlinedFrame {
                    name: "inline_leaf".to_owned(),
                    location: "example.cc:10".to_owned(),
                },
                InlinedFrame {
                    name: "caller".to_owned(),
                    location: "example.cc:20".to_owned(),
                },
            ],
            offset: 0x10,
        };

        let first = localizer.process_symbolized_frame(0x1000, inline_frame.clone());
        let second = localizer.process_symbolized_frame(0x2000, inline_frame);

        let mut first_path = Vec::new();
        localizer.append_localized_range(&first, &mut first_path);
        let mut second_path = Vec::new();
        localizer.append_localized_range(&second, &mut second_path);
        assert_eq!(first_path, second_path);
        assert_eq!(
            first_path,
            [LocalizedFrameId::from(3), LocalizedFrameId::from(4)]
        );
        assert_eq!(subscription.borrow().names.len(), 5);
        assert_eq!(subscription.borrow().names[3].0.name, "inline_leaf");
        assert_eq!(subscription.borrow().names[4].0.name, "caller");
    }

    #[test]
    fn restore_keeps_cached_ranges_and_next_name_id() {
        let (mut localizer, subscription) = new_localizer();
        let range = localizer.process_symbolized_frame(0x1000, frame("first", "libexample.so"));
        let state = localizer.save();

        let restored_subscription = Rc::new(RefCell::new(RecordingSubscription::default()));
        let mut restored = FrameLocalizer::restore(state, restored_subscription.clone());
        let mut cached_path = Vec::new();
        restored.append_localized_range(&range, &mut cached_path);
        assert_eq!(cached_path, [LocalizedFrameId::from(3)]);

        let existing = restored.process_symbolized_frame(0x2000, frame("first", "libexample.so"));
        let next = restored.process_symbolized_frame(0x3000, frame("second", "libexample.so"));
        let mut existing_path = Vec::new();
        restored.append_localized_range(&existing, &mut existing_path);
        let mut next_path = Vec::new();
        restored.append_localized_range(&next, &mut next_path);
        assert_eq!(existing_path, [LocalizedFrameId::from(3)]);
        assert_eq!(next_path, [LocalizedFrameId::from(4)]);
        assert_eq!(restored_subscription.borrow().names.len(), 1);
        assert_eq!(restored_subscription.borrow().names[0].0.name, "second");
        assert_eq!(subscription.borrow().names.len(), 4);
    }
}
