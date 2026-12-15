use std::time::Duration;

pub struct PostgresConfig {
    pub user: String,
    pub password: String,
    pub port: u16,
}

pub struct ClickhouseConfig {
    pub url: String,
    pub user: String,
    pub password: String,
}

pub struct Options {
    pub filename: String,
    pub sysroot: Option<String>,
    pub force: bool,
    pub with_location: bool,
    /// Follow a growing file until this much time passes without new bytes.
    pub waiting_timeout: Option<Duration>,
    pub postgres: PostgresConfig,
    pub clickhouse: ClickhouseConfig,
}
