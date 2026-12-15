use clap::Parser;
use symbolizer::{
    addr2line,
    import::{self, StopReason, Summary},
    pprof,
};

use crate::cli::{AppArguments, Commands};

mod cli;
mod signal;

#[tokio::main]
async fn main() -> anyhow::Result<()> {
    env_logger::init_from_env(env_logger::Env::default().default_filter_or("info"));
    match AppArguments::parse().command {
        Commands::Processor(args) => {
            log::info!("Starting");
            if let Some(summary) = import::run(args.into(), signal::interrupted()).await? {
                report(&summary);
                if summary.checkpoint_saved {
                    log::info!("Saved state");
                }
            }
        }
        Commands::Addr2line(args) => {
            let frame = addr2line::resolve(args.filename, args.addr).await?;
            println!("{frame:?}");
        }
        Commands::Pprof(args) => pprof::export(args.into()).await?,
    }
    Ok(())
}

fn report(summary: &Summary) {
    match summary.stop {
        StopReason::Finished => {}
        StopReason::Interrupted if summary.last_applied == summary.resumed_after => {
            log::info!("Stopped before a new snapshot; the saved state is as it was.")
        }
        StopReason::Interrupted => log::warn!(
            "Stopped at snapshot {}. Run again to import the rest of the profile.",
            summary.last_applied
        ),
        StopReason::Torn(_) => log::warn!(
            "The profile ends inside the snapshot after {}. The snapshots up to it are imported.",
            summary.last_applied
        ),
        StopReason::WaitingTimeout => log::info!(
            "Watch idle timeout. Imported through snapshot {}. Run again if the profile grows.",
            summary.last_applied
        ),
        StopReason::EndOfInput => log::info!(
            "The profile has no finished last snapshot: its process is still running, or was killed."
        ),
    }
}
