use clickhouse::test::{Mock, handlers::record_ddl};
use tokio_util::task::TaskTracker;

use super::{ClickhouseClient, RowSink};

fn client(mock: &Mock) -> ClickhouseClient {
    let tracker = TaskTracker::new();
    ClickhouseClient::new(&tracker, mock.url(), "user", "password")
}

fn table_of(query: &str) -> &str {
    query
        .strip_prefix("DELETE FROM profiling.")
        .unwrap()
        .split(' ')
        .next()
        .unwrap()
}

#[tokio::test]
async fn clear_deletes_the_five_tables_one_after_another() {
    let mock = Mock::new();
    let deletes: Vec<_> = (0..5).map(|_| mock.add(record_ddl())).collect();
    client(&mock).clear(7).await.unwrap();

    let mut queries = Vec::new();
    for delete in deletes {
        queries.push(delete.query().await);
    }
    assert_eq!(
        queries
            .iter()
            .map(|query| table_of(query))
            .collect::<Vec<_>>(),
        [
            "raw_data",
            "timeseries",
            "localized_name",
            "stacktraces",
            "memory_peaks"
        ]
    );
    // The client formats the bound process id into the statement.
    assert!(
        queries
            .iter()
            .all(|query| query.ends_with("WHERE process_id == 7"))
    );
}
