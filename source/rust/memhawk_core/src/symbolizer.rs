use anyhow::{Context, Result};
use bitcode::{Decode, Encode};
use rustc_hash::FxHashSet;
use std::sync::Arc;

use crate::proto::schema::ElfInfo;

#[derive(Debug, Clone, Hash, PartialEq, Eq)]
pub struct InlinedFrame {
    pub name: String,
    pub location: String,
}

#[derive(Debug, Clone)]
pub struct SymbolizedFrame {
    pub symbol_name: String,
    pub library_name: Arc<String>,
    pub inlined: Vec<InlinedFrame>,
    pub offset: u64,
}

/// A loadable segment of a module, by virtual address.
#[derive(Debug, Encode, Decode, PartialEq, Eq, PartialOrd, Ord, Clone, Copy)]
struct Segment {
    /// Segment virtual address, from ELF info
    vaddr_start: u64,
    /// Segment size in memory, from ELF info
    size: u64,
}

/// Where a module is loaded: the mapping of its virtual addresses to run-time addresses.
#[derive(Debug, Encode, Decode, PartialEq, Eq, Clone)]
struct ModuleMapping {
    /// Run-time address of the module's virtual address 0.
    load_bias: u64,
    /// Run-time address of the lowest loadable segment.
    mapping_start: u64,
    /// The module's loadable segments, by virtual address.
    load_segments: Vec<Segment>,
}

struct LoadedBinary {
    filename: Arc<String>,
    mapping: ModuleMapping,
    symbol_map: Option<wholesym::SymbolMap>,
}

#[derive(Encode, Decode)]
struct RestorableBinary {
    filename: String,
    mapping: ModuleMapping,
}

#[derive(Encode, Decode)]
pub struct RestorableState {
    binaries: Vec<RestorableBinary>,
    save_location: bool,
}

#[derive(Debug, PartialEq, Eq, Clone)]
struct LookupSegment {
    binary_id: u32,   // LoadedBinary id
    segment: Segment, // DSO segment with applied load_bias
}

impl LookupSegment {
    fn contains_runtime_address(&self, addr: u64) -> bool {
        match addr.checked_sub(self.segment.vaddr_start) {
            Some(offset) => offset < self.segment.size,
            None => false,
        }
    }
}

pub struct Symbolizer {
    symbol_manager: wholesym::SymbolManager,
    symbol_maps: Vec<LoadedBinary>,
    lookup_segments: Vec<LookupSegment>,
    save_location: bool,
}

/// ELF gABI assigns PT_LOAD the value 1.
pub const ELF_PT_LOAD: u32 = 1;

/// The mapping of a module. `None` when it has no loadable segment or its addresses overflow.
fn module_mapping(binary: &ElfInfo) -> Option<ModuleMapping> {
    let load_segments = binary
        .segments
        .iter()
        .filter(|segment| segment.program_header_type == ELF_PT_LOAD)
        .filter(|segment| segment.size > 0)
        .map(|segment| Segment {
            vaddr_start: segment.addr,
            size: segment.size,
        })
        .collect::<Vec<_>>();
    let first_segment = load_segments
        .iter()
        .map(|segment| segment.vaddr_start)
        .min()?;
    Some(ModuleMapping {
        load_bias: binary.addr,
        mapping_start: binary.addr.checked_add(first_segment)?,
        load_segments,
    })
}

fn lookup_address(runtime_addr: u64, load_bias: u64) -> Option<wholesym::LookupAddress> {
    runtime_addr
        .checked_sub(load_bias)
        .map(wholesym::LookupAddress::Svma)
}

impl Symbolizer {
    pub fn new(save_location: bool) -> Self {
        let config = wholesym::SymbolManagerConfig::new();
        Self {
            symbol_manager: wholesym::SymbolManager::with_config(config),
            symbol_maps: Vec::new(),
            lookup_segments: Vec::new(),
            save_location,
        }
    }

    pub fn save(&self) -> RestorableState {
        RestorableState {
            binaries: self
                .symbol_maps
                .iter()
                .map(|x| RestorableBinary {
                    filename: x.filename.as_ref().clone(),
                    mapping: x.mapping.clone(),
                })
                .collect(),
            save_location: self.save_location,
        }
    }

    pub async fn restore(state: RestorableState) -> Self {
        let mut symbolizer = Self::new(state.save_location);
        for binary in state.binaries {
            symbolizer
                .load_binary(binary.filename, binary.mapping)
                .await;
        }
        symbolizer.rebuild_lookup_segments();
        symbolizer
    }

