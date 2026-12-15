use super::SavedState;

#[test]
fn saved_state_is_checked_by_its_checksum() {
    let state = SavedState::compress(b"checkpoint bytes").unwrap();
    assert_eq!(state.original_size, 16);
    assert_eq!(state.decompress().unwrap(), b"checkpoint bytes");

    let mut corrupt = SavedState::compress(b"checkpoint bytes").unwrap();
    let last = corrupt.state.len() - 1;
    corrupt.state[last] ^= 0xff;
    assert_eq!(
        corrupt.decompress().unwrap_err().to_string(),
        "Incorrect checksum, can't decompress state"
    );
}
