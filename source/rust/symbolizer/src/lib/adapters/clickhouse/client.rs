use anyhow::Context;
use tokio_util::task::TaskTracker;

use super::{schema::*, table_worker::TableWorker};
use crate::{processor::ProfileUpdate, usecases::import::RowSink};

pub struct ClickhouseClient {
    client: clickhouse::Client,
    raw_data_worker: TableWorker<RawDataRow>,
    timeseries_worker: TableWorker<TimeseriesRow>,
    localized_name_worker: TableWorker<LocalizedNameRow>,
    stacktraces_worker: TableWorker<StacktraceRow>,
}

const TABLES: [&str; 4] = ["raw_data", "timeseries", "localized_name", "stacktraces"];
const VIEWS: [&str; 1] = ["memory_peaks"];

impl ClickhouseClient {
    pub fn new(task_tracker: &TaskTracker, url: &str, user: &str, password: &str) -> Self {
        let client = clickhouse::Client::default()
            .with_url(url)
            .with_user(user)
            .with_password(password)
            .with_database("profiling");

        ClickhouseClient {
            client: client.clone(),
            raw_data_worker: TableWorker::new(task_tracker, client.clone(), "raw_data", 2),
            timeseries_worker: TableWorker::new(task_tracker, client.clone(), "timeseries", 2),
            localized_name_worker: TableWorker::new(
                task_tracker,
                client.clone(),
                "localized_name",
                2,
            ),
            stacktraces_worker: TableWorker::new(task_tracker, client.clone(), "stacktraces", 2),
        }
    }
}

impl RowSink for ClickhouseClient {
    async fn clear(&mut self, process_id: i32) -> anyhow::Result<()> {
        for table in TABLES.into_iter().chain(VIEWS) {
            let query = format!("DELETE FROM profiling.{table} WHERE process_id == ?");
            self.client
                .query(&query)
                .bind(process_id)
                .execute()
                .await
                .with_context(|| format!("clearing {table}"))?;
            log::info!("Cleared {table}");
        }
        Ok(())
    }

    async fn send(&mut self, update: ProfileUpdate) -> anyhow::Result<()> {
        let update = UpdateData::from(update);
        self.raw_data_worker.send(update.raw_data).await?;
        self.timeseries_worker.send(update.timeseries).await?;
        self.localized_name_worker
            .send(update.localized_names)
            .await?;
        self.stacktraces_worker.send(update.stacktraces).await?;
        Ok(())
    }

    async fn finish(&mut self) -> anyhow::Result<()> {
        let (raw_data, timeseries, localized_name, stacktraces) = tokio::join!(
            self.raw_data_worker.finish(),
            self.timeseries_worker.finish(),
            self.localized_name_worker.finish(),
            self.stacktraces_worker.finish(),
        );
        let mut failure = None;
        for (table, result) in
            TABLES
                .iter()
                .zip([raw_data, timeseries, localized_name, stacktraces])
        {
            if let Err(error) = result {
                log::error!("Failed to finish inserts into {table}: {error:#}");
                failure = failure.or(Some(error));
            }
        }
        failure.map_or(Ok(()), Err)
    }
}

#[cfg(test)]
mod tests;
