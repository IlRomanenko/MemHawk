use std::{
    fs::{self, File, OpenOptions},
    io::Write,
    path::PathBuf,
    sync::atomic::{AtomicU64, Ordering},
    time::Duration,
};

use memhawk_core::proto::schema::{ProcessInfo, Snapshot};
use prost::Message;
use tokio::time::timeout;

use super::{ProtoReader, TornTail};

const READ_TIMEOUT: Duration = Duration::from_secs(5);

fn profile_path() -> PathBuf {
    static NEXT: AtomicU64 = AtomicU64::new(0);
    std::env::temp_dir().join(format!(
        "memhawk-profile-watch-{}-{}.binpb",
        std::process::id(),
        NEXT.fetch_add(1, Ordering::Relaxed)
    ))
}

fn frame(message: &impl Message) -> Vec<u8> {
    let compressed = zstd::bulk::compress(&message.encode_to_vec(), 1).unwrap();
    let mut frame = (compressed.len() as u64).to_be_bytes().to_vec();
    frame.extend(compressed);
    frame
}

fn snapshot_frame(sequence_id: u64) -> Vec<u8> {
    frame(&Snapshot {
        sequence_id,
        ..Default::default()
    })
}

#[tokio::test]
async fn watch_resets_the_waiting_deadline_on_a_partial_read() {
    let path = profile_path();
    let mut writer = File::create(&path).unwrap();
    let mut reader = ProtoReader::new(path.to_str().unwrap(), Some(Duration::from_secs(2)))
        .await
        .unwrap();

    let frame = snapshot_frame(1);
    writer.write_all(&frame[..2]).unwrap();
    let mut reading = Box::pin(reader.read_message::<Snapshot>());
    let delay = Duration::from_millis(1250);
    assert!(timeout(delay, reading.as_mut()).await.is_err());
    writer.write_all(&frame[2..4]).unwrap();

    // Both waits are inside the same length prefix. The second writable handle changes no data.
    drop(OpenOptions::new().append(true).open(&path).unwrap());
    assert!(
        timeout(delay, reading.as_mut()).await.is_err(),
        "the waiting deadline should reset after the second write"
    );
    writer.write_all(&frame[4..]).unwrap();
    assert_eq!(
        timeout(READ_TIMEOUT, reading)
            .await
            .unwrap()
            .unwrap()
            .unwrap()
            .sequence_id,
        1
    );
    assert!(!reader.waiting_timed_out());
    drop(writer);
    fs::remove_file(path).unwrap();
}

#[tokio::test]
async fn watch_times_out_at_eof_on_a_static_profile() {
    let second = snapshot_frame(2);
    for (present, expected) in [(0, 0), (4, 8), (second.len() - 1, second.len())] {
        let path = profile_path();
        let first = snapshot_frame(1);
        let offset = first.len() as u64;
        let cut = second.len() - present;
        write_profile(&path, &[first, second.clone()], cut);
        let waiting_timeout = Duration::from_millis(300);
        let mut reader = ProtoReader::new(path.to_str().unwrap(), Some(waiting_timeout))
            .await
            .unwrap();
        assert_eq!(
            reader
                .read_message::<Snapshot>()
                .await
                .unwrap()
                .unwrap()
                .sequence_id,
            1
        );
        let started = tokio::time::Instant::now();
        let end = timeout(READ_TIMEOUT, reader.read_message::<Snapshot>())
            .await
            .unwrap()
            .unwrap();
        assert!(end.is_none());
        assert!(started.elapsed() >= waiting_timeout);
        assert!(reader.waiting_timed_out());
        assert_eq!(
            reader.torn_tail(),
            (present != 0).then_some(TornTail {
                frame_offset: offset,
                expected: expected as u64,
                present: present as u64,
            })
        );
        assert!(
            timeout(
                Duration::from_millis(100),
                reader.read_message::<Snapshot>()
            )
            .await
            .unwrap()
            .unwrap()
            .is_none()
        );
        fs::remove_file(path).unwrap();
    }
}

/// Writes the frames and leaves `cut` bytes off the last one.
fn write_profile(path: &std::path::Path, frames: &[Vec<u8>], cut: usize) -> u64 {
    let mut file = File::create(path).unwrap();
    let mut len = 0;
    for (index, frame) in frames.iter().enumerate() {
        let keep = frame.len() - if index + 1 == frames.len() { cut } else { 0 };
        file.write_all(&frame[..keep]).unwrap();
        len += keep as u64;
    }
    len
}

async fn read_to_end(reader: &mut ProtoReader) -> (Vec<u64>, Option<TornTail>) {
    let mut sequences = Vec::new();
    while let Some(snapshot) = reader.read_message::<Snapshot>().await.unwrap() {
        sequences.push(snapshot.sequence_id);
    }
    (sequences, reader.torn_tail())
}

#[tokio::test]
async fn batch_reads_a_closed_profile_to_eof() {
    let path = profile_path();
    write_profile(&path, &[snapshot_frame(1), snapshot_frame(2)], 0);
    let mut reader = ProtoReader::new(path.to_str().unwrap(), None)
        .await
        .unwrap();
    assert_eq!(read_to_end(&mut reader).await, (vec![1, 2], None));
    fs::remove_file(path).unwrap();
}

