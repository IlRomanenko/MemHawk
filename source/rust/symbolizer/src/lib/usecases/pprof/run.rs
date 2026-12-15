use std::{fs::OpenOptions, io::Write};

use anyhow::{Context, ensure};
use flate2::{Compression, write::GzEncoder};
use memhawk_core::{
    localizer::ROOT_LOCALIZED_ID,
    proto::schema::{ProfilingState, Snapshot},
};
use prost::Message;

use super::Options;
use super::heap::Heap;

use crate::{
    processor::Processor,
    proto::{ProtoReader, read_header},
};

/// Write a gzip-compressed pprof profile to a new file.
pub async fn export(options: Options) -> anyhow::Result<()> {
    let mut reader = ProtoReader::new(&options.filename, None).await?;
    let header = read_header(&mut reader).await?;
    let snapshot_sequence = options.snapshot;
    let output = &options.output;

    let mut processor = Processor::new(0, options.sysroot, true);
    let mut heap = Heap::default();
    let mut selected = None;
    let mut root_size = 0;
    while let Some(snapshot) = reader.read_message::<Snapshot>().await? {
        let update = processor.process(&snapshot).await?;
        if let Some(root) = update.frames.get(&ROOT_LOCALIZED_ID) {
            root_size = root.total_value.size;
        }
        let size = snapshot
            .total
            .as_ref()
            .map_or(root_size, |total| total.size);
        let select = match snapshot_sequence {
            Some(sequence) => sequence == snapshot.sequence_id,
            None => selected.is_none_or(|(peak_size, _, _)| size >= peak_size),
        };
        if select {
            selected = Some((
                size,
                snapshot.sequence_id,
                i64::try_from(snapshot.timestamp)?,
            ));
        }
        heap.apply(update, select);
        // The finished snapshot is the last one of a profile.
        if snapshot_sequence == Some(snapshot.sequence_id)
            || snapshot.profiling_state() == ProfilingState::Finished
        {
            break;
        }
    }
    if let Some(sequence) = snapshot_sequence {
        let last_sequence = processor.last_applied_sequence();
        ensure!(
            last_sequence == sequence,
            "profile is missing snapshot {sequence} (last applied sequence {last_sequence})"
        );
    }
    let (_, sequence, timestamp) = selected.context("profile has no snapshots")?;
    if reader.torn_tail().is_some() {
        log::warn!("The capture ends inside a frame. Exporting complete snapshot {sequence}.");
    }
    let profile = heap.build(timestamp, header.sampling_interval_bytes)?;

    let mut encoder = GzEncoder::new(Vec::new(), Compression::default());
    encoder.write_all(&profile.encode_to_vec())?;
    let encoded = encoder.finish()?;
    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(output)
        .with_context(|| format!("creating {}", output.display()))?;
    file.write_all(&encoded)
        .with_context(|| format!("writing {}", output.display()))?;
    Ok(())
}