    pub async fn lookup_symbol(&self, addr: u64) -> Result<SymbolizedFrame> {
        // search nearest segment by dlpi_addr + dlpi_phdr[x].p_vaddr
        let index = self
            .lookup_segments
            .partition_point(|segment| segment.segment.vaddr_start <= addr);

        let found_segment = self.lookup_segments[..index]
            .last()
            .ok_or_else(|| anyhow::anyhow!("No segments containing vaddr: 0x{addr:x}"))?;

        anyhow::ensure!(
            found_segment.contains_runtime_address(addr),
            "No segments containing vaddr: 0x{addr:x}"
        );

        let binary = self
            .symbol_maps
            .get(found_segment.binary_id as usize)
            .ok_or_else(|| {
                anyhow::anyhow!(
                    "Missing LoadedBinary with id {} for vaddr: 0x{addr:x}",
                    found_segment.binary_id
                )
            })?;

        let lookup_address = lookup_address(addr, binary.mapping.load_bias)
            .ok_or_else(|| anyhow::anyhow!("Address 0x{addr:x} precedes module load bias"))?;

        let offset = match lookup_address {
            wholesym::LookupAddress::Svma(svma) => svma,
            _ => unreachable!("lookup_address always returns an SVMA"),
        };

        let symbol_map = binary
            .symbol_map
            .as_ref()
            .with_context(|| format!("No symbol map for file: {}", binary.filename))?;
        let lookup_result = symbol_map.lookup_sync(lookup_address).with_context(|| {
            format!(
                "No segments containing vaddr: 0x{addr:x}, lib: {}, offset: 0x{offset:x}",
                binary.filename
            )
        })?;

        let mut inlined = Vec::new();
        match lookup_result.frames {
            Some(wholesym::FramesLookupResult::Available(frames)) => {
                for frame in frames.into_iter().rev() {
                    let Some(name) = frame.function else { continue };
                    let location = if self.save_location {
                        let file = frame.file_path.as_ref().map_or("?", |path| path.raw_path());
                        let line = frame
                            .line_number
                            .map_or_else(|| "?".to_owned(), |line| line.to_string());
                        format!("{file}:{line}")
                    } else {
                        String::new()
                    };
                    inlined.push(InlinedFrame { name, location });
                }
            }
            Some(wholesym::FramesLookupResult::External(_)) => {
                log::warn!(
                    "Can't work with external frames, skipping vaddr: 0x{addr:x}, lib: {}, offset: 0x{offset:x}",
                    binary.filename
                );
            }
            None => {}
        }

        Ok(SymbolizedFrame {
            symbol_name: lookup_result.symbol.name,
            library_name: Arc::clone(&binary.filename),
            inlined,
            offset,
        })
    }

    async fn load_binary(&mut self, filename: String, mapping: ModuleMapping) {
        let filepath = std::path::Path::new(&filename);
        log::info!("Processing {:?}", filepath);

        let symbol_map = match self
            .symbol_manager
            .load_symbol_map_for_binary_at_path(filepath, None)
            .await
        {
            Ok(symbol_map) => {
                log::info!(
                    "Loaded symbol map for {:?}, load bias: 0x{:x}, mapping start: 0x{:x} from: {:?}",
                    filepath,
                    mapping.load_bias,
                    mapping.mapping_start,
                    symbol_map.symbol_file_origin()
                );
                Some(symbol_map)
            }
            Err(err) => {
                log::warn!(
                    "Failed to load symbol map for binary: {:?}, err: {}",
                    filepath,
                    err
                );
                log::info!(
                    "Creating empty symbol map for {:?}, load bias: 0x{:x}, mapping start: 0x{:x}",
                    filepath,
                    mapping.load_bias,
                    mapping.mapping_start
                );
                None
            }
        };
        self.symbol_maps.push(LoadedBinary {
            filename: Arc::new(filename),
            mapping,
            symbol_map,
        });
    }

    pub async fn update_symbols(&mut self, loaded_so: &[ElfInfo]) {
        let current_modules = FxHashSet::from_iter(
            self.symbol_maps
                .iter()
                .map(|binary| (binary.filename.as_str(), binary.mapping.mapping_start)),
        );
        let mut loaded_modules = FxHashSet::default();
        let mut modules_to_load = Vec::new();
        for file in loaded_so {
            let Some(mapping) = module_mapping(file) else {
                log::error!(
                    "Failed to find PT_LOAD segments for {}, continue",
                    file.filename
                );
                continue;
            };
            let dso_key = (file.filename.as_str(), mapping.mapping_start);
            if loaded_modules.insert(dso_key) && !current_modules.contains(&dso_key) {
                modules_to_load.push((&file.filename, mapping));
            }
        }

        self.symbol_maps.retain(|binary| {
            loaded_modules.contains(&(binary.filename.as_str(), binary.mapping.mapping_start))
        });
        for (filename, mapping) in modules_to_load {
            self.load_binary(filename.clone(), mapping).await;
        }
        self.rebuild_lookup_segments();
    }

