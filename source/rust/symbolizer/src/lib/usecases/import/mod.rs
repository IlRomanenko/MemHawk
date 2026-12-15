use std::{future::Future, io, pin::Pin};

use anyhow::Context;

use crate::{
    processor::{Processor, ProfileUpdate, RestorableState},
    proto::ProtoReader,
};

mod options;
mod replay;
mod run;

pub use crate::proto::TornTail;
pub use options::{ClickhouseConfig, Options, PostgresConfig};
use replay::replay;
pub use run::run;

pub(crate) trait CheckpointStore {
    async fn load(&mut self, process_id: i32) -> anyhow::Result<Option<Vec<u8>>>;
    async fn save(&mut self, process_id: i32, state: &[u8]) -> anyhow::Result<()>;
}

pub(crate) trait RowSink {
    async fn send(&mut self, update: ProfileUpdate) -> anyhow::Result<()>;
    async fn clear(&mut self, process_id: i32) -> anyhow::Result<()>;
    async fn finish(&mut self) -> anyhow::Result<()>;
}

struct ReplayOptions {
    process_id: i32,
    force: bool,
    sysroot: Option<String>,
    with_location: bool,
}

#[derive(Debug, PartialEq, Eq)]
pub enum StopReason {
    Finished,
    EndOfInput,
    Torn(TornTail),
    WaitingTimeout,
    Interrupted,
}

#[derive(Debug, PartialEq, Eq)]
pub struct Summary {
    pub resumed_after: u64,
    pub last_applied: u64,
    pub checkpoint_saved: bool,
    pub stop: StopReason,
}

struct IncompleteMarker<'a, S> {
    store: &'a mut S,
    process_id: i32,
    written: bool,
}

impl<S: CheckpointStore> IncompleteMarker<'_, S> {
    async fn write(&mut self) -> anyhow::Result<()> {
        if !self.written {
            self.store
                .save(self.process_id, RestorableState::INCOMPLETE_CHECKPOINT)
                .await?;
            self.written = true;
        }
        Ok(())
    }
}

async fn import_profile<S: CheckpointStore, W: RowSink>(
    reader: &mut ProtoReader,
    store: &mut S,
    sink: &mut W,
    options: &ReplayOptions,
    interrupt: Pin<&mut impl Future<Output = io::Result<()>>>,
) -> anyhow::Result<Summary> {
    let mut marker = IncompleteMarker {
        store,
        process_id: options.process_id,
        written: false,
    };

    let mut processor = create_processor(options, &mut marker, sink).await?;
    let resumed_after = processor.last_applied_sequence();
    if resumed_after != 0 {
        log::info!("Resuming after snapshot {resumed_after}: the snapshots before it are skipped");
    }

    let replayed = replay(reader, &mut processor, sink, &mut marker, interrupt).await;
    let last_applied = processor.last_applied_sequence();
    let stop = match replayed {
        Ok(stop) => stop,
        Err(error) => {
            // Flush all inflight clickhouse updates
            if let Err(flush_error) = sink.finish().await {
                log::error!("ClickHouse flush after the failed import: {flush_error:#}");
            }
            return Err(error);
        }
    };

    sink.finish().await?;
    log::info!("Processor stats: {:?}", processor.stats());

    let checkpoint_saved = marker.written;
    if checkpoint_saved {
        // Replace stub checkpoint with real checkpoint value
        let checkpoint = processor.save().await.encode_checkpoint();
        marker
            .store
            .save(options.process_id, &checkpoint)
            .await
            .context("saving the checkpoint")?;
    }
    Ok(Summary {
        resumed_after,
        last_applied,
        checkpoint_saved,
        stop,
    })
}

async fn create_processor<S: CheckpointStore, W: RowSink>(
    options: &ReplayOptions,
    marker: &mut IncompleteMarker<'_, S>,
    sink: &mut W,
) -> anyhow::Result<Processor> {
    let saved_state = if options.force {
        None
    } else {
        marker.store.load(options.process_id).await?
    };
    match saved_state {
        Some(state) => {
            let checkpoint = RestorableState::decode_checkpoint(&state)?;
            Processor::restore(checkpoint, options.sysroot.clone()).await
        }
        None => {
            if options.force {
                log::info!("Force mode. Rebuilding the ClickHouse profile");
            }
            marker.write().await?;
            sink.clear(options.process_id).await?;
            Ok(Processor::new(
                options.process_id,
                options.sysroot.clone(),
                options.with_location,
            ))
        }
    }
}

#[cfg(test)]
mod tests;
