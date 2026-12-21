use memhawk_core::proto::schema::CaptureTimeZone;
use sqlx::Row;
use sqlx::postgres::PgConnectOptions;

use super::state::SavedState;
use crate::usecases::import::CheckpointStore;

pub struct PostgresClient {
    pool: sqlx::postgres::PgPool,
}

impl PostgresClient {
    pub async fn new(user: &str, password: &str, port: u16) -> anyhow::Result<Self> {
        let options = PgConnectOptions::new()
            .username(user)
            .password(password)
            .port(port);
        let pool = sqlx::postgres::PgPool::connect_with(options).await?;
        Ok(PostgresClient { pool })
    }

    pub async fn get_process_id(
        &self,
        process_name: &str,
        process_pid: i32,
        start_timestamp: i64,
        sampling_interval_bytes: u32,
        time_zone: Option<&CaptureTimeZone>,
    ) -> sqlx::Result<i32> {
        let row = sqlx::query(
            r#"
INSERT INTO profiling.processes (process_name, process_pid, start_time, sampling_interval_bytes, time_zone, time_zone_utc_offset_seconds)
VALUES ($1, $2, $3, $4, $5, $6)
ON CONFLICT (process_name, process_pid, start_time)
DO UPDATE SET
    sampling_interval_bytes = EXCLUDED.sampling_interval_bytes,
    time_zone = EXCLUDED.time_zone,
    time_zone_utc_offset_seconds = EXCLUDED.time_zone_utc_offset_seconds
RETURNING process_id
            "#,
        )
        .bind(process_name)
        .bind(process_pid)
        .bind(start_timestamp)
        .bind(i64::from(sampling_interval_bytes))
        .bind(time_zone.map(|value| value.name.as_str()))
        .bind(time_zone.map(|value| value.seconds_offset))
        .fetch_one(&self.pool)
        .await?;
        row.try_get::<i32, _>("process_id")
    }

    async fn read_process_state(&self, process_id: i32) -> sqlx::Result<Option<SavedState>> {
        sqlx::query_as::<_, SavedState>(
            r#"
SELECT
    state, original_size, checksum
FROM
    profiling.saved_states
WHERE
    process_id = $1
            "#,
        )
        .bind(process_id)
        .fetch_optional(&self.pool)
        .await
    }

    async fn save_process_state(&self, process_id: i32, state: SavedState) -> anyhow::Result<()> {
        sqlx::query(
            r#"
INSERT INTO profiling.saved_states (process_id, state, original_size, checksum)
VALUES ($1, $2, $3, $4)
ON CONFLICT (process_id)
DO UPDATE SET
    state = EXCLUDED.state,
    original_size = EXCLUDED.original_size,
    checksum = EXCLUDED.checksum
            "#,
        )
        .bind(process_id)
        .bind(state.state)
        .bind(state.original_size)
        .bind(state.checksum)
        .execute(&self.pool)
        .await?;
        Ok(())
    }
}

impl CheckpointStore for PostgresClient {
    async fn load(&mut self, process_id: i32) -> anyhow::Result<Option<Vec<u8>>> {
        match self.read_process_state(process_id).await? {
            Some(state) => Ok(Some(state.decompress()?)),
            None => Ok(None),
        }
    }

    async fn save(&mut self, process_id: i32, state: &[u8]) -> anyhow::Result<()> {
        self.save_process_state(process_id, SavedState::compress(state)?)
            .await
    }
}