    fn rebuild_lookup_segments(&mut self) {
        self.lookup_segments.clear();

        self.symbol_maps
            .iter()
            .enumerate()
            .for_each(|(ind, binary)| {
                binary.mapping.load_segments.iter().for_each(|dso_segment| {
                    let vaddr_start = if let Some(vaddr_start) = binary
                        .mapping
                        .load_bias
                        .checked_add(dso_segment.vaddr_start)
                    {
                        vaddr_start
                    } else {
                        log::warn!(
                            "Skipping dso segment {:?} from binary {:?} due to u64 overflow",
                            dso_segment,
                            binary.filename
                        );
                        return;
                    };
                    self.lookup_segments.push(LookupSegment {
                        binary_id: ind as u32,
                        segment: Segment {
                            vaddr_start,
                            size: dso_segment.size,
                        },
                    })
                });
            });
        self.lookup_segments
            .sort_by_key(|segment| segment.segment.vaddr_start);
    }
}

impl Default for Symbolizer {
    fn default() -> Self {
        Self::new(true)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::proto::schema::elf_info;

    fn module(filename: &str, addr: u64, segment_addr: u64) -> ElfInfo {
        ElfInfo {
            filename: filename.to_owned(),
            addr,
            segments: vec![elf_info::Segment {
                addr: segment_addr,
                size: 0x1000,
                program_header_type: ELF_PT_LOAD,
            }],
        }
    }

    #[test]
    fn runtime_addresses_are_passed_to_wholesym_as_svma_without_narrowing() {
        assert_eq!(
            lookup_address(0x401156, 0),
            Some(wholesym::LookupAddress::Svma(0x401156))
        );

        let load_bias = 0x7f12_3400_0000;
        assert_eq!(
            lookup_address(load_bias + 0x1234, load_bias),
            Some(wholesym::LookupAddress::Svma(0x1234))
        );
        assert_eq!(
            lookup_address(0x1_0000_1234, 0),
            Some(wholesym::LookupAddress::Svma(0x1_0000_1234))
        );
        assert_eq!(lookup_address(0x1000, 0x2000), None);
    }

    #[test]
    fn module_mapping_uses_only_pt_load_ranges() {
        let binary = ElfInfo {
            filename: "/tmp/a.out".to_owned(),
            addr: 0x7f12_3400_0000,
            segments: vec![
                elf_info::Segment {
                    addr: 0x400040,
                    size: 0x2d8,
                    program_header_type: 6, // PT_PHDR
                },
                elf_info::Segment {
                    addr: 0x400000,
                    size: 0x1000,
                    program_header_type: ELF_PT_LOAD,
                },
                elf_info::Segment {
                    addr: 0x402000,
                    size: 0x800,
                    program_header_type: ELF_PT_LOAD,
                },
            ],
        };
        let mapping = module_mapping(&binary).unwrap();
        assert_eq!(mapping.load_bias, binary.addr);
        assert_eq!(mapping.mapping_start, binary.addr + 0x400000);
        assert_eq!(
            mapping.load_segments,
            [
                Segment {
                    vaddr_start: 0x400000,
                    size: 0x1000,
                },
                Segment {
                    vaddr_start: 0x402000,
                    size: 0x800,
                },
            ]
        );

        // A module without a loadable segment cannot be mapped.
        let header_only = ElfInfo {
            filename: "/tmp/phdr.so".to_owned(),
            addr: 0x700000,
            segments: vec![elf_info::Segment {
                addr: 0x40,
                size: 0x38,
                program_header_type: 6, // PT_PHDR
            }],
        };
        assert!(module_mapping(&header_only).is_none());
        assert!(module_mapping(&ElfInfo::default()).is_none());
    }

    #[test]
    fn module_mapping_rejects_overflowing_mapping_start() {
        let binary = module("/missing/high.so", u64::MAX - 0x10, 0x20);
        assert!(module_mapping(&binary).is_none());
    }

    #[tokio::test]
    async fn lookup_index_skips_overflowing_segment_start() {
        let mut binary = module("/missing/high.so", u64::MAX - 0x10, 0x20);
        binary.segments.insert(
            0,
            elf_info::Segment {
                addr: 0x8,
                size: 0x8,
                program_header_type: ELF_PT_LOAD,
            },
        );

        let mut symbolizer = Symbolizer::new(false);
        symbolizer.update_symbols(&[binary]).await;

        assert_eq!(
            symbolizer.lookup_segments,
            [LookupSegment {
                binary_id: 0,
                segment: Segment {
                    vaddr_start: u64::MAX - 0x8,
                    size: 0x8,
                },
            }]
        );
    }

    #[tokio::test]
    async fn lookup_without_loaded_modules_returns_an_error() {
        let symbolizer = Symbolizer::new(false);
        let error = symbolizer.lookup_symbol(0x1000).await.unwrap_err();
        assert!(error.to_string().contains("No segments containing vaddr"));
    }

    #[tokio::test]
    async fn reload_of_same_library_at_a_new_load_address_replaces_old_mapping() {
        let mut symbolizer = Symbolizer::new(false);
        let filename = "/missing/memhawk-symbolizer-test.so";

        symbolizer
            .update_symbols(&[module(filename, 0x10000, 0x1000)])
            .await;
        assert_eq!(symbolizer.symbol_maps.len(), 1);
        assert_eq!(symbolizer.symbol_maps[0].mapping.load_bias, 0x10000);

        symbolizer
            .update_symbols(&[module(filename, 0x20000, 0x1000)])
            .await;

        assert_eq!(symbolizer.symbol_maps.len(), 1);
        assert_eq!(symbolizer.symbol_maps[0].mapping.load_bias, 0x20000);
        assert_eq!(symbolizer.symbol_maps[0].mapping.mapping_start, 0x21000);

        symbolizer
            .update_symbols(&[
                module(filename, 0x20000, 0x1000),
                module(filename, 0x30000, 0x1000),
            ])
            .await;
        assert_eq!(symbolizer.symbol_maps.len(), 2);
        assert_eq!(symbolizer.symbol_maps[0].mapping.load_bias, 0x20000);
        assert_eq!(symbolizer.symbol_maps[1].mapping.load_bias, 0x30000);

        symbolizer
            .update_symbols(&[module(filename, 0x30000, 0x1000)])
            .await;
        assert_eq!(symbolizer.symbol_maps.len(), 1);
        assert_eq!(symbolizer.symbol_maps[0].mapping.load_bias, 0x30000);
        assert_eq!(
            symbolizer.lookup_segments,
            [LookupSegment {
                binary_id: 0,
                segment: Segment {
                    vaddr_start: 0x31000,
                    size: 0x1000,
                },
            }]
        );
    }

    #[tokio::test]
    async fn lookup_selects_the_module_whose_segments_contain_the_address() {
        let mut symbolizer = Symbolizer::new(false);
        let mut first = module("/missing/first.so", 0x10000, 0x1000);
        first.segments.push(elf_info::Segment {
            addr: 0x5000,
            size: 0x1000,
            program_header_type: ELF_PT_LOAD,
        });
        let second = module("/missing/second.so", 0x12000, 0x1000);
        symbolizer.update_symbols(&[second, first]).await;

        for (addr, filename) in [
            (0x11000, "/missing/first.so"),
            (0x11fff, "/missing/first.so"),
            (0x13000, "/missing/second.so"),
            (0x13fff, "/missing/second.so"),
            (0x15000, "/missing/first.so"),
            (0x15fff, "/missing/first.so"),
        ] {
            let error = symbolizer.lookup_symbol(addr).await.unwrap_err();
            assert_eq!(
                error.to_string(),
                format!("No symbol map for file: {filename}")
            );
        }

        for hole in [0x10fff, 0x12000, 0x14000, 0x16000] {
            let error = symbolizer.lookup_symbol(hole).await.unwrap_err();
            assert!(
                error.to_string().contains("No segments containing vaddr"),
                "0x{hole:x}: {error}"
            );
        }
    }

    #[tokio::test]
    async fn restore_preserves_module_mapping_and_reports_missing_symbols() {
        let mut symbolizer = Symbolizer::new(false);
        let filename = "/missing/memhawk-symbolizer-restore-test.so";
        symbolizer
            .update_symbols(&[module(filename, 0x30000, 0x2000)])
            .await;

        let encoded = bitcode::encode(&symbolizer.save());
        let state: RestorableState = bitcode::decode(&encoded).unwrap();
        let restored = Symbolizer::restore(state).await;

        assert_eq!(restored.symbol_maps.len(), 1);
        assert_eq!(
            restored.symbol_maps[0].mapping,
            symbolizer.symbol_maps[0].mapping
        );
        assert_eq!(restored.lookup_segments, symbolizer.lookup_segments);
        let error = restored.lookup_symbol(0x32000).await.unwrap_err();
        assert!(error.to_string().contains(filename));
    }
}
