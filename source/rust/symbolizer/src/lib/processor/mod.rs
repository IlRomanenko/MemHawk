use rustc_hash::FxHashMap;
use std::{cell::RefCell, rc::Rc, sync::Arc};
use tokio::sync::RwLock;

use memhawk_core::{
    graph::{Graph, NodeId},
    localizer::{FrameLocalizer, LocalizedFrameId, LocalizedName},
    proto::schema::{AllocSummary, TraceId},
    symbolizer::Symbolizer,
};

mod checkpoint;
mod processing;
mod update;

pub use checkpoint::RestorableState;
pub use update::ProfileUpdate;

// for pprof heap tests
#[cfg(test)]
pub(crate) use update::Stacktrace;

struct FramesSubscription {
    updated_names: Vec<(LocalizedName, LocalizedFrameId)>,
}

pub struct Processor {
    process_id: i32,
    sysroot: Option<String>,

    symbolizer: Arc<RwLock<Symbolizer>>,
    localizer_sub: Rc<RefCell<FramesSubscription>>,
    localizer: FrameLocalizer,

    ptr_id_to_addr_map: FxHashMap<u32, u64>,

    symbolized_graph: Graph, //  graph after symbolizer for frames

    trace_id_to_leaf_id: FxHashMap<TraceId, NodeId>,
    trace_id_to_last_summary: FxHashMap<TraceId, AllocSummary>,

    last_applied_sequence: u64,
}

#[cfg(test)]
mod tests;
