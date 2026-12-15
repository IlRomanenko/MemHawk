use std::collections::BTreeMap;

use anyhow::Context;
use memhawk_core::{
    graph::NodeId,
    localizer::{
        LocalizedFrameId, LocalizedName, MEMHAWK_ROOT_LOCALIZED_ID, ROOT_LOCALIZED_ID,
        UNKNOWN_LOCALIZED_ID,
    },
    proto::schema::AllocSummary,
};
use rustc_hash::FxHashMap;

use super::{builder::ProfileBuilder, wire};
use crate::processor::ProfileUpdate;

#[derive(Default)]
pub(super) struct Heap {
    names: FxHashMap<LocalizedFrameId, LocalizedName>,
    stacktraces: FxHashMap<NodeId, Vec<LocalizedFrameId>>,
    selected: BTreeMap<NodeId, AllocSummary>,
    pending: FxHashMap<NodeId, AllocSummary>,
}

impl Heap {
    pub(super) fn apply(&mut self, update: ProfileUpdate, select: bool) {
        self.names
            .extend(update.names.into_iter().map(|(name, id)| (id, name)));
        self.stacktraces.extend(
            update
                .stacktraces
                .into_iter()
                .map(|stack| (stack.leaf, stack.path)),
        );
        self.pending.extend(update.leaves);
        if select {
            self.selected.extend(self.pending.drain());
        }
    }

    pub(super) fn build(
        self,
        time_nanos: i64,
        sampling_interval: u32,
    ) -> anyhow::Result<wire::Profile> {
        let mut builder = ProfileBuilder::new(time_nanos, sampling_interval);
        for (leaf, summary) in self.selected {
            let values = [
                summary.total_count as i64,
                summary.total_bytes as i64,
                summary.active,
                summary.size,
            ];
            if values == [0; 4] {
                continue;
            }
            let path = self
                .stacktraces
                .get(&leaf)
                .context("missing stacktraces for heap sample")?;
            let path = path.strip_prefix(&[ROOT_LOCALIZED_ID]).unwrap_or(path);
            if path.starts_with(&[MEMHAWK_ROOT_LOCALIZED_ID]) {
                continue;
            }

            let mut locations = Vec::new();
            for label in path.iter().rev() {
                let name = self
                    .names
                    .get(label)
                    .context("missing name for heap frame")?;
                locations.push(builder.location(*label, name));
            }
            if locations.is_empty() {
                let unknown = self
                    .names
                    .get(&UNKNOWN_LOCALIZED_ID)
                    .context("missing unknown frame")?;
                locations.push(builder.location(UNKNOWN_LOCALIZED_ID, unknown));
            }
            builder.push_sample(wire::Sample {
                location_id: locations,
                value: values.to_vec(),
                ..Default::default()
            });
        }
        Ok(builder.finish())
    }
}

#[cfg(test)]
mod tests;
