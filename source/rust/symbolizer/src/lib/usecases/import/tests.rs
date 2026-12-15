use std::{
    cell::RefCell,
    collections::HashMap,
    fs::File,
    future::Future,
    io::{self, Write},
    path::{Path, PathBuf},
    pin::Pin,
    rc::Rc,
    sync::{
        Arc,
        atomic::{AtomicUsize, Ordering},
    },
    time::Duration,
};

use crate::{
    processor::{Processor, ProfileUpdate, RestorableState},
    proto::{ProtoReader, read_header},
};
use memhawk_core::proto::schema::{
    AllocSummary, ProcessInfo, ProfilingState, Snapshot, TraceId, TracedAllocSummary,
};
use prost::Message;
use tokio::{sync::Notify, time::timeout};

use super::{CheckpointStore, ReplayOptions, RowSink, StopReason, Summary, import_profile};

const PROCESS_ID: i32 = 7;
const TIMEOUT: Duration = Duration::from_secs(5);

/// Everything the store and the sink did, in order.
type Log = Rc<RefCell<Vec<String>>>;

fn note(log: &Log, event: impl Into<String>) {
    log.borrow_mut().push(event.into());
}

fn header() -> ProcessInfo {
    ProcessInfo {
        format_version: 1,
        ..Default::default()
    }
}

/// A snapshot that changes the placeholder trace, which has no stacktrace.
fn snapshot(sequence: u64, size: i64, finished: bool) -> Snapshot {
    Snapshot {
        sequence_id: sequence,
        timestamp: 1_000_000_000 + sequence,
        changed: vec![TracedAllocSummary {
            trace_id: Some(TraceId::default()),
            actual: Some(AllocSummary {
                size,
                active: 1,
                ..Default::default()
            }),
        }],
        profiling_state: if finished {
            ProfilingState::Finished.into()
        } else {
            ProfilingState::Running.into()
        },
        ..Default::default()
    }
}

/// A profile that the test writes frame by frame, as the profiler does.
struct Profile {
    path: PathBuf,
    file: File,
    /// Number of snapshots written so far.
    written: u64,
}

impl Profile {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!(
            "memhawk-import-test-{}-{name}.binpb",
            std::process::id()
        ));
        let file = File::create(&path).unwrap();
        Self {
            path,
            file,
            written: 0,
        }
    }

    fn frame(message: &impl Message) -> Vec<u8> {
        let compressed = zstd::bulk::compress(&message.encode_to_vec(), 1).unwrap();
        let mut frame = (compressed.len() as u64).to_be_bytes().to_vec();
        frame.extend(compressed);
        frame
    }

    fn write(&mut self, message: &impl Message) {
        self.file.write_all(&Self::frame(message)).unwrap();
    }

    fn write_bytes(&mut self, bytes: &[u8]) {
        self.file.write_all(bytes).unwrap();
    }

    /// Starts the file over, as another copy of the profile would.
    fn rewrite(&mut self) {
        self.file = File::create(&self.path).unwrap();
        self.written = 0;
    }

    fn write_header(&mut self) {
        self.write(&header());
    }

    /// Writes snapshots of these sizes and returns the sequence of the last one.
    fn snapshots(&mut self, sizes: &[i64]) -> u64 {
        for size in sizes {
            self.written += 1;
            self.write(&snapshot(self.written, *size, false));
        }
        self.written
    }

    fn finish(&mut self) {
        self.written += 1;
        self.write(&snapshot(self.written, 100, true));
    }

    /// Leaves the start of one more snapshot in the file, as a writer does that dies mid-frame.
    fn torn_snapshot(&mut self) {
        let frame = Self::frame(&snapshot(self.written + 1, 100, false));
        self.file.write_all(&frame[..frame.len() - 5]).unwrap();
    }
}

impl Drop for Profile {
    fn drop(&mut self) {
        let _ = std::fs::remove_file(&self.path);
    }
}

/// The saved states in memory. `failing_saves` makes the next saves fail.
#[derive(Default)]
struct MemoryStore {
    states: HashMap<i32, Vec<u8>>,
    log: Log,
    failing_saves: usize,
}

impl CheckpointStore for MemoryStore {
    async fn load(&mut self, process_id: i32) -> anyhow::Result<Option<Vec<u8>>> {
        Ok(self.states.get(&process_id).cloned())
    }

