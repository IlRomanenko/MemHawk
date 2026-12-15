//! The export of a profile through files, as the command uses it.

use std::{
    fs::{self, File, OpenOptions},
    io::{Read, Write},
    path::{Path, PathBuf},
    sync::atomic::{AtomicU64, Ordering},
};

use flate2::read::GzDecoder;
use memhawk_core::proto::schema::{
    AllocSummary, ProcessInfo, ProfilingState, Snapshot, Stacktrace, TraceId, TraceKind,
    TracedAllocSummary,
};
use prost::Message;

use super::{Options, export, wire};

static NEXT_FOLDER: AtomicU64 = AtomicU64::new(0);

/// A folder of its own under the temporary directory. It goes away when the test ends, also
/// when the test fails.
struct Scratch(PathBuf);

impl Scratch {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!(
            "memhawk-pprof-{name}-{}-{}",
            std::process::id(),
            NEXT_FOLDER.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir(&path).unwrap();
        Self(path)
    }

    fn path(&self) -> &Path {
        &self.0
    }

    fn join(&self, name: &str) -> PathBuf {
        self.0.join(name)
    }
}

impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn write_frame(file: &mut File, message: impl Message) {
    let compressed = zstd::bulk::compress(&message.encode_to_vec(), 1).unwrap();
    file.write_all(&(compressed.len() as u64).to_be_bytes())
        .unwrap();
    file.write_all(&compressed).unwrap();
}

/// Exports `input` to a new file. `snapshot` is what `--snapshot` says on the command line.
async fn export_to(input: &Path, output: &Path, snapshot: Option<u64>) -> anyhow::Result<()> {
    export(Options {
        filename: input.to_str().unwrap().to_owned(),
        sysroot: None,
        snapshot,
        output: output.to_path_buf(),
    })
    .await
}

/// What went wrong with an export that had to fail, the whole chain of causes on one line.
fn error_of(result: anyhow::Result<()>) -> String {
    format!("{:#}", result.expect_err("the export had to fail"))
}

fn read_profile(path: &Path) -> wire::Profile {
    let mut decoded = Vec::new();
    GzDecoder::new(File::open(path).unwrap())
        .read_to_end(&mut decoded)
        .unwrap();
    wire::Profile::decode(decoded.as_slice()).unwrap()
}

fn alloc(size: i64) -> AllocSummary {
    AllocSummary {
        size,
        active: 1,
        total_count: 1,
        total_bytes: 100,
        ..Default::default()
    }
}

fn memhawk_trace() -> TraceId {
    TraceId {
        value: 0,
        kind: TraceKind::MemHawk.into(),
    }
}

/// Writes a profile of one snapshot with the given changes and exports it.
async fn export_one_snapshot(
    dir: &Path,
    name: &str,
    header: ProcessInfo,
    changed: Vec<TracedAllocSummary>,
) -> wire::Profile {
    let input = dir.join(format!("{name}.binpb"));
    let mut capture = File::create(&input).unwrap();
    write_frame(&mut capture, header);
    write_frame(
        &mut capture,
        Snapshot {
            sequence_id: 1,
            timestamp: 123_456_789,
            changed,
            ..Default::default()
        },
    );
    let path = dir.join(format!("{name}.pprof"));
    export_to(&input, &path, None).await.unwrap();
    read_profile(&path)
}

