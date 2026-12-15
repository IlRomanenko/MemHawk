use memhawk_core::proto::schema::{AllocSummary, Snapshot, TraceId, TracedAllocSummary};

use super::super::schema::{UpdateData, ValueType};
use crate::processor::Processor;

const PROCESS_ID: i32 = 42;
const TIMESTAMP: u64 = 123_456_789;

fn summary(trace_id: TraceId, size: i64) -> TracedAllocSummary {
    TracedAllocSummary {
        trace_id: Some(trace_id),
        actual: Some(AllocSummary {
            size,
            active: 1,
            ..Default::default()
        }),
    }
}

#[tokio::test]
async fn rows_carry_the_sequence_and_the_cumulative_values_of_their_snapshot() {
    // The rows are what ClickHouse receives for a profile update.
    fn active_sizes(rows: &UpdateData) -> Vec<(u32, i64)> {
        let mut sizes: Vec<_> = rows
            .raw_data
            .iter()
            .filter(|row| matches!(row.value_type, ValueType::ActiveSize))
            .map(|row| (row.leaf_node_id, row.value))
            .collect();
        sizes.sort_unstable();
        sizes
    }

    let mut processor = Processor::new(PROCESS_ID, None, false);
    let mut snapshot = Snapshot {
        timestamp: TIMESTAMP,
        sequence_id: 1,
        changed: vec![summary(TraceId::default(), 100)],
        ..Default::default()
    };
    let first: UpdateData = processor.process(&snapshot).await.unwrap().into();

    snapshot.sequence_id = 2;
    snapshot.timestamp = TIMESTAMP + 1;
    snapshot.changed = vec![summary(TraceId::default(), 60)];
    let second: UpdateData = processor.process(&snapshot).await.unwrap().into();

    snapshot.sequence_id = 3;
    // A snapshot may carry the timestamp of the one before it.
    snapshot.changed = vec![summary(TraceId::default(), 90)];
    let third: UpdateData = processor.process(&snapshot).await.unwrap().into();

    for (update, sequence) in [(&first, 1), (&second, 2), (&third, 3)] {
        assert_eq!(update.raw_data.len(), 5);
        assert!(
            update
                .raw_data
                .iter()
                .all(|row| row.snapshot_sequence == sequence),
            "raw_data of snapshot {sequence}"
        );
        assert!(
            update
                .timeseries
                .iter()
                .all(|row| row.snapshot_sequence == sequence),
            "timeseries of snapshot {sequence}"
        );
    }
    // The rows are cumulative values of one growing and shrinking trace.
    let leaf = active_sizes(&first)[0].0;
    assert_eq!(
        (
            active_sizes(&first),
            active_sizes(&second),
            active_sizes(&third)
        ),
        (vec![(leaf, 100)], vec![(leaf, 60)], vec![(leaf, 90)])
    );
    let nanos = |update: &UpdateData| update.timeseries[0].timestamp.unix_timestamp_nanos();
    assert_eq!(nanos(&first), i128::from(TIMESTAMP));
    assert_eq!(nanos(&second), i128::from(TIMESTAMP + 1));
    // The third snapshot kept the timestamp of the second one.
    assert_eq!(nanos(&third), i128::from(TIMESTAMP + 1));
}
