use anyhow::{Context, ensure};
use rustc_hash::{FxHashMap, FxHashSet};
use std::{cell::RefCell, rc::Rc, sync::Arc};
use time::OffsetDateTime;
use tokio::sync::RwLock;

use crate::processor::{FramesSubscription, Processor, update::ProfileUpdate};

use memhawk_core::{
    graph::{Graph, GraphStats, NodeId},
    localizer::{
        FrameLocalizer, LocalizedFrameId, LocalizedName, LocalizerStats, MEMHAWK_ROOT_LOCALIZED_ID,
        OnFrameLocalized, UNKNOWN_LOCALIZED_ID, VecRange,
    },
    proto::schema::{Snapshot, TraceId, TraceKind},
    symbolizer::{SymbolizedFrame, Symbolizer},
};

impl FramesSubscription {
    pub fn new() -> Self {
        Self {
            updated_names: Vec::new(),
        }
    }

    pub fn take_names(&mut self) -> Vec<(LocalizedName, LocalizedFrameId)> {
        std::mem::take(&mut self.updated_names)
    }
}

impl OnFrameLocalized for FramesSubscription {
    fn on_new_name(&mut self, name: &LocalizedName, name_id: LocalizedFrameId) {
        self.updated_names.push((name.clone(), name_id));
    }
}

fn read_trace_id(trace_id: Option<TraceId>) -> anyhow::Result<TraceId> {
    let trace_id = trace_id.context("missing trace ID")?;
    TraceKind::try_from(trace_id.kind).context("unknown trace kind")?;
    Ok(trace_id)
}

#[derive(Debug, PartialEq, Eq)]
pub struct ProcessorStats {
    localizer: LocalizerStats,
    graph: GraphStats,
    leaf_traces: usize,
    ptr_to_addr: usize,
}

impl Processor {
    pub fn new(process_id: i32, sysroot: Option<String>, save_location: bool) -> Self {
        let frames_sub = Rc::new(RefCell::new(FramesSubscription::new()));
        Self {
            process_id,
            sysroot,
            symbolizer: Arc::new(RwLock::new(Symbolizer::new(save_location))),
            localizer_sub: frames_sub.clone(),
            localizer: FrameLocalizer::new(frames_sub),
            ptr_id_to_addr_map: FxHashMap::default(),
            symbolized_graph: Graph::new(),
            trace_id_to_leaf_id: FxHashMap::default(),
            trace_id_to_last_summary: FxHashMap::default(),
            last_applied_sequence: 0,
        }
    }

    pub fn last_applied_sequence(&self) -> u64 {
        self.last_applied_sequence
    }

    pub async fn process(&mut self, snapshot: &Snapshot) -> anyhow::Result<ProfileUpdate> {
        let sequence = snapshot.sequence_id;
        ensure!(sequence != 0, "missing snapshot sequence");

        let expected = self
            .last_applied_sequence
            .checked_add(1)
            .context("snapshot sequence overflow")?;
        ensure!(
            sequence == expected,
            "expected snapshot {expected}, found {sequence}"
        );
        self.validate(snapshot)?;

        let nanos = i64::try_from(snapshot.timestamp).context("timestamp exceeds DateTime64(9)")?;
        let timestamp = OffsetDateTime::from_unix_timestamp_nanos(i128::from(nanos))?;
        log::info!("Processing snapshot {sequence} at {timestamp}");

        if !snapshot.loaded_so.is_empty() {
            log::info!("Updating symbols");

            let loaded_so = match &self.sysroot {
                Some(sysroot) => snapshot
                    .loaded_so
                    .iter()
                    .cloned()
                    .map(|mut elf_info| {
                        elf_info.filename = format!("{sysroot}/{}", elf_info.filename);
                        elf_info
                    })
                    .collect::<Vec<_>>(),
                None => snapshot.loaded_so.clone(),
            };
            self.symbolizer
                .write()
                .await
                .update_symbols(&loaded_so)
                .await;
        }
        self.process_stacktraces(snapshot).await;
        self.process_allocations(snapshot);
        self.last_applied_sequence = sequence;

        let update = self.collect_update(timestamp);
        Ok(update)
    }

    pub fn validate(&self, snapshot: &Snapshot) -> anyhow::Result<()> {
        let mut new_pointers = FxHashSet::default();
        for pointer in &snapshot.ptr_ids {
            ensure!(
                !self.ptr_id_to_addr_map.contains_key(&pointer.ptr_id)
                    && new_pointers.insert(pointer.ptr_id),
                "pointer ID {} is defined twice",
                pointer.ptr_id
            );
        }

        let mut new_traces = FxHashSet::default();
        for stacktrace in &snapshot.stacktraces {
            let trace_id = read_trace_id(stacktrace.trace_id)?;
            ensure!(
                !self.trace_id_to_leaf_id.contains_key(&trace_id) && new_traces.insert(trace_id),
                "trace ID {trace_id:?} is defined twice"
            );
            for id in &stacktrace.ptr_id {
                ensure!(
                    self.ptr_id_to_addr_map.contains_key(id) || new_pointers.contains(id),
                    "trace {trace_id:?} references missing pointer ID {id}"
                );
            }
        }

        let mut changed = FxHashSet::default();
        for summary in &snapshot.changed {
            let trace_id = read_trace_id(summary.trace_id)?;
            ensure!(
                summary.actual.is_some(),
                "missing allocation summary for {trace_id:?}"
            );
            ensure!(
                changed.insert(trace_id),
                "duplicate allocation summary for {trace_id:?}"
            );
            // trace_id can be obsent from trace_id_to_leaf_id and from new_traces
            // it's okay, such traces will be marked as undefined
            let defined =
                changed.contains(&trace_id) || self.trace_id_to_leaf_id.contains_key(&trace_id);
            if !defined {
                log::warn!("Found allocation summary for undefined trace_id: {trace_id:?}");
            }
        }

        Ok(())
    }

