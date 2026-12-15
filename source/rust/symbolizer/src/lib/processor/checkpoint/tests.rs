use super::{Processor, RestorableState};

const V1_HEADER: &[u8] = b"MEMHAWK\x00\x00\x00\x01";

fn decode_error(bytes: &[u8]) -> String {
    match RestorableState::decode_checkpoint(bytes) {
        Err(error) => error.to_string(),
        Ok(_) => panic!("{bytes:?} decoded into a checkpoint"),
    }
}

#[tokio::test]
async fn checkpoint_writes_the_version_one_header_and_round_trips() {
    let processor = Processor::new(1, None, false);
    let encoded = processor.save().await.encode_checkpoint();

    assert!(encoded.starts_with(V1_HEADER));
    RestorableState::decode_checkpoint(&encoded).unwrap();
}

#[test]
fn incomplete_checkpoint_requests_a_rebuild() {
    assert_eq!(RestorableState::INCOMPLETE_CHECKPOINT, b"MEMHAWKDEAD");
    assert_eq!(
        decode_error(b"MEMHAWKDEAD"),
        "the prior import did not finish; rerun with --force to rebuild its ClickHouse rows"
    );
}

#[test]
fn checkpoint_rejects_unknown_and_legacy_magic() {
    for bytes in [
        &b""[..],
        b"MEMHAW",
        b"MHST",
        b"MHST\x00",
        b"MHST\x03\x00\x01",
        b"not a checkpoint",
    ] {
        assert_eq!(
            decode_error(bytes),
            "saved checkpoint is not a memhawk state; rerun with --force",
            "{bytes:?}"
        );
    }
}

#[test]
fn checkpoint_rejects_incomplete_and_unsupported_versions() {
    for bytes in [
        &b"MEMHAWK"[..],
        b"MEMHAWK\x00\x00\x00",
        b"MEMHAWK\x00\x00\x00\x02",
        b"MEMHAWK\x01\x00\x00\x00",
    ] {
        assert_eq!(
            decode_error(bytes),
            "saved checkpoint is from incorrect version; rerun with --force",
            "{bytes:?}"
        );
    }
}

#[test]
fn checkpoint_rejects_invalid_payloads_after_a_valid_header() {
    for payload in [&[][..], &[0], &[0xff], &[0; 512], &[0xff; 512]] {
        let bytes = [V1_HEADER, payload].concat();
        assert_eq!(
            decode_error(&bytes),
            "invalid saved checkpoint; rerun with --force",
            "{bytes:?}"
        );
    }
}