    async fn save(&mut self, process_id: i32, state: &[u8]) -> anyhow::Result<()> {
        if self.failing_saves > 0 {
            self.failing_saves -= 1;
            anyhow::bail!("postgres is down");
        }
        let name = if state == RestorableState::INCOMPLETE_CHECKPOINT {
            "marker"
        } else {
            "checkpoint"
        };
        note(&self.log, name);
        self.states.insert(process_id, state.to_vec());
        Ok(())
    }
}

impl MemoryStore {
    fn saved(&self) -> &Vec<u8> {
        self.states.get(&PROCESS_ID).expect("a state is saved")
    }

    /// The sequence a saved checkpoint stops at.
    async fn saved_through(&self) -> u64 {
        let checkpoint = RestorableState::decode_checkpoint(self.saved()).unwrap();
        Processor::restore(checkpoint, None)
            .await
            .unwrap()
            .last_applied_sequence()
    }
}

/// Collects the rows instead of inserting them. `fail_send` makes the send with that number
/// fail, counted from 1; `fail_clear` and `fail_finish` make those calls fail.
#[derive(Default)]
struct MemorySink {
    log: Log,
    /// Sequences of the snapshots whose rows were sent.
    sent: Vec<u64>,
    /// Makes the send with this number fail, counted from 1.
    fail_send: Option<usize>,
    fail_clear: bool,
    fail_finish: bool,
    sent_count: Arc<AtomicUsize>,
    arrived: Arc<Notify>,
}

impl RowSink for MemorySink {
    async fn send(&mut self, update: ProfileUpdate) -> anyhow::Result<()> {
        let sequence = update.sequence;
        self.sent.push(sequence);
        note(&self.log, format!("rows of snapshot {sequence}"));
        self.sent_count.fetch_add(1, Ordering::SeqCst);
        self.arrived.notify_one();
        if self.fail_send == Some(self.sent.len()) {
            anyhow::bail!("clickhouse is down");
        }
        Ok(())
    }

    async fn clear(&mut self, process_id: i32) -> anyhow::Result<()> {
        assert_eq!(process_id, PROCESS_ID);
        note(&self.log, "clear");
        if self.fail_clear {
            anyhow::bail!("failed to clear raw_data");
        }
        Ok(())
    }

    async fn finish(&mut self) -> anyhow::Result<()> {
        note(&self.log, "flush");
        if self.fail_finish {
            anyhow::bail!("clickhouse is down");
        }
        Ok(())
    }
}

struct Harness {
    profile: Profile,
    log: Log,
    sent_count: Arc<AtomicUsize>,
    arrived: Arc<Notify>,
}

impl Harness {
    fn new(name: &str) -> Self {
        Self {
            profile: Profile::new(name),
            log: Rc::new(RefCell::new(Vec::new())),
            sent_count: Arc::default(),
            arrived: Arc::default(),
        }
    }

    fn store(&self) -> MemoryStore {
        MemoryStore {
            log: self.log.clone(),
            ..Default::default()
        }
    }

    fn sink(&self) -> MemorySink {
        MemorySink {
            log: self.log.clone(),
            sent_count: self.sent_count.clone(),
            arrived: self.arrived.clone(),
            ..Default::default()
        }
    }

    fn events(&self) -> Vec<String> {
        self.log.borrow().clone()
    }

    /// Imports the profile at `path`, or stops it once `stop_after` updates were sent.
    async fn import(
        &self,
        path: &Path,
        options: &ReplayOptions,
        store: &mut MemoryStore,
        sink: &mut MemorySink,
        stop_after: Option<usize>,
    ) -> anyhow::Result<Summary> {
        self.follow(path, options, store, sink, stop_after, false)
            .await
    }

    /// Imports while following the profile, as `--watch` does.
    async fn watch(
        &self,
        path: &Path,
        options: &ReplayOptions,
        store: &mut MemoryStore,
        sink: &mut MemorySink,
    ) -> anyhow::Result<Summary> {
        self.follow(path, options, store, sink, None, true).await
    }