    fn unknown_trace_leaf(&mut self, kind: TraceKind) -> NodeId {
        if kind == TraceKind::MemHawk {
            return self
                .symbolized_graph
                .construct_path(&[MEMHAWK_ROOT_LOCALIZED_ID, UNKNOWN_LOCALIZED_ID]);
        }
        self.symbolized_graph
            .construct_path(&[UNKNOWN_LOCALIZED_ID])
    }

    fn process_allocations(&mut self, snapshot: &Snapshot) {
        for summary in &snapshot.changed {
            let trace_id = summary.trace_id.expect("validated snapshot");
            let actual = summary.actual.expect("validated snapshot");
            let leaf_id = match self.trace_id_to_leaf_id.get(&trace_id) {
                Some(node_id) => *node_id,
                None => self.unknown_trace_leaf(trace_id.kind()),
            };
            let last_summary = self.trace_id_to_last_summary.entry(trace_id).or_default();
            let summary_diff = actual - *last_summary;
            *last_summary = actual;
            self.symbolized_graph
                .postpone_diff_update(leaf_id, summary_diff);
        }
    }

    pub fn stats(&self) -> ProcessorStats {
        ProcessorStats {
            localizer: self.localizer.stats(),
            graph: self.symbolized_graph.stats(),
            leaf_traces: self.trace_id_to_leaf_id.len(),
            ptr_to_addr: self.ptr_id_to_addr_map.len(),
        }
    }

    async fn symbolize_new_addrs(&mut self, snapshot: &Snapshot) {
        let mut tasks = Vec::with_capacity(snapshot.ptr_ids.len());
        for pointer in &snapshot.ptr_ids {
            let symbolizer = Arc::clone(&self.symbolizer);
            let addr = pointer.ptr_addr;
            tasks.push(tokio::spawn(async move {
                let read_lock = symbolizer.read().await;
                (addr, read_lock.lookup_symbol(addr).await)
            }));
        }
        for task in tasks {
            let (addr, lookup) = task.await.expect("symbol lookup task failed");
            let frame = match lookup {
                Ok(frame) => frame,
                Err(err) => {
                    log::info!("Failed to find frame for addr: {addr:x}, err: {err}");
                    SymbolizedFrame {
                        symbol_name: "unknown".to_owned(),
                        library_name: Arc::new("unknown".to_owned()),
                        inlined: Vec::new(),
                        offset: 0,
                    }
                }
            };
            self.localizer.process_symbolized_frame(addr, frame);
        }
    }

    async fn process_stacktraces(&mut self, snapshot: &Snapshot) {
        for pointer in &snapshot.ptr_ids {
            self.ptr_id_to_addr_map
                .insert(pointer.ptr_id, pointer.ptr_addr);
        }

        self.symbolize_new_addrs(snapshot).await;

        let mut localized_trace = Vec::new();
        let mut addrs = Vec::new();

        for stacktrace in &snapshot.stacktraces {
            localized_trace.clear();
            addrs.clear();

            let trace_id = stacktrace.trace_id.expect("validated snapshot");
            addrs.extend(
                stacktrace
                    .ptr_id
                    .iter()
                    .rev()
                    .map(|id| self.ptr_id_to_addr_map[id]),
            );
            // Check if it is a memhawk trace
            if trace_id.kind() == TraceKind::MemHawk {
                localized_trace.push(MEMHAWK_ROOT_LOCALIZED_ID);
            }

            for &addr in &addrs {
                let range = self.get_localized_range(addr).await;
                self.localizer
                    .append_localized_range(&range, &mut localized_trace);
            }

            let leaf_node = self.symbolized_graph.construct_path(&localized_trace);
            self.trace_id_to_leaf_id.insert(trace_id, leaf_node);
        }
    }

    async fn get_localized_range(&mut self, addr: u64) -> VecRange {
        if let Some(range) = self.localizer.get_frame_range(addr) {
            return *range;
        }
        log::warn!("Got addr with unknown symbol, performing additional lookup");
        let frame = match self.symbolizer.read().await.lookup_symbol(addr).await {
            Ok(frame) => frame,
            Err(err) => {
                log::warn!("Failed to find frame for addr: {addr:x}, err: {err}");
                SymbolizedFrame {
                    symbol_name: "unknown".to_owned(),
                    library_name: Arc::new("unknown".to_owned()),
                    inlined: Vec::new(),
                    offset: 0,
                }
            }
        };
        self.localizer.process_symbolized_frame(addr, frame)
    }
}
