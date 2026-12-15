use std::{future::Future, io, pin::Pin};

use anyhow::{Context, ensure};
use memhawk_core::proto::schema::{ProfilingState, Snapshot};

use super::{CheckpointStore, IncompleteMarker, RowSink, StopReason};
use crate::{processor::Processor, proto::ProtoReader};

pub(super) async fn replay<W: RowSink, S: CheckpointStore>(
    reader: &mut ProtoReader,
    processor: &mut Processor,
    sink: &mut W,
    marker: &mut IncompleteMarker<'_, S>,
    mut interrupt: Pin<&mut impl Future<Output = io::Result<()>>>,
) -> anyhow::Result<StopReason> {
    let resume_after_snapshot = processor.last_applied_sequence();
    let mut last_applied_snapshot = 0u64;

    loop {
        let snapshot = tokio::select! {
            biased; // check interrupt first
            result = &mut interrupt => {
                result.context("waiting for a stop signal")?;
                return Ok(StopReason::Interrupted);
            }
            result = reader.read_message::<Snapshot>() => result?,
        };
        let Some(snapshot) = snapshot else {
            break;
        };

        let expected = last_applied_snapshot
            .checked_add(1)
            .context("snapshot sequence overflow")?;
        ensure!(
            snapshot.sequence_id == expected,
            "expected file snapshot {expected}, found {}",
            snapshot.sequence_id
        );
        last_applied_snapshot = expected;

        if last_applied_snapshot <= resume_after_snapshot {
            // skip already applied snapshots
            continue;
        }

        let update = processor.process(&snapshot).await?;
        marker.write().await?;
        sink.send(update).await?;

        // nothing should follow the last snapshot of the profile
        if snapshot.profiling_state() == ProfilingState::Finished {
            log::info!("The profile is finished at snapshot {last_applied_snapshot}");
            return Ok(StopReason::Finished);
        }
    }

    ensure!(
        last_applied_snapshot >= resume_after_snapshot,
        "profile ends at snapshot {last_applied_snapshot}, before saved snapshot {resume_after_snapshot}"
    );

    if reader.waiting_timed_out() {
        return Ok(StopReason::WaitingTimeout);
    }
    Ok(match reader.torn_tail() {
        Some(torn) => StopReason::Torn(torn),
        None => StopReason::EndOfInput,
    })
}
