use std::sync::Arc;

use memhawk_core::{
    graph::NodeId,
    localizer::{LocalizedFrameId, LocalizedName, MEMHAWK_ROOT_LOCALIZED_ID, ROOT_LOCALIZED_ID},
    proto::schema::AllocSummary,
};
use rustc_hash::FxHashMap;
use time::OffsetDateTime;

use crate::{
    processor::{ProfileUpdate, Stacktrace},
    usecases::pprof::wire,
};

use super::Heap;

const MAIN: u32 = 10;
const HANDLER: u32 = 11;
const LEAF_A: u32 = 12;
const LEAF_B: u32 = 13;

fn frame(id: u32) -> LocalizedFrameId {
    LocalizedFrameId::from(id)
}

fn name(id: LocalizedFrameId) -> LocalizedName {
    let name = if id == ROOT_LOCALIZED_ID {
        "root"
    } else if id == MEMHAWK_ROOT_LOCALIZED_ID {
        "memhawk"
    } else {
        match u32::from(id) {
            MAIN => "main",
            HANDLER => "handler",
            LEAF_A => "leaf_a",
            LEAF_B => "leaf_b",
            _ => unreachable!("a frame of the demo stacks"),
        }
    };
    LocalizedName {
        name: name.to_owned(),
        location: String::new(),
        library: Arc::default(),
    }
}

/// An update that changes one leaf on each of the stacks. A stack lists its frames from the
/// root to the leaf, and each leaf holds 50 live bytes.
fn update(stacks: &[Vec<LocalizedFrameId>]) -> ProfileUpdate {
    ProfileUpdate {
        process_id: 0,
        sequence: 1,
        timestamp: OffsetDateTime::UNIX_EPOCH,
        names: stacks.iter().flatten().map(|id| (name(*id), *id)).collect(),
        stacktraces: stacks
            .iter()
            .enumerate()
            .map(|(index, path)| Stacktrace {
                leaf: NodeId::from(100 + index as u32),
                path: path.clone(),
            })
            .collect(),
        frames: FxHashMap::default(),
        leaves: (0..stacks.len())
            .map(|index| (NodeId::from(100 + index as u32), alloc(50)))
            .collect(),
    }
}

fn alloc(size: i64) -> AllocSummary {
    AllocSummary {
        size,
        active: 1,
        total_count: 1,
        total_bytes: 100,
        ..Default::default()
    }
}

/// The names of the frames of a sample, in the order of the profile.
fn frames_of(profile: &wire::Profile, sample: usize) -> Vec<String> {
    profile.sample[sample]
        .location_id
        .iter()
        .map(|id| {
            let location = profile
                .location
                .iter()
                .find(|known| known.id == *id)
                .unwrap();
            let function = profile
                .function
                .iter()
                .find(|known| known.id == location.line[0].function_id)
                .unwrap();
            profile.string_table[function.name as usize].clone()
        })
        .collect()
}

#[test]
fn the_frames_of_a_sample_come_leaf_first_and_without_the_root() {
    let stack = vec![
        ROOT_LOCALIZED_ID,
        frame(MAIN),
        frame(HANDLER),
        frame(LEAF_A),
    ];
    let mut heap = Heap::default();
    heap.apply(update(&[stack]), true);
    let profile = heap.build(123, 0).unwrap();

    assert_eq!(profile.sample.len(), 1);
    assert_eq!(profile.sample[0].value, [1, 100, 1, 50]);
    assert_eq!(frames_of(&profile, 0), ["leaf_a", "handler", "main"]);
    assert_eq!(profile.location.len(), 3);
}

#[test]
fn a_frame_that_two_samples_share_has_one_location() {
    let first = vec![
        ROOT_LOCALIZED_ID,
        frame(MAIN),
        frame(HANDLER),
        frame(LEAF_A),
    ];
    let second = vec![
        ROOT_LOCALIZED_ID,
        frame(MAIN),
        frame(HANDLER),
        frame(LEAF_B),
    ];
    let mut heap = Heap::default();
    heap.apply(update(&[first, second]), true);
    let profile = heap.build(123, 0).unwrap();

    assert_eq!(profile.sample.len(), 2);
    assert_eq!(frames_of(&profile, 0), ["leaf_a", "handler", "main"]);
    assert_eq!(frames_of(&profile, 1), ["leaf_b", "handler", "main"]);
    // Two leaves and the two frames that they share.
    assert_eq!(profile.location.len(), 4);
    assert_eq!(
        profile.sample[0].location_id[1..],
        profile.sample[1].location_id[1..]
    );
    assert_eq!(
        profile
            .string_table
            .iter()
            .filter(|string| string.as_str() == "handler")
            .count(),
        1
    );
}

#[test]
fn allocations_under_memhawk_own_root_are_left_out() {
    let own = vec![ROOT_LOCALIZED_ID, MEMHAWK_ROOT_LOCALIZED_ID, frame(LEAF_A)];
    let application = vec![ROOT_LOCALIZED_ID, frame(MAIN), frame(LEAF_B)];
    let mut heap = Heap::default();
    heap.apply(update(&[own, application]), true);
    let profile = heap.build(123, 0).unwrap();

    assert_eq!(profile.sample.len(), 1);
    assert_eq!(frames_of(&profile, 0), ["leaf_b", "main"]);
}
