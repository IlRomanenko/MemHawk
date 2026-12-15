use memhawk_core::{
    localizer::{ROOT_LOCALIZED_ID, UNKNOWN_LOCALIZED_ID},
    proto::schema::{
        AllocSummary, Snapshot, Stacktrace, StacktracePtr, TraceId, TraceKind, TracedAllocSummary,
    },
};

use super::{Processor, ProfileUpdate, RestorableState};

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

/// The active size of every stacktrace whose own allocations changed, by leaf node.
fn active_sizes(update: &ProfileUpdate) -> Vec<(u32, i64)> {
    let mut sizes: Vec<_> = update
        .leaves
        .iter()
        .map(|(leaf, summary)| ((*leaf).into(), summary.size))
        .collect();
    sizes.sort_unstable();
    sizes
}

#[tokio::test]
async fn applies_cumulative_summaries_at_the_same_timestamp() {
    let mut processor = Processor::new(PROCESS_ID, None, false);
    let trace_id = TraceId::default();
    let mut snapshot = Snapshot {
        timestamp: TIMESTAMP,
        sequence_id: 1,
        changed: vec![summary(trace_id, 100)],
        ..Default::default()
    };

    let first = processor.process(&snapshot).await.unwrap();
    assert_eq!(first.process_id, PROCESS_ID);
    assert_eq!(first.sequence, 1);
    assert_eq!(first.stacktraces.len(), 1);
    let stack = &first.stacktraces[0];
    assert_eq!(stack.path, [ROOT_LOCALIZED_ID, UNKNOWN_LOCALIZED_ID]);
    let leaf = u32::from(stack.leaf);
    assert_eq!(active_sizes(&first), [(leaf, 100)]);
    assert!(
        first.names.iter().any(|(name, frame_id)| {
            *frame_id == UNKNOWN_LOCALIZED_ID && name.name == "unknown"
        })
    );

    snapshot.sequence_id = 2;
    snapshot.changed = vec![summary(trace_id, 60)];
    let second = processor.process(&snapshot).await.unwrap();
    assert_eq!(processor.last_applied_sequence(), 2);
    assert_eq!(second.process_id, PROCESS_ID);
    assert_eq!(active_sizes(&second), [(leaf, 60)]);
    assert!(second.stacktraces.is_empty());
    assert!(second.names.is_empty());
    // A snapshot may carry the timestamp of the one before it.
    assert_eq!(
        second.timestamp.unix_timestamp_nanos(),
        i128::from(TIMESTAMP)
    );
    let frame = second.frames.get(&UNKNOWN_LOCALIZED_ID).unwrap();
    assert_eq!(
        (
            frame.self_value.as_ref().map_or(0, |value| value.size),
            frame.total_value.size
        ),
        (60, 60)
    );
}

#[tokio::test]
async fn rejected_snapshot_can_be_corrected_and_retried() {
    let mut processor = Processor::new(PROCESS_ID, None, false);
    let trace_id = TraceId {
        value: 7,
        kind: TraceKind::Application.into(),
    };
    let mut snapshot = Snapshot {
        sequence_id: 2,
        ptr_ids: vec![StacktracePtr {
            ptr_id: 11,
            ptr_addr: 0x1000,
        }],
        stacktraces: vec![Stacktrace {
            trace_id: Some(trace_id),
            ptr_id: vec![11, 12],
        }],
        changed: vec![summary(trace_id, 100)],
        ..Default::default()
    };

    let error = processor.process(&snapshot).await.unwrap_err();
    assert!(error.to_string().contains("expected snapshot 1, found 2"));

    snapshot.sequence_id = 1;
    let error = processor.process(&snapshot).await.unwrap_err();
    assert!(format!("{error:#}").contains("references missing pointer ID 12"));
    assert_eq!(processor.last_applied_sequence(), 0);

    snapshot.ptr_ids.push(StacktracePtr {
        ptr_id: 12,
        ptr_addr: 0x2000,
    });
    let update = processor.process(&snapshot).await.unwrap();
    assert_eq!(update.stacktraces.len(), 1);
    assert_eq!(
        active_sizes(&update),
        [(u32::from(update.stacktraces[0].leaf), 100)]
    );
    assert_eq!(processor.last_applied_sequence(), 1);
}

#[tokio::test]
async fn invalid_sequence_timestamp_and_trace_kind_leave_processor_retryable() {
    let mut processor = Processor::new(PROCESS_ID, None, false);

    let error = processor.process(&Snapshot::default()).await.unwrap_err();
    assert!(error.to_string().contains("missing snapshot sequence"));

    let mut snapshot = Snapshot {
        sequence_id: 1,
        timestamp: i64::MAX as u64 + 1,
        ..Default::default()
    };
    let error = processor.process(&snapshot).await.unwrap_err();
    assert!(
        error
            .to_string()
            .contains("timestamp exceeds DateTime64(9)")
    );

    let invalid_trace = TraceId { value: 0, kind: 99 };
    snapshot.timestamp = TIMESTAMP;
    snapshot.changed = vec![summary(invalid_trace, 100)];
    let error = processor.process(&snapshot).await.unwrap_err();
    assert!(format!("{error:#}").contains("unknown trace kind"));
    assert_eq!(processor.last_applied_sequence(), 0);

    snapshot.changed = vec![summary(
        TraceId {
            value: invalid_trace.value,
            kind: TraceKind::Application.into(),
        },
        100,
    )];
    assert!(processor.process(&snapshot).await.is_ok());
    assert_eq!(processor.last_applied_sequence(), 1);
}