#[tokio::test]
async fn batch_ends_inside_the_last_frame_of_a_profile_whose_writer_died() {
    let path = profile_path();
    let frames = [snapshot_frame(1), snapshot_frame(2), snapshot_frame(3)];
    // The frame is cut inside its payload ...
    let len = write_profile(&path, &frames, 5);
    let mut reader = ProtoReader::new(path.to_str().unwrap(), None)
        .await
        .unwrap();
    assert_eq!(
        read_to_end(&mut reader).await,
        (
            vec![1, 2],
            Some(TornTail {
                frame_offset: (frames[0].len() + frames[1].len()) as u64,
                expected: frames[2].len() as u64,
                present: len - (frames[0].len() + frames[1].len()) as u64,
            })
        )
    );
    // ... and inside its length prefix.
    let len = write_profile(&path, &frames, frames[2].len() - 3);
    let mut reader = ProtoReader::new(path.to_str().unwrap(), None)
        .await
        .unwrap();
    assert_eq!(
        read_to_end(&mut reader).await,
        (
            vec![1, 2],
            Some(TornTail {
                frame_offset: (frames[0].len() + frames[1].len()) as u64,
                expected: 8,
                present: len - (frames[0].len() + frames[1].len()) as u64,
            })
        )
    );
    fs::remove_file(path).unwrap();
}

#[tokio::test]
async fn batch_profile_with_a_corrupt_frame_is_an_error() {
    let path = profile_path();
    // A length above the cap is not a frame boundary.
    fs::write(&path, [0xFF; 8]).unwrap();
    let mut reader = ProtoReader::new(path.to_str().unwrap(), None)
        .await
        .unwrap();
    let error = reader.read_message::<Snapshot>().await.unwrap_err();
    assert!(
        error
            .to_string()
            .contains("invalid compressed protobuf frame length")
    );
    assert!(reader.torn_tail().is_none());

    // Bytes that are not compressed data inside a frame of the right length.
    fs::write(&path, 8u64.to_be_bytes()).unwrap();
    fs::OpenOptions::new()
        .append(true)
        .open(&path)
        .unwrap()
        .write_all(&[0; 8])
        .unwrap();
    let mut reader = ProtoReader::new(path.to_str().unwrap(), None)
        .await
        .unwrap();
    let error = reader.read_message::<Snapshot>().await.unwrap_err();
    assert!(
        format!("{error:#}").contains("Unknown frame descriptor"),
        "{error:#}"
    );
    fs::remove_file(path).unwrap();
}

#[tokio::test]
async fn header_is_the_first_message_and_the_reader_does_not_check_its_format() {
    let path = profile_path();
    // The format version is the business of the commands. The reader returns any header.
    let header = ProcessInfo {
        format_version: 7,
        ..Default::default()
    };
    write_profile(&path, &[frame(&header)], 0);
    let mut reader = ProtoReader::new(path.to_str().unwrap(), None)
        .await
        .unwrap();
    assert_eq!(
        reader.read_message::<ProcessInfo>().await.unwrap(),
        Some(header)
    );

    // Nothing of the header: an empty file and one cut inside the header.
    write_profile(&path, &[], 0);
    let mut reader = ProtoReader::new(path.to_str().unwrap(), None)
        .await
        .unwrap();
    assert_eq!(reader.read_message::<ProcessInfo>().await.unwrap(), None);
    assert!(reader.torn_tail().is_none());
    write_profile(&path, &[frame(&ProcessInfo::default())], 5);
    let mut reader = ProtoReader::new(path.to_str().unwrap(), None)
        .await
        .unwrap();
    assert_eq!(reader.read_message::<ProcessInfo>().await.unwrap(), None);
    assert!(reader.torn_tail().is_some());
    fs::remove_file(path).unwrap();
}

#[tokio::test]
async fn missing_profile_names_the_file() {
    let path = profile_path();
    let Err(error) = ProtoReader::new(path.to_str().unwrap(), None).await else {
        panic!("a profile that does not exist was opened");
    };
    assert!(
        format!("{error:#}").contains(&format!("opening profile {}", path.display())),
        "{error:#}"
    );
}

fn append(path: &std::path::Path, bytes: &[u8]) {
    OpenOptions::new()
        .append(true)
        .open(path)
        .unwrap()
        .write_all(bytes)
        .unwrap();
}

#[tokio::test]
async fn batch_rejects_zero_length_frames() {
    let path = profile_path();
    let frames = [snapshot_frame(1), snapshot_frame(2)];
    let zero_prefix = 0u64.to_be_bytes();
    let mut zero_prefix_with_frame = zero_prefix.to_vec();
    zero_prefix_with_frame.extend(snapshot_frame(3));

    let zero_block = [0; 4096];
    for suffix in [zero_prefix.as_slice(), &zero_block, &zero_prefix_with_frame] {
        let frame_offset = write_profile(&path, &frames, 0);
        append(&path, suffix);
        let mut reader = ProtoReader::new(path.to_str().unwrap(), None)
            .await
            .unwrap();
        for sequence in [1, 2] {
            assert_eq!(
                reader
                    .read_message::<Snapshot>()
                    .await
                    .unwrap()
                    .unwrap()
                    .sequence_id,
                sequence
            );
        }
        let error = reader.read_message::<Snapshot>().await.unwrap_err();
        assert_eq!(
            error.to_string(),
            format!("invalid zero frame length for frame starting at byte {frame_offset}")
        );
        assert!(reader.torn_tail().is_none());
    }
    fs::remove_file(path).unwrap();
}
