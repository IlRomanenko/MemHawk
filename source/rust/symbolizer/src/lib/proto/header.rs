use anyhow::{Context, ensure};
use memhawk_core::proto::schema::ProcessInfo;

use super::ProtoReader;

const FORMAT_VERSION: u32 = 1;

pub(crate) async fn read_header(reader: &mut ProtoReader) -> anyhow::Result<ProcessInfo> {
    let header = reader
        .read_message::<ProcessInfo>()
        .await?
        .context("profile is missing its process header")?;
    ensure!(
        header.format_version == FORMAT_VERSION,
        "unsupported profile format {} (expected {FORMAT_VERSION})",
        header.format_version
    );
    Ok(header)
}