#[tokio::test]
async fn exports_the_requested_snapshot_or_the_last_one_at_peak_live_size() {
    let dir = Scratch::new("selection");
    let input = dir.join("capture.binpb");
    let mut capture = File::create(&input).unwrap();
    write_frame(
        &mut capture,
        ProcessInfo {
            format_version: 1,
            ..Default::default()
        },
    );
    for (sequence_id, size) in [(1, 100), (2, 100), (3, 40)] {
        let mut snapshot = Snapshot {
            sequence_id,
            timestamp: 123_456_789 + sequence_id,
            ..Default::default()
        };
        if sequence_id != 2 {
            snapshot.changed.push(TracedAllocSummary {
                trace_id: Some(TraceId::default()),
                actual: Some(AllocSummary {
                    size,
                    active: 1,
                    total_count: 1,
                    total_bytes: 100,
                    ..Default::default()
                }),
            });
        }
        write_frame(&mut capture, snapshot);
    }
    drop(capture);

    for (name, snapshot, expected_sequence, expected_size) in [
        ("selected.pprof", Some(3), 3, 40),
        ("peak.pprof", None, 2, 100),
    ] {
        let path = dir.join(name);
        export_to(&input, &path, snapshot).await.unwrap();
        let profile = read_profile(&path);
        assert_eq!(profile.time_nanos, 123_456_789 + expected_sequence);
        assert_eq!(profile.sample.len(), 1);
        assert_eq!(profile.sample[0].value, [1, 100, 1, expected_size]);
    }

    // A snapshot that the profile does not have is refused, and no file is written.
    let missing = dir.join("missing.pprof");
    let error = error_of(export_to(&input, &missing, Some(4)).await);
    assert!(error.contains("profile is missing snapshot 4"), "{error}");
    assert!(!missing.exists());

    // An explicit selection only needs the capture prefix through that sequence.
    OpenOptions::new()
        .append(true)
        .open(&input)
        .unwrap()
        .write_all(&[0])
        .unwrap();
    let path = dir.join("prefix.pprof");
    export_to(&input, &path, Some(3)).await.unwrap();
    assert_eq!(read_profile(&path).sample[0].value, [1, 100, 1, 40]);

    // A torn frame after the peak is skipped.
    let path = dir.join("torn.pprof");
    export_to(&input, &path, None).await.unwrap();
    let profile = read_profile(&path);
    assert_eq!(profile.time_nanos, 123_456_791);
    assert_eq!(profile.sample[0].value, [1, 100, 1, 100]);
    // The warnings about the torn frame are log lines, which no test looks for now.
}

#[tokio::test]
async fn uses_reported_live_size_when_selecting_the_peak() {
    let dir = Scratch::new("peak");
    let input = dir.join("capture.binpb");
    let mut capture = File::create(&input).unwrap();
    write_frame(
        &mut capture,
        ProcessInfo {
            format_version: 1,
            ..Default::default()
        },
    );
    let extra_trace = TraceId {
        value: 7,
        ..Default::default()
    };
    // Reported totals rank snapshot 3 highest. The reconstructed heap is largest at 2.
    for (sequence_id, leaf_size, overall_size) in
        [(1, 100, 110), (2, 20, 90), (3, 80, 120), (4, 30, 30)]
    {
        let mut snapshot = Snapshot {
            sequence_id,
            timestamp: 123_456_789 + sequence_id,
            total: Some(alloc(overall_size)),
            changed: vec![TracedAllocSummary {
                trace_id: Some(if sequence_id == 2 {
                    extra_trace
                } else {
                    TraceId::default()
                }),
                actual: Some(alloc(leaf_size)),
            }],
            ..Default::default()
        };
        if sequence_id == 2 {
            snapshot.stacktraces.push(Stacktrace {
                trace_id: Some(extra_trace),
                ..Default::default()
            });
        }
        if sequence_id == 4 {
            snapshot.profiling_state = ProfilingState::Finished.into();
        }
        write_frame(&mut capture, snapshot);
    }
    drop(capture);
    let path = dir.join("peak.pprof");
    export_to(&input, &path, None).await.unwrap();
    let profile = read_profile(&path);
    assert_eq!(profile.time_nanos, 123_456_792);
    let mut samples: Vec<_> = profile
        .sample
        .into_iter()
        .map(|sample| sample.value)
        .collect();
    samples.sort_unstable();
    assert_eq!(samples, [vec![1, 100, 1, 20], vec![1, 100, 1, 80]]);
}