    async fn follow(
        &self,
        path: &Path,
        options: &ReplayOptions,
        store: &mut MemoryStore,
        sink: &mut MemorySink,
        stop_after: Option<usize>,
        watch: bool,
    ) -> anyhow::Result<Summary> {
        let waiting_timeout = watch.then_some(Duration::from_secs(1));
        let mut reader = ProtoReader::new(path.to_str().unwrap(), waiting_timeout)
            .await
            .unwrap();
        // `run` reads the header before it opens the store and the sink.
        read_header(&mut reader).await.unwrap();
        let interrupt: Pin<Box<dyn Future<Output = io::Result<()>>>> = match stop_after {
            None => Box::pin(std::future::pending()),
            Some(count) => {
                let sent = self.sent_count.clone();
                let arrived = self.arrived.clone();
                Box::pin(async move {
                    loop {
                        let notified = arrived.notified();
                        if sent.load(Ordering::SeqCst) >= count {
                            return Ok(());
                        }
                        notified.await;
                    }
                })
            }
        };
        tokio::pin!(interrupt);
        timeout(
            TIMEOUT,
            import_profile(&mut reader, store, sink, options, interrupt.as_mut()),
        )
        .await
        .expect("the import did not end")
    }
}

fn options(force: bool) -> ReplayOptions {
    ReplayOptions {
        process_id: PROCESS_ID,
        force,
        sysroot: None,
        with_location: false,
    }
}

/// Imports a profile of three snapshots and returns its store and sink for the next run.
async fn imported_profile(name: &str) -> (Harness, MemoryStore, MemorySink) {
    let mut harness = Harness::new(name);
    harness.profile.write_header();
    harness.profile.snapshots(&[100, 60, 90]);
    let mut store = harness.store();
    let mut sink = harness.sink();
    let summary = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap();
    assert_eq!(summary.last_applied, 3);
    (harness, store, sink)
}

/// The test of the header check, which `run` shares with the pprof export.
#[tokio::test]
async fn header_is_checked_and_a_cut_one_is_reported_as_missing() {
    let mut profile = Profile::new("header");
    profile.write_header();
    let mut reader = ProtoReader::new(profile.path.to_str().unwrap(), None)
        .await
        .unwrap();
    assert_eq!(read_header(&mut reader).await.unwrap(), header());

    // A profile of another format.
    profile.rewrite();
    profile.write(&ProcessInfo {
        format_version: 0,
        ..Default::default()
    });
    let mut reader = ProtoReader::new(profile.path.to_str().unwrap(), None)
        .await
        .unwrap();
    assert_eq!(
        read_header(&mut reader).await.unwrap_err().to_string(),
        "unsupported profile format 0 (expected 1)"
    );

    // Nothing of the header: an empty file, and one cut inside the header.
    profile.rewrite();
    let mut reader = ProtoReader::new(profile.path.to_str().unwrap(), None)
        .await
        .unwrap();
    assert_eq!(
        read_header(&mut reader).await.unwrap_err().to_string(),
        "profile is missing its process header"
    );
    assert!(reader.torn_tail().is_none());

    profile.rewrite();
    let frame = Profile::frame(&header());
    profile.write_bytes(&frame[..frame.len() - 5]);
    let mut reader = ProtoReader::new(profile.path.to_str().unwrap(), None)
        .await
        .unwrap();
    assert_eq!(
        read_header(&mut reader).await.unwrap_err().to_string(),
        "profile is missing its process header"
    );
    assert!(reader.torn_tail().is_some());
}

#[tokio::test]
async fn new_import_writes_marker_clear_rows_flush_checkpoint_in_that_order() {
    let (harness, store, _) = imported_profile("order").await;

    assert_eq!(store.saved_through().await, 3);
    assert_eq!(
        harness.events(),
        [
            "marker",
            "clear",
            "rows of snapshot 1",
            "rows of snapshot 2",
            "rows of snapshot 3",
            "flush",
            "checkpoint",
        ]
    );
}

#[tokio::test]
async fn marker_that_cannot_be_written_stops_the_import_before_any_row() {
    let mut harness = Harness::new("no-marker");
    harness.profile.write_header();
    harness.profile.snapshots(&[100]);
    let mut store = harness.store();
    store.failing_saves = 1;
    let mut sink = harness.sink();

    let error = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap_err();

    assert_eq!(error.to_string(), "postgres is down");
    assert!(store.states.is_empty());
    assert!(harness.events().is_empty());
}

