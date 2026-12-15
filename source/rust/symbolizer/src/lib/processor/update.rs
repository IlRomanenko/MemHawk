use memhawk_core::{
    graph::{AggregatedAllocSummary, NodeId},
    localizer::{LocalizedFrameId, LocalizedName},
    proto::schema::AllocSummary,
};
use rustc_hash::FxHashMap;
use time::OffsetDateTime;

use super::Processor;

#[derive(Debug)]
pub struct Stacktrace {
    pub leaf: NodeId,
    // path from root to leaf
    pub path: Vec<LocalizedFrameId>,
}

#[derive(Debug)]
pub struct ProfileUpdate {
    pub process_id: i32,
    pub sequence: u64,
    pub timestamp: OffsetDateTime,
    pub names: Vec<(LocalizedName, LocalizedFrameId)>,
    pub stacktraces: Vec<Stacktrace>,
    pub frames: FxHashMap<LocalizedFrameId, AggregatedAllocSummary>,
    pub leaves: FxHashMap<NodeId, AllocSummary>,
}

impl Processor {
    pub(super) fn collect_update(&mut self, timestamp: OffsetDateTime) -> ProfileUpdate {
        self.symbolized_graph.process_postponed_updates();
        let graph_update = self.symbolized_graph.consume_modifications();

        let names = self.localizer_sub.borrow_mut().take_names();
        let mut stacktraces = Vec::with_capacity(graph_update.new_leaf_nodes.len());
        let mut path = Vec::new();
        for leaf in graph_update.new_leaf_nodes {
            self.symbolized_graph.backtrace(leaf, &mut path);
            stacktraces.push(Stacktrace {
                leaf,
                path: path
                    .iter()
                    .copied()
                    .map(|node| self.symbolized_graph.inspect(node).key)
                    .collect(),
            });
        }
        ProfileUpdate {
            process_id: self.process_id,
            sequence: self.last_applied_sequence,
            timestamp,
            names,
            stacktraces,
            frames: graph_update.frames,
            leaves: graph_update.modified_self_nodes,
        }
    }
}
