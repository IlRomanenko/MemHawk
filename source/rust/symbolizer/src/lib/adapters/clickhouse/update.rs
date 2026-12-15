use memhawk_core::proto::schema::{ValueType, value_selector};
use strum::IntoEnumIterator;

use super::schema::{LocalizedNameRow, RawDataRow, StacktraceRow, TimeseriesRow, UpdateData};
use crate::processor::ProfileUpdate;

fn prepare_timeseries(update: &mut ProfileUpdate) -> Vec<TimeseriesRow> {
    let mut result = Vec::new();

    for (frame_id, summary) in update.frames.drain() {
        for value_type in ValueType::iter() {
            result.push(TimeseriesRow {
                process_id: update.process_id,
                timestamp: update.timestamp,
                snapshot_sequence: update.sequence,
                label_id: frame_id.into(),
                value_type: value_type.into(),
                self_value: summary
                    .self_value
                    .as_ref()
                    .map_or(0, |x| value_selector(x, value_type)),
                total_value: value_selector(&summary.total_value, value_type),
            })
        }
    }

    result
}

fn prepare_stacktraces(update: &mut ProfileUpdate) -> Vec<StacktraceRow> {
    let mut result = Vec::new();
    for stacktrace in update.stacktraces.drain(..) {
        result.push(StacktraceRow {
            process_id: update.process_id,
            leaf_node_id: stacktrace.leaf.into(),
            path: stacktrace
                .path
                .into_iter()
                .map(|x| x.into())
                .collect::<Vec<_>>(),
        })
    }
    result
}

fn prepare_raw_data(update: &mut ProfileUpdate) -> Vec<RawDataRow> {
    let mut result = Vec::new();
    for value_type in ValueType::iter() {
        for (node_id, summary) in update.leaves.iter() {
            result.push(RawDataRow {
                process_id: update.process_id,
                timestamp: update.timestamp,
                snapshot_sequence: update.sequence,
                leaf_node_id: (*node_id).into(),
                value_type: value_type.into(),
                value: value_selector(summary, value_type),
            })
        }
    }
    result
}

fn prepare_localized_names(update: &mut ProfileUpdate) -> Vec<LocalizedNameRow> {
    let mut result = Vec::new();
    for (name, frame_id) in update.names.drain(..) {
        result.push(LocalizedNameRow {
            process_id: update.process_id,
            label_id: frame_id.into(),
            label: name.name,
            location: name.location,
            library: name.library.to_string(),
            frame_offset: 0,
        })
    }
    result
}

impl From<ProfileUpdate> for UpdateData {
    fn from(mut update: ProfileUpdate) -> UpdateData {
        let timeseries = prepare_timeseries(&mut update);
        let stacktraces = prepare_stacktraces(&mut update);
        let localized_names = prepare_localized_names(&mut update);
        let raw_data = prepare_raw_data(&mut update);
        UpdateData {
            raw_data,
            timeseries,
            localized_names,
            stacktraces,
        }
    }
}

#[cfg(test)]
mod tests;
