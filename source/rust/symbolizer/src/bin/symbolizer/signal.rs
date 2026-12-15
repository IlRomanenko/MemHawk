use std::io;

use tokio::signal::unix::{SignalKind, signal};

pub(super) async fn interrupted() -> io::Result<()> {
    let mut interrupt = signal(SignalKind::interrupt())?;
    let mut terminate = signal(SignalKind::terminate())?;
    let mut hangup = signal(SignalKind::hangup())?;
    tokio::select! {
        signal = interrupt.recv() => log::info!("StopReason requested: SIGINT ({signal:?})"),
        signal = terminate.recv() => log::info!("StopReason requested: SIGTERM ({signal:?})"),
        signal = hangup.recv() => log::info!("StopReason requested: SIGHUP ({signal:?})"),
    }
    Ok(())
}
