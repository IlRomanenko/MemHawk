use std::time::Duration;

use anyhow::{Context, Result, bail};
use clickhouse::{Client, RowOwned, RowWrite, inserter::Inserter};
use tokio::{sync::mpsc, task::JoinHandle, time::timeout};
use tokio_util::task::TaskTracker;

pub const FLUSH_PERIOD: Duration = Duration::from_secs(1);
pub const MAX_ROWS_PER_INSERT: u64 = 750_000;
pub const MAX_BYTES_PER_INSERT: u64 = 50_000_000;

pub struct TableWorker<T> {
    tx: Option<mpsc::Sender<Vec<T>>>,
    task: Option<JoinHandle<Result<()>>>,
    failure: Option<anyhow::Error>,
    table: &'static str,
}

impl<T> TableWorker<T>
where
    T: RowOwned + RowWrite + Send + Sync,
{
    pub fn new(
        task_tracker: &TaskTracker,
        client: Client,
        table: &'static str,
        capacity: usize,
    ) -> Self {
        let (tx, rx) = mpsc::channel(capacity);
        let task = task_tracker.spawn(async move {
            let sender = MsgsSender::new(client, table, rx);
            sender.start().await
        });
        Self {
            tx: Some(tx),
            task: Some(task),
            failure: None,
            table,
        }
    }

    pub async fn send(&mut self, rows: Vec<T>) -> Result<()> {
        let Some(tx) = &self.tx else {
            bail!("rows for {} sent after its worker was stopped", self.table);
        };
        if tx.send(rows).await.is_ok() {
            return Ok(());
        }

        self.wait_for_worker().await;
        if let Some(error) = &self.failure {
            bail!("{error:#}");
        }
        bail!(
            "the worker for table {} stopped before all rows were sent",
            self.table
        );
    }

    pub async fn finish(&mut self) -> Result<()> {
        drop(self.tx.take());
        self.wait_for_worker().await;
        self.failure.take().map_or(Ok(()), Err)
    }

    async fn wait_for_worker(&mut self) {
        if let Some(task) = &mut self.task {
            self.failure = task
                .await
                .with_context(|| format!("waiting for the worker for table {}", self.table))
                .and_then(|result| result)
                .err();
            self.task = None;
        }
    }
}

struct MsgsSender<T> {
    inserter: Inserter<T>,
    table: &'static str,
    rx: mpsc::Receiver<Vec<T>>,
}

impl<T> MsgsSender<T>
where
    T: RowOwned + RowWrite + Send + Sync,
{
    fn new(client: Client, table: &'static str, rx: mpsc::Receiver<Vec<T>>) -> Self {
        let inserter = client
            .inserter::<T>(table)
            .with_max_bytes(MAX_BYTES_PER_INSERT)
            .with_max_rows(MAX_ROWS_PER_INSERT)
            .with_period(Some(FLUSH_PERIOD));
        Self {
            inserter,
            table,
            rx,
        }
    }

    async fn start(mut self) -> Result<()> {
        let table = self.table;
        loop {
            let delay = self.inserter.time_left().unwrap_or(FLUSH_PERIOD);
            let batch = match timeout(delay, self.rx.recv()).await {
                Ok(batch) => batch,
                Err(_) => {
                    self.inserter
                        .force_commit()
                        .await
                        .with_context(|| format!("committing idle {table}"))?;
                    continue;
                }
            };

            let Some(rows) = batch else { break };
            self.send_msg(rows)
                .await
                .with_context(|| format!("inserting into {table}"))?;
        }

        self.inserter
            .end()
            .await
            .with_context(|| format!("committing {table}"))?;
        log::info!("Stopped sender for table {table}");
        Ok(())
    }

    async fn send_msg(&mut self, rows: Vec<T>) -> Result<()> {
        for row in rows {
            self.inserter.write(&row).await?;
        }
        self.inserter.commit().await?;
        Ok(())
    }
}

#[cfg(test)]
mod tests;