#[tokio::test]
async fn failed_rows_leave_the_marker_and_flush_the_earlier_snapshots() {
    let mut harness = Harness::new("failed-send");
    harness.profile.write_header();
    harness.profile.snapshots(&[100, 60, 90]);
    let mut store = harness.store();
    let mut sink = harness.sink();
    sink.fail_send = Some(2);

    let error = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap_err();

    assert_eq!(error.to_string(), "clickhouse is down");
    assert_eq!(sink.sent, [1, 2]);
    assert_eq!(store.saved(), RestorableState::INCOMPLETE_CHECKPOINT);
    assert_eq!(
        harness.events(),
        [
            "marker",
            "clear",
            "rows of snapshot 1",
            "rows of snapshot 2",
            "flush",
        ]
    );
}

#[tokio::test]
async fn failed_flush_keeps_the_marker() {
    let mut harness = Harness::new("failed-flush");
    harness.profile.write_header();
    harness.profile.snapshots(&[100]);
    let mut store = harness.store();
    let mut sink = harness.sink();
    sink.fail_finish = true;

    let error = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap_err();

    assert_eq!(error.to_string(), "clickhouse is down");
    assert_eq!(store.saved(), RestorableState::INCOMPLETE_CHECKPOINT);
    assert!(!harness.events().contains(&"checkpoint".to_owned()));
}

#[tokio::test]
async fn resume_sends_only_the_new_snapshots() {
    let (mut harness, mut store, mut sink) = imported_profile("resume").await;
    harness.profile.snapshots(&[30, 120]);
    harness.log.borrow_mut().clear();

    let summary = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap();

    assert_eq!((summary.resumed_after, summary.last_applied), (3, 5));
    assert_eq!(&sink.sent[3..], [4, 5]);
    assert_eq!(store.saved_through().await, 5);
    // A resumed run writes the marker before its first row, not before it has read the profile.
    assert_eq!(
        harness.events(),
        [
            "marker",
            "rows of snapshot 4",
            "rows of snapshot 5",
            "flush",
            "checkpoint",
        ]
    );
}

#[tokio::test]
async fn resume_without_new_snapshots_writes_nothing() {
    let (harness, mut store, mut sink) = imported_profile("nothing-to-do").await;
    let checkpoint = store.saved().clone();
    harness.log.borrow_mut().clear();

    let summary = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap();

    assert_eq!(
        (
            summary.resumed_after,
            summary.last_applied,
            summary.checkpoint_saved
        ),
        (3, 3, false)
    );
    assert_eq!(store.saved(), &checkpoint);
    assert_eq!(harness.events(), ["flush"]);
}

#[tokio::test]
async fn failure_before_the_first_row_keeps_the_saved_checkpoint() {
    let (harness, mut store, mut sink) = imported_profile("older-copy").await;
    let checkpoint = store.saved().clone();
    harness.log.borrow_mut().clear();
    // An older copy of the profile: it ends before the saved checkpoint.
    let mut older = Profile::new("older-copy-file");
    older.write_header();
    older.snapshots(&[100]);

    let error = harness
        .import(&older.path, &options(false), &mut store, &mut sink, None)
        .await
        .unwrap_err();

    assert_eq!(
        error.to_string(),
        "profile ends at snapshot 1, before saved snapshot 3"
    );
    assert_eq!(store.saved(), &checkpoint);
    assert_eq!(harness.events(), ["flush"]);
}

#[tokio::test]
async fn another_sysroot_keeps_the_saved_checkpoint() {
    let (harness, mut store, mut sink) = imported_profile("sysroot").await;
    let checkpoint = store.saved().clone();
    harness.log.borrow_mut().clear();

    let error = harness
        .import(
            &harness.profile.path,
            &ReplayOptions {
                sysroot: Some("/sysroot".to_owned()),
                ..options(false)
            },
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap_err();

    assert!(error.to_string().contains("Sysroot differs"));
    assert_eq!(store.saved(), &checkpoint);
    assert!(harness.events().is_empty());
}

#[tokio::test]
async fn interrupted_import_saves_its_snapshots_and_the_next_run_imports_the_rest_once() {
    let mut harness = Harness::new("interrupted");
    harness.profile.write_header();
    harness.profile.snapshots(&[100, 60, 90]);
    let mut store = harness.store();
    let mut sink = harness.sink();

    let summary = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            Some(1),
        )
        .await
        .unwrap();

    assert_eq!(summary.stop, StopReason::Interrupted);
    assert_eq!((summary.last_applied, summary.checkpoint_saved), (1, true));
    assert_eq!(store.saved_through().await, 1);

    harness.log.borrow_mut().clear();
    let summary = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap();

    assert_eq!((summary.resumed_after, summary.last_applied), (1, 3));
    // The marker precedes the first row of the resumed run too.
    assert_eq!(sink.sent, [1, 2, 3]);
    assert_eq!(store.saved_through().await, 3);
    assert_eq!(
        harness.events(),
        [
            "marker",
            "rows of snapshot 2",
            "rows of snapshot 3",
            "flush",
            "checkpoint",
        ]
    );
}

