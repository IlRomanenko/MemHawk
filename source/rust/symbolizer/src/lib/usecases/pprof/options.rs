use std::path::PathBuf;

pub struct Options {
    pub filename: String,
    pub sysroot: Option<String>,
    /// Select a sequence explicitly or use the last snapshot at peak live size.
    pub snapshot: Option<u64>,
    pub output: PathBuf,
}
