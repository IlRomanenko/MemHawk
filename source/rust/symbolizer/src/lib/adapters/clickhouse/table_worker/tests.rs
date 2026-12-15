use std::time::{Duration, Instant};

use clickhouse::Client;
use clickhouse::test::{
    Mock,
    handlers::{failure, record},
    status::{INTERNAL_SERVER_ERROR, SERVICE_UNAVAILABLE},
};
use tokio::time::timeout;
use tokio_util::task::TaskTracker;

use super::super::schema::StacktraceRow;

use super::{FLUSH_PERIOD, MAX_ROWS_PER_INSERT, TableWorker};

const READ_TIMEOUT: Duration = Duration::from_secs(10);

fn row(leaf_node_id: u32) -> StacktraceRow {
    StacktraceRow {
        process_id: 1,
        leaf_node_id,
        path: vec![0, leaf_node_id],
    }
}

fn leaves(rows: &[StacktraceRow]) -> Vec<u32> {
    rows.iter().map(|row| row.leaf_node_id).collect()
}

/// A worker for a mocked ClickHouse.
async fn worker(mock: &Mock, capacity: usize) -> TableWorker<StacktraceRow> {
    let tracker = TaskTracker::new();
    TableWorker::new(
        &tracker,
        Client::default().with_url(mock.url()),
        "stacktraces",
        capacity,
    )
}

#[tokio::test]
async fn queued_rows_are_inserted_after_the_period_without_new_rows() {
    let mock = Mock::new();
    let inserted = mock.add(record::<StacktraceRow>());
    let mut worker = worker(&mock, 2).await;
    let started = Instant::now();
    worker.send(vec![row(1), row(2)]).await.unwrap();

    let rows = timeout(FLUSH_PERIOD * 4, inserted.collect::<Vec<_>>())
        .await
        .expect("rows were not inserted while no more arrived");
    assert!(started.elapsed() >= FLUSH_PERIOD);
    assert_eq!(leaves(&rows), [1, 2]);
    worker.finish().await.unwrap();
}

#[tokio::test]
async fn rows_that_keep_coming_are_inserted_together_after_a_quiet_second() {
    let mock = Mock::new();
    let inserted = mock.add(record::<StacktraceRow>());
    let mut worker = worker(&mock, 4).await;
    // Each batch arrives before the period of the previous one is over.
    for leaf in 1..=4 {
        worker.send(vec![row(leaf)]).await.unwrap();
        tokio::time::sleep(FLUSH_PERIOD / 5).await;
    }

    let rows = timeout(FLUSH_PERIOD * 4, inserted.collect::<Vec<_>>())
        .await
        .expect("rows were not inserted");
    assert_eq!(leaves(&rows), [1, 2, 3, 4]);
    worker.finish().await.unwrap();
}

#[tokio::test]
async fn finish_waits_for_the_queued_rows_and_then_refuses_more() {
    let mock = Mock::new();
    let inserted = mock.add(record::<StacktraceRow>());
    let mut worker = worker(&mock, 2).await;
    worker.send(vec![row(1), row(2)]).await.unwrap();
    worker.send(vec![row(3)]).await.unwrap();

    // It returns once the INSERT was answered, not when the rows were queued.
    worker.finish().await.unwrap();
    assert_eq!(leaves(&inserted.collect::<Vec<_>>().await), [1, 2, 3]);

    // A second call does nothing, and nothing is accepted any more.
    worker.finish().await.unwrap();
    let error = worker.send(vec![row(4)]).await.unwrap_err();
    assert!(
        error
            .to_string()
            .contains("sent after its worker was stopped"),
        "{error:#}"
    );
}

#[tokio::test]
async fn empty_batch_is_not_sent() {
    let mock = Mock::new();
    let inserted = mock.add(record::<StacktraceRow>());
    let mut worker = worker(&mock, 2).await;
    worker.send(Vec::new()).await.unwrap();
    tokio::time::sleep(FLUSH_PERIOD * 2).await;
    worker.send(vec![row(1)]).await.unwrap();
    worker.finish().await.unwrap();

    // The first INSERT holds these rows only: the empty batch made no request of its own.
    assert_eq!(leaves(&inserted.collect::<Vec<_>>().await), [1]);
}

#[tokio::test]
async fn batch_at_the_row_limit_is_inserted_at_once() {
    let mock = Mock::new();
    let inserted = mock.add(record::<StacktraceRow>());
    let mut worker = worker(&mock, 2).await;
    let rows: Vec<_> = (1..=MAX_ROWS_PER_INSERT as u32).map(row).collect();
    worker.send(rows).await.unwrap();

    let inserted = timeout(READ_TIMEOUT, inserted.collect::<Vec<_>>())
        .await
        .expect("the batch was not inserted before the period");
    assert_eq!(inserted.len(), MAX_ROWS_PER_INSERT as usize);
    worker.finish().await.unwrap();
}

#[tokio::test]
async fn failed_insert_is_reported_by_finish_with_its_cause() {
    let mock = Mock::new();
    mock.add(failure(SERVICE_UNAVAILABLE));
    let mut worker = worker(&mock, 2).await;
    worker.send(vec![row(1)]).await.unwrap();

    let error = worker.finish().await.unwrap_err();
    let error = format!("{error:#}");
    assert!(error.contains("committing stacktraces"), "{error}");
    assert!(error.contains("Service Unavailable"), "{error}");
}

#[tokio::test]
async fn cancelled_finish_can_still_report_the_insert_error() {
    let mock = Mock::new();
    mock.add(failure(SERVICE_UNAVAILABLE));
    let mut worker = worker(&mock, 2).await;
    worker.send(vec![row(1)]).await.unwrap();

    // Poll finish until it closes the queue and waits for the worker, then drop the future.
    tokio::select! {
        biased;
        result = worker.finish() => panic!("worker finished before cancellation: {result:?}"),
        () = std::future::ready(()) => {}
    }

    let error = worker.finish().await.unwrap_err();
    let error = format!("{error:#}");
    assert!(error.contains("committing stacktraces"), "{error}");
    assert!(error.contains("Service Unavailable"), "{error}");
}

#[tokio::test]
async fn stopped_worker_is_reported_by_the_next_send_with_its_cause() {
    let mock = Mock::new();
    mock.add(failure(INTERNAL_SERVER_ERROR));
    let mut worker = worker(&mock, 1).await;
    worker.send(vec![row(1)]).await.unwrap();

    // The worker fails on the first batch. The next send that finds it gone reports the cause
    // instead of "channel closed"; until then rows are queued as usual.
    let error = timeout(READ_TIMEOUT, async {
        loop {
            tokio::time::sleep(Duration::from_millis(20)).await;
            if let Err(error) = worker.send(vec![row(2)]).await {
                break error;
            }
        }
    })
    .await
    .expect("the worker did not stop");
    let error = format!("{error:#}");
    assert!(error.contains("Internal Server Error"), "{error}");
    assert!(error.contains("stacktraces"), "{error}");
    assert!(!error.contains("channel closed"), "{error}");
    assert!(worker.finish().await.is_err());
}