#[tokio::test]
async fn leaves_out_memhawk_allocations_and_locates_the_frames() {
    let dir = Scratch::new("memhawk");
    let application = TracedAllocSummary {
        trace_id: Some(TraceId::default()),
        actual: Some(alloc(100)),
    };
    // 40 of the 140 live bytes are MemHawk's own and are left out.
    let own = TracedAllocSummary {
        trace_id: Some(memhawk_trace()),
        actual: Some(alloc(40)),
    };
    let header = ProcessInfo {
        format_version: 1,
        ..Default::default()
    };
    let profile = export_one_snapshot(
        dir.path(),
        "memhawk",
        header.clone(),
        vec![application, own],
    )
    .await;

    assert_eq!(profile.sample.len(), 1);
    assert_eq!(profile.sample[0].value, [1, 100, 1, 100]);
    // A trace without a stacktrace is one frame, the unknown one, under the root that is not shown.
    assert_eq!(profile.sample[0].location_id, [1]);
    assert_eq!(profile.function.len(), 1);
    assert_eq!(
        profile.string_table[profile.function[0].name as usize],
        "unknown"
    );
    assert_eq!(
        profile.string_table[profile.default_sample_type as usize],
        "inuse_space"
    );
    assert_eq!(
        profile
            .sample_type
            .iter()
            .map(|ty| profile.string_table[ty.r#type as usize].as_str())
            .collect::<Vec<_>>(),
        [
            "alloc_objects",
            "alloc_space",
            "inuse_objects",
            "inuse_space"
        ]
    );

    // A defined trace without frames ends in the unknown frame too.
    let defined = TracedAllocSummary {
        trace_id: Some(TraceId {
            value: 7,
            kind: TraceKind::Application.into(),
        }),
        actual: Some(alloc(100)),
    };
    let profile = export_one_snapshot(dir.path(), "empty", header, vec![defined]).await;
    assert_eq!(profile.sample[0].location_id, [1]);
}

#[tokio::test]
async fn states_the_sampling_interval_of_a_sampled_profile() {
    let dir = Scratch::new("sampling");
    let changed = vec![TracedAllocSummary {
        trace_id: Some(TraceId::default()),
        actual: Some(alloc(100)),
    }];
    let header = ProcessInfo {
        format_version: 1,
        sampling_interval_bytes: 4096,
        ..Default::default()
    };
    let profile = export_one_snapshot(dir.path(), "sampled", header, changed.clone()).await;
    let interval = profile.period_type.unwrap();
    assert_eq!(profile.string_table[interval.r#type as usize], "space");
    assert_eq!(profile.string_table[interval.unit as usize], "bytes");
    assert_eq!(profile.period, 4096);
    // A sampled profile says that its sizes are estimates.
    let comments: Vec<&str> = profile
        .comment
        .iter()
        .map(|index| profile.string_table[*index as usize].as_str())
        .collect();
    assert_eq!(comments, ["MemHawk sampling estimates from the capture"]);

    // An exact profile has no period and no such comment.
    let header = ProcessInfo {
        format_version: 1,
        ..Default::default()
    };
    let profile = export_one_snapshot(dir.path(), "exact", header, changed).await;
    assert!(profile.period_type.is_none());
    assert_eq!(profile.period, 0);
    assert!(profile.comment.is_empty());
}

#[tokio::test]
async fn refuses_a_profile_of_another_format_or_without_a_header() {
    let dir = Scratch::new("format");
    let input = dir.join("capture.binpb");
    let mut capture = File::create(&input).unwrap();
    write_frame(&mut capture, ProcessInfo::default());
    drop(capture);
    let path = dir.join("refused.pprof");

    let error = error_of(export_to(&input, &path, None).await);
    assert!(
        error.contains("unsupported profile format 0 (expected 1)"),
        "{error}"
    );
    assert!(!path.exists());

    fs::write(&input, Vec::new()).unwrap();
    let error = error_of(export_to(&input, &path, None).await);
    assert!(
        error.contains("profile is missing its process header"),
        "{error}"
    );
    assert!(!path.exists());
}

#[tokio::test]
async fn refuses_a_profile_without_snapshots() {
    // The profiled process died after its header and before its first snapshot.
    let dir = Scratch::new("no-snapshots");
    let input = dir.join("capture.binpb");
    let mut capture = File::create(&input).unwrap();
    write_frame(
        &mut capture,
        ProcessInfo {
            format_version: 1,
            ..Default::default()
        },
    );
    drop(capture);
    let path = dir.join("empty.pprof");

    let error = error_of(export_to(&input, &path, None).await);
    assert!(error.contains("profile has no snapshots"), "{error}");
    assert!(!path.exists());
}
