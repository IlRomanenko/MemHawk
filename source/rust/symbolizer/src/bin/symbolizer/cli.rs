use std::{path::PathBuf, time::Duration};

use clap::{Args, Parser, Subcommand};
use clap_num::maybe_hex;
use symbolizer::{import, pprof};

#[derive(Debug, Parser)]
#[command(version, about)]
#[command(propagate_version = true)]
pub struct AppArguments {
    #[command(subcommand)]
    pub command: Commands,
}

#[derive(Debug, Clone, Args)]
pub struct ProcessorArgs {
    #[arg(short, long)]
    pub filename: String,
    #[arg(short, long)]
    pub sysroot: Option<String>,
    #[arg(long)]
    pub force: bool,
    /// Follow the profile until it finishes or reaches the idle timeout.
    /// Ctrl+C, SIGTERM and SIGHUP save the state and stop; the next run imports the rest.
    #[arg(long)]
    pub watch: bool,
    /// Stop following after this many seconds at EOF without reading any new bytes.
    #[arg(long, requires = "watch", default_value_t = 10, value_name = "SECONDS", value_parser = clap::value_parser!(u64).range(1..))]
    pub waiting_timeout: u64,
    #[arg(long)]
    pub with_location: bool,
    #[command(flatten)]
    pub clickhouse: ClickhouseArgs,
    #[command(flatten)]
    pub postgres: PostgresArgs,
}

#[derive(Debug, Clone, Args)]
pub struct ClickhouseArgs {
    #[arg(long, default_value = "http://localhost:8123")]
    pub clickhouse_url: String,
    #[arg(long, default_value = "admin")]
    pub clickhouse_user: String,
    #[arg(long, default_value = "admin")]
    pub clickhouse_password: String,
}

#[derive(Debug, Clone, Args)]
pub struct PostgresArgs {
    #[arg(long, default_value_t = 5432)]
    pub postgres_port: u16,
    #[arg(long, default_value = "admin")]
    pub postgres_user: String,
    #[arg(long, default_value = "admin")]
    pub postgres_password: String,
}

#[derive(Debug, Clone, Args)]
pub struct Addr2LineArgs {
    #[arg(short, long)]
    pub filename: String,
    #[arg(short, long, value_parser=maybe_hex::<u64>)]
    pub addr: u64,
}

#[derive(Debug, Clone, Args)]
pub struct PprofArgs {
    #[arg(short, long)]
    pub filename: String,
    #[arg(short, long)]
    pub output: PathBuf,
    #[arg(short, long)]
    pub sysroot: Option<String>,
    /// Export this snapshot sequence ID. Defaults to the last snapshot at peak live size.
    #[arg(long, value_name = "SEQ_ID", value_parser = clap::value_parser!(u64).range(1..))]
    pub snapshot: Option<u64>,
}

#[derive(Debug, Clone, Subcommand)]
pub enum Commands {
    Processor(ProcessorArgs),
    Addr2line(Addr2LineArgs),
    Pprof(PprofArgs),
}

impl From<ProcessorArgs> for import::Options {
    fn from(args: ProcessorArgs) -> Self {
        Self {
            filename: args.filename,
            sysroot: args.sysroot,
            force: args.force,
            with_location: args.with_location,
            waiting_timeout: args
                .watch
                .then(|| Duration::from_secs(args.waiting_timeout)),
            postgres: import::PostgresConfig {
                port: args.postgres.postgres_port,
                user: args.postgres.postgres_user,
                password: args.postgres.postgres_password,
            },
            clickhouse: import::ClickhouseConfig {
                url: args.clickhouse.clickhouse_url,
                user: args.clickhouse.clickhouse_user,
                password: args.clickhouse.clickhouse_password,
            },
        }
    }
}

impl From<PprofArgs> for pprof::Options {
    fn from(args: PprofArgs) -> Self {
        Self {
            filename: args.filename,
            sysroot: args.sysroot,
            snapshot: args.snapshot,
            output: args.output,
        }
    }
}
