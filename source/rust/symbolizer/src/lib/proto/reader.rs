use std::{io::Read, time::Duration};

use anyhow::{Context, ensure};
use tokio::fs::File;
use tokio::io::{AsyncReadExt, BufReader};
use tokio::time::{Instant, sleep};

const POLL_INTERVAL: Duration = Duration::from_millis(100);
const MAX_COMPRESSED_SIZE: u64 = 16 * (1 << 24); // 16 MB
const MAX_DECOMPRESSED_SIZE: usize = 32 * (1 << 24); // 32 MB
const MAX_DECOMPRESSION_LOG_DISTANCE: u32 = 28; // log_2(32 MB)

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct TornTail {
    pub frame_offset: u64,
    pub expected: u64,
    pub present: u64,
}

pub enum ReadResult {
    Completed,
    Timeout { finished: usize },
}

async fn fill(
    reader: &mut BufReader<File>,
    buffer: &mut [u8],
    waiting_timeout: Option<Duration>,
) -> anyhow::Result<ReadResult> {
    let mut filled = 0;
    let mut last_read_timestamp = Instant::now();

    while filled < buffer.len() {
        let n = reader.read(&mut buffer[filled..]).await?;
        if n != 0 {
            filled += n;
            last_read_timestamp = Instant::now();
            continue;
        }
        // zero bytes read from file
        let Some(timeout) = waiting_timeout else {
            return Ok(ReadResult::Timeout { finished: filled });
        };
        let elapsed = last_read_timestamp.elapsed();
        let remaining = timeout.saturating_sub(elapsed);
        if remaining.is_zero() {
            return Ok(ReadResult::Timeout { finished: filled });
        }
        sleep(POLL_INTERVAL.min(remaining)).await;
    }
    Ok(ReadResult::Completed)
}

pub struct ProtoReader {
    reader: BufReader<File>,
    waiting_timeout: Option<Duration>,
    waiting_timed_out: bool,
    frame_offset: usize,
    compressed: Vec<u8>,
    decompressed: Vec<u8>,
    torn_tail: Option<TornTail>,
}

impl ProtoReader {
    pub async fn new(filename: &str, waiting_timeout: Option<Duration>) -> anyhow::Result<Self> {
        let file = File::open(filename)
            .await
            .with_context(|| format!("opening profile {filename}"))?;
        Ok(Self {
            reader: BufReader::new(file),
            waiting_timeout,
            waiting_timed_out: false,
            frame_offset: 0,
            compressed: Vec::new(),
            decompressed: Vec::new(),
            torn_tail: None,
        })
    }

    pub async fn read_message<T: prost::Message + Default>(&mut self) -> anyhow::Result<Option<T>> {
        if !self.read_frame().await? {
            return Ok(None);
        }
        self.decompressed.clear();
        let mut decoder = zstd::stream::read::Decoder::new(self.compressed.as_slice())
            .context("opening Zstandard protobuf frame")?;
        decoder.window_log_max(MAX_DECOMPRESSION_LOG_DISTANCE)?;
        decoder
            .take(MAX_DECOMPRESSED_SIZE as u64 + 1)
            .read_to_end(&mut self.decompressed)
            .context("decompressing protobuf frame")?;
        ensure!(
            self.decompressed.len() <= MAX_DECOMPRESSED_SIZE,
            "decompressed more bytes than limit"
        );
        let message = T::decode(self.decompressed.as_slice()).context("decoding protobuf frame")?;
        Ok(Some(message))
    }

    pub fn torn_tail(&self) -> Option<TornTail> {
        self.torn_tail
    }

    pub fn waiting_timed_out(&self) -> bool {
        self.waiting_timed_out
    }

    async fn read_frame(&mut self) -> anyhow::Result<bool> {
        if self.waiting_timed_out {
            return Ok(false);
        }
        let frame_offset = self.frame_offset;
        let mut prefix = [0; size_of::<u64>()];
        let read_result = fill(&mut self.reader, &mut prefix, self.waiting_timeout).await?;

        if let ReadResult::Timeout { finished } = read_result {
            // Without a waiting timeout the input has ended, that is not a timeout
            self.waiting_timed_out = self.waiting_timeout.is_some();
            if finished == 0 {
                return Ok(false);
            }
            self.end_inside_frame(prefix.len() as u64, finished as u64);
            return Ok(false);
        }

        let size = u64::from_be_bytes(prefix);
        anyhow::ensure!(
            size != 0,
            "invalid zero frame length for frame starting at byte {frame_offset}"
        );
        ensure!(
            (1..=MAX_COMPRESSED_SIZE).contains(&size),
            "invalid compressed protobuf frame length {size} for frame starting at byte {frame_offset}"
        );
        self.compressed.resize(usize::try_from(size)?, 0);
        let read_result =
            fill(&mut self.reader, &mut self.compressed, self.waiting_timeout).await?;

        if let ReadResult::Timeout { finished } = read_result {
            // Without a waiting timeout the input has ended, that is not a timeout
            self.waiting_timed_out = self.waiting_timeout.is_some();
            if finished == 0 {
                return Ok(false);
            }
            self.end_inside_frame(
                prefix.len() as u64 + size,
                prefix.len() as u64 + finished as u64,
            );
            return Ok(false);
        }
        self.frame_offset += prefix.len() + size as usize;
        Ok(true)
    }

    fn end_inside_frame(&mut self, expected: u64, present: u64) {
        let offset = self.frame_offset;
        log::warn!(
            "Profile ends inside a frame starting at byte {offset}: {present} of {expected} bytes."
        );
        self.torn_tail = Some(TornTail {
            frame_offset: offset as u64,
            expected,
            present,
        });
    }
}

#[cfg(test)]
mod tests;
