use std::{future::Future, io};

use anyhow::Context;
use tokio_util::task::TaskTracker;

use super::{Options, ReplayOptions, Summary, import_profile};
use crate::{
    adapters::{ClickhouseClient, PostgresClient},
    proto::{ProtoReader, read_header},
};

/// Import a profile and flush all pending writes before returning.
/// An interrupt before the process header is read returns Ok(None).
pub async fn run(
    options: Options,
    interrupt: impl Future<Output = io::Result<()>>,
) -> anyhow::Result<Option<Summary>> {
    tokio::pin!(interrupt);
    let mut reader = ProtoReader::new(&options.filename, options.waiting_timeout).await?;
    let process_info = tokio::select! {
        biased; // check interrupt first
        result = &mut interrupt => {
            result.context("waiting for a stop signal")?;
            return Ok(None);
        }
        result = read_header(&mut reader) => result?,
    };

    let pid = i32::try_from(process_info.pid).context("profile PID exceeds Int32")?;
    let start_timestamp = i64::try_from(process_info.start_timestamp)
        .context("profile start timestamp exceeds Int64")?;
    log::info!(
        "Sampling interval: {} bytes",
        process_info.sampling_interval_bytes
    );
    if let Some(zone) = &process_info.time_zone {
        log::info!(
            "Capture time zone {} (UTC offset {} s)",
            zone.name,
            zone.seconds_offset
        );
    }

    let mut postgres_client = PostgresClient::new(
        &options.postgres.user,
        &options.postgres.password,
        options.postgres.port,
    )
    .await?;
    let process_id = postgres_client
        .get_process_id(
            &process_info.process_short_name,
            pid,
            start_timestamp,
            process_info.sampling_interval_bytes,
            process_info.time_zone.as_ref(),
        )
        .await?;

    log::info!("Got process_id: {process_id}");

    let tracker = TaskTracker::new();
    let mut clickhouse = ClickhouseClient::new(
        &tracker,
        &options.clickhouse.url,
        &options.clickhouse.user,
        &options.clickhouse.password,
    );
    let result = import_profile(
        &mut reader,
        &mut postgres_client,
        &mut clickhouse,
        &ReplayOptions {
            process_id,
            force: options.force,
            sysroot: options.sysroot,
            with_location: options.with_location,
        },
        interrupt.as_mut(),
    )
    .await;
    // A restore or clear error can return before the sink has been finished.
    drop(clickhouse);
    tracker.close();
    tracker.wait().await;
    result.map(Some)
}