#[tokio::test]
async fn restored_checkpoint_skips_replayed_rows_and_continues_the_existing_trace() {
    let mut processor = Processor::new(PROCESS_ID, None, false);
    let trace_id = TraceId {
        value: 7,
        kind: TraceKind::Application.into(),
    };
    let first = Snapshot {
        sequence_id: 1,
        ptr_ids: vec![StacktracePtr {
            ptr_id: 11,
            ptr_addr: 0x1000,
        }],
        stacktraces: vec![Stacktrace {
            trace_id: Some(trace_id),
            ptr_id: vec![11],
        }],
        changed: vec![summary(trace_id, 100)],
        ..Default::default()
    };
    let update = processor.process(&first).await.unwrap();
    let leaf_id = u32::from(update.stacktraces[0].leaf);

    let checkpoint = processor.save().await.encode_checkpoint();
    let checkpoint = RestorableState::decode_checkpoint(&checkpoint).unwrap();
    let mut processor = Processor::restore(checkpoint, None).await.unwrap();
    assert_eq!(processor.last_applied_sequence(), 1);
    assert!(processor.process(&first).await.is_err());

    let second = Snapshot {
        sequence_id: 2,
        changed: vec![summary(trace_id, 125)],
        ..Default::default()
    };
    let update = processor.process(&second).await.unwrap();
    assert_eq!(active_sizes(&update), [(leaf_id, 125)]);
    assert!(update.stacktraces.is_empty());
    assert!(update.names.is_empty());
    assert_eq!(processor.last_applied_sequence(), 2);
}

/// A valid snapshot: one trace over two pointers with its first summary.
fn valid_snapshot(trace_id: TraceId) -> Snapshot {
    Snapshot {
        sequence_id: 1,
        ptr_ids: vec![
            StacktracePtr {
                ptr_id: 11,
                ptr_addr: 0x1000,
            },
            StacktracePtr {
                ptr_id: 12,
                ptr_addr: 0x2000,
            },
        ],
        stacktraces: vec![Stacktrace {
            trace_id: Some(trace_id),
            ptr_id: vec![11, 12],
        }],
        changed: vec![summary(trace_id, 100)],
        ..Default::default()
    }
}

#[tokio::test]
async fn validation_names_what_is_wrong_with_a_snapshot_and_leaves_the_state_alone() {
    let mut processor = Processor::new(PROCESS_ID, None, false);
    let trace_id = TraceId {
        value: 7,
        kind: TraceKind::Application.into(),
    };
    let valid = valid_snapshot(trace_id);
    assert!(processor.validate(&valid).is_ok());

    let mut snapshot = valid.clone();
    snapshot.ptr_ids.push(StacktracePtr {
        ptr_id: 11,
        ptr_addr: 0x3000,
    });
    assert_eq!(
        processor.validate(&snapshot).unwrap_err().to_string(),
        "pointer ID 11 is defined twice"
    );

    snapshot = valid.clone();
    snapshot.stacktraces.push(Stacktrace {
        trace_id: Some(trace_id),
        ptr_id: vec![],
    });
    assert_eq!(
        processor.validate(&snapshot).unwrap_err().to_string(),
        "trace ID TraceId { value: 7, kind: Application } is defined twice"
    );

    snapshot = valid.clone();
    snapshot.stacktraces[0].ptr_id.push(99);
    assert!(
        processor
            .validate(&snapshot)
            .unwrap_err()
            .to_string()
            .contains("references missing pointer ID 99")
    );

    snapshot = valid.clone();
    snapshot.stacktraces[0].trace_id = None;
    assert_eq!(
        processor.validate(&snapshot).unwrap_err().to_string(),
        "missing trace ID"
    );

    snapshot = valid.clone();
    snapshot.changed[0].trace_id = None;
    assert_eq!(
        processor.validate(&snapshot).unwrap_err().to_string(),
        "missing trace ID"
    );

    snapshot = valid.clone();
    snapshot.changed[0].actual = None;
    assert_eq!(
        processor.validate(&snapshot).unwrap_err().to_string(),
        "missing allocation summary for TraceId { value: 7, kind: Application }"
    );

    snapshot = valid.clone();
    snapshot.changed.push(summary(trace_id, 5));
    assert_eq!(
        processor.validate(&snapshot).unwrap_err().to_string(),
        "duplicate allocation summary for TraceId { value: 7, kind: Application }"
    );

    // Validation and failed applications left nothing behind: the snapshot still goes in whole.
    assert_eq!(processor.last_applied_sequence(), 0);
    let update = processor.process(&valid).await.unwrap();
    assert_eq!(update.stacktraces.len(), 1);
    assert_eq!(update.leaves.len(), 1);
}
