use std::sync::Arc;

use memhawk_core::localizer::{LocalizedFrameId, LocalizedName, UNKNOWN_LOCALIZED_ID};

use crate::usecases::pprof::wire;

use super::ProfileBuilder;

fn frame(name: &str, location: &str) -> LocalizedName {
    LocalizedName {
        name: name.to_owned(),
        location: location.to_owned(),
        library: Arc::new("libdemo.so".to_owned()),
    }
}

/// The name, the file and the line of a location, through the string table.
fn described(profile: &wire::Profile, location: u64) -> (String, String, i64) {
    let location = profile
        .location
        .iter()
        .find(|known| known.id == location)
        .unwrap();
    let function = profile
        .function
        .iter()
        .find(|known| known.id == location.line[0].function_id)
        .unwrap();
    (
        profile.string_table[function.name as usize].clone(),
        profile.string_table[function.filename as usize].clone(),
        location.line[0].line,
    )
}

#[test]
fn a_frame_has_one_location_with_its_name_file_and_line() {
    let mut builder = ProfileBuilder::new(123_456_789, 0);
    let main = builder.location(LocalizedFrameId::from(10), &frame("main", "/src/main.c:12"));
    let handler = builder.location(
        LocalizedFrameId::from(11),
        &frame("handler", "/src/lib.c:34"),
    );
    // The same frame is the same location, whatever a later name says.
    let again = builder.location(LocalizedFrameId::from(10), &frame("renamed", "?"));
    // A frame without source information says `?` or nothing: both give an empty file and line 0.
    let unknown = builder.location(UNKNOWN_LOCALIZED_ID, &frame("unknown", ""));
    let trampoline = builder.location(LocalizedFrameId::from(12), &frame("trampoline", "?"));
    let profile = builder.finish();

    assert_eq!([main, handler, unknown, trampoline], [1, 2, 3, 4]);
    assert_eq!(again, main);
    assert_eq!(
        described(&profile, main),
        ("main".to_owned(), "/src/main.c".to_owned(), 12)
    );
    assert_eq!(
        described(&profile, handler),
        ("handler".to_owned(), "/src/lib.c".to_owned(), 34)
    );
    assert_eq!(
        described(&profile, unknown),
        ("unknown".to_owned(), String::new(), 0)
    );
    assert_eq!(
        described(&profile, trampoline),
        ("trampoline".to_owned(), String::new(), 0)
    );
    assert_eq!(profile.time_nanos, 123_456_789);
    // Every location is one function, and nothing else was written.
    assert_eq!(profile.function.len(), 4);
    assert!(profile.sample.is_empty());
}
