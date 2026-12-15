use memhawk_core::{
    proto::schema::{ElfInfo, elf_info},
    symbolizer::{ELF_PT_LOAD, SymbolizedFrame, Symbolizer},
};

/// Resolve an ELF virtual address, including inline frames and source locations.
pub async fn resolve(filename: String, addr: u64) -> anyhow::Result<SymbolizedFrame> {
    let mut symbolizer = Symbolizer::new(true);
    let binary_stub = vec![ElfInfo {
        filename,
        addr: 0,
        segments: vec![elf_info::Segment {
            addr: 0,
            size: u64::MAX,
            program_header_type: ELF_PT_LOAD,
        }],
    }];
    symbolizer.update_symbols(&binary_stub).await;

    symbolizer.lookup_symbol(addr).await
}