#[tokio::test]
async fn interrupted_resume_writes_nothing() {
    let (harness, mut store, mut sink) = imported_profile("interrupted-resume").await;
    let checkpoint = store.saved().clone();
    harness.log.borrow_mut().clear();

    // The signal is pending from the start, so the run stops before it reads a snapshot.
    let summary = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            Some(0),
        )
        .await
        .unwrap();

    assert_eq!(summary.stop, StopReason::Interrupted);
    assert_eq!(store.saved(), &checkpoint);
    assert_eq!(harness.events(), ["flush"]);
}

#[tokio::test]
async fn incomplete_marker_asks_for_a_forced_import() {
    let mut harness = Harness::new("incomplete");
    harness.profile.write_header();
    harness.profile.snapshots(&[100]);
    let mut store = harness.store();
    store
        .states
        .insert(PROCESS_ID, RestorableState::INCOMPLETE_CHECKPOINT.to_vec());
    let mut sink = harness.sink();

    let error = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap_err();

    assert!(
        error
            .to_string()
            .contains("the prior import did not finish; rerun with --force")
    );
    assert!(harness.events().is_empty());
}

#[tokio::test]
async fn forced_import_clears_the_tables_and_starts_over() {
    let (mut harness, mut store, mut sink) = imported_profile("forced").await;
    harness.profile.snapshots(&[30]);
    harness.log.borrow_mut().clear();

    let summary = harness
        .import(
            &harness.profile.path,
            &options(true),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap();

    assert_eq!((summary.resumed_after, summary.last_applied), (0, 4));
    assert_eq!(&sink.sent[3..], [1, 2, 3, 4]);
    assert_eq!(store.saved_through().await, 4);
    assert_eq!(
        harness.events(),
        [
            "marker",
            "clear",
            "rows of snapshot 1",
            "rows of snapshot 2",
            "rows of snapshot 3",
            "rows of snapshot 4",
            "flush",
            "checkpoint",
        ]
    );
}

#[tokio::test]
async fn clear_that_fails_keeps_the_marker_and_sends_nothing() {
    let (harness, mut store, mut sink) = imported_profile("failed-clear").await;
    harness.log.borrow_mut().clear();
    sink.fail_clear = true;

    let error = harness
        .import(
            &harness.profile.path,
            &options(true),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap_err();

    assert_eq!(error.to_string(), "failed to clear raw_data");
    assert_eq!(store.saved(), RestorableState::INCOMPLETE_CHECKPOINT);
    assert_eq!(harness.events(), ["marker", "clear"]);
}

#[tokio::test]
async fn torn_last_snapshot_is_skipped_and_imported_once_the_file_is_complete() {
    let mut harness = Harness::new("torn");
    harness.profile.write_header();
    harness.profile.snapshots(&[100, 60]);
    harness.profile.torn_snapshot();
    let mut store = harness.store();
    let mut sink = harness.sink();

    let summary = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap();

    assert_eq!(summary.last_applied, 2);
    assert!(matches!(summary.stop, StopReason::Torn(_)));
    assert_eq!(sink.sent, [1, 2]);
    assert_eq!(store.saved_through().await, 2);

    // A later copy of the profile is complete: the rest is imported, nothing twice.
    let complete = Profile::new("torn-complete");
    let mut complete = complete;
    complete.write_header();
    complete.snapshots(&[100, 60, 90]);
    harness.log.borrow_mut().clear();
    let summary = harness
        .import(&complete.path, &options(false), &mut store, &mut sink, None)
        .await
        .unwrap();

    assert_eq!(summary.stop, StopReason::EndOfInput);
    assert_eq!((summary.resumed_after, summary.last_applied), (2, 3));
    assert_eq!(sink.sent, [1, 2, 3]);
}

#[tokio::test]
async fn watch_timeout_saves_the_last_complete_snapshot_for_resume() {
    let mut harness = Harness::new("watch-timeout");
    harness.profile.write_header();
    harness.profile.snapshots(&[100]);
    let second = Profile::frame(&snapshot(2, 60, false));
    let cut = second.len() - 1;
    harness.profile.write_bytes(&second[..cut]);
    let mut store = harness.store();
    let mut sink = harness.sink();

    let summary = harness
        .watch(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
        )
        .await
        .unwrap();
    assert_eq!(summary.stop, StopReason::WaitingTimeout);
    assert!(summary.checkpoint_saved);
    assert_eq!(store.saved_through().await, 1);
    assert_eq!(sink.sent, [1]);

    harness.profile.write_bytes(&second[cut..]);
    let summary = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap();
    assert_eq!((summary.resumed_after, summary.last_applied), (1, 2));
    assert_eq!(store.saved_through().await, 2);
    assert_eq!(sink.sent, [1, 2]);
}

#[tokio::test]
async fn profile_that_ends_without_its_finished_snapshot_is_imported_to_the_end() {
    let mut harness = Harness::new("unfinished");
    harness.profile.write_header();
    harness.profile.snapshots(&[100]);
    let mut store = harness.store();
    let mut sink = harness.sink();

    let summary = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap();

    assert_eq!(summary.stop, StopReason::EndOfInput);
    assert_eq!(summary.last_applied, 1);
}

#[tokio::test]
async fn finished_snapshot_ends_a_watch() {
    let mut harness = Harness::new("finished");
    harness.profile.write_header();
    harness.profile.snapshots(&[100]);
    harness.profile.finish();
    harness.profile.snapshots(&[50]);
    let mut store = harness.store();
    let mut sink = harness.sink();

    // The finished snapshot ends the watch before it reaches EOF.
    let summary = harness
        .watch(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
        )
        .await
        .unwrap();

    assert_eq!(summary.stop, StopReason::Finished);
    assert_eq!(summary.last_applied, 2);
    assert_eq!(sink.sent, [1, 2]);
}

#[tokio::test]
async fn snapshot_out_of_sequence_fails_after_the_earlier_rows_were_sent() {
    let mut harness = Harness::new("gap");
    harness.profile.write_header();
    harness.profile.write(&snapshot(1, 100, false));
    harness.profile.write(&snapshot(3, 60, false));
    let mut store = harness.store();
    let mut sink = harness.sink();

    let error = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap_err();

    assert_eq!(error.to_string(), "expected file snapshot 2, found 3");
    assert_eq!(sink.sent, [1]);
    assert_eq!(store.saved(), RestorableState::INCOMPLETE_CHECKPOINT);
}

#[tokio::test]
async fn resume_fails_when_the_saved_snapshot_is_not_where_the_checkpoint_says() {
    let (mut harness, mut store, mut sink) = imported_profile("misplaced").await;
    harness.profile.rewrite();
    harness.profile.write_header();
    harness.profile.write(&snapshot(1, 100, false));
    harness.profile.write(&snapshot(2, 60, false));
    harness.profile.write(&snapshot(5, 90, false));
    harness.log.borrow_mut().clear();

    let error = harness
        .import(
            &harness.profile.path,
            &options(false),
            &mut store,
            &mut sink,
            None,
        )
        .await
        .unwrap_err();

    assert_eq!(error.to_string(), "expected file snapshot 3, found 5");
    assert_eq!(harness.events(), ["flush"]);
}

#[tokio::test]
async fn watch_on_a_profile_shorter_than_the_checkpoint_still_stops_on_a_signal() {
    let (harness, mut store, mut sink) = imported_profile("short-watch").await;
    // An older copy of the profile, and nobody writes to it: the watch waits for more.
    let mut older = Profile::new("short-watch-file");
    older.write_header();
    older.snapshots(&[100]);
    harness.log.borrow_mut().clear();

    let summary = harness
        .follow(
            &older.path,
            &options(false),
            &mut store,
            &mut sink,
            Some(0),
            true,
        )
        .await
        .unwrap();

    assert_eq!(summary.stop, StopReason::Interrupted);
    assert_eq!(store.saved_through().await, 3);
    assert_eq!(harness.events(), ["flush"]);
}
