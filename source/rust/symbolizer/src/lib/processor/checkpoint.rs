use anyhow::{Context, bail, ensure};
use bitcode::{Decode, Encode};
use memhawk_core::{
    graph::{self, Graph, NodeId},
    localizer::{self, FrameLocalizer},
    proto::schema::{AllocSummary, TraceId},
    symbolizer::{self, Symbolizer},
};
use rustc_hash::FxHashMap;
use std::{cell::RefCell, rc::Rc, sync::Arc};
use tokio::sync::RwLock;

use crate::processor::{FramesSubscription, Processor};

#[derive(Encode, Decode)]
pub struct RestorableState {
    process_id: i32,
    sysroot: Option<String>,

    localizer_state: localizer::RestorableState,
    symbolizer_state: symbolizer::RestorableState,
    graph_state: graph::RestorableState,

    ptr_id_to_addr_map: FxHashMap<u32, u64>,
    trace_id_to_leaf_id: FxHashMap<TraceId, NodeId>,
    trace_id_to_last_summary: FxHashMap<TraceId, AllocSummary>,

    last_applied_sequence: u64,
}

impl RestorableState {
    const MAGIC: &[u8] = b"MEMHAWK";
    const VERSION: u32 = 1;

    pub const INCOMPLETE_CHECKPOINT: &[u8] = b"MEMHAWKDEAD";

    pub fn encode_checkpoint(&self) -> Vec<u8> {
        let mut encoded = Self::MAGIC.to_vec();
        encoded.extend_from_slice(&Self::VERSION.to_be_bytes());
        encoded.extend(bitcode::encode(self));
        encoded
    }

    pub fn decode_checkpoint(encoded: &[u8]) -> anyhow::Result<Self> {
        ensure!(
            encoded != Self::INCOMPLETE_CHECKPOINT,
            "the prior import did not finish; rerun with --force to rebuild its ClickHouse rows"
        );
        let payload = encoded
            .strip_prefix(Self::MAGIC)
            .context("saved checkpoint is not a memhawk state; rerun with --force")?;
        let payload = payload
            .strip_prefix(&Self::VERSION.to_be_bytes())
            .context("saved checkpoint is from incorrect version; rerun with --force")?;
        bitcode::decode(payload).context("invalid saved checkpoint; rerun with --force")
    }
}

impl Processor {
    pub async fn restore(state: RestorableState, sysroot: Option<String>) -> anyhow::Result<Self> {
        let frames_sub: Rc<RefCell<FramesSubscription>> =
            Rc::new(RefCell::new(FramesSubscription::new()));

        if sysroot != state.sysroot {
            bail!(
                "Sysroot differs from saved state, current: {:?}, saved: {:?}",
                sysroot,
                state.sysroot
            );
        }
        let symbolizer = Symbolizer::restore(state.symbolizer_state).await;
        let processor = Self {
            process_id: state.process_id,
            sysroot: state.sysroot,
            symbolizer: Arc::new(RwLock::new(symbolizer)),
            localizer_sub: frames_sub.clone(),
            localizer: FrameLocalizer::restore(state.localizer_state, frames_sub),
            ptr_id_to_addr_map: state.ptr_id_to_addr_map,
            symbolized_graph: Graph::restore(state.graph_state),
            trace_id_to_leaf_id: state.trace_id_to_leaf_id,
            trace_id_to_last_summary: state.trace_id_to_last_summary,
            last_applied_sequence: state.last_applied_sequence,
        };
        Ok(processor)
    }

    pub async fn save(&self) -> RestorableState {
        RestorableState {
            process_id: self.process_id,
            sysroot: self.sysroot.clone(),
            localizer_state: self.localizer.save(),
            symbolizer_state: self.symbolizer.read().await.save(),
            graph_state: self.symbolized_graph.save(),
            ptr_id_to_addr_map: self.ptr_id_to_addr_map.clone(),
            trace_id_to_leaf_id: self.trace_id_to_leaf_id.clone(),
            trace_id_to_last_summary: self.trace_id_to_last_summary.clone(),
            last_applied_sequence: self.last_applied_sequence,
        }
    }
}

#[cfg(test)]
mod tests;
