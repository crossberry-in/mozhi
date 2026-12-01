//! Linux ELF standalone container v2. MZX format/ABI are unchanged.
//! A loadable, read-only launch marker survives normal strip; a named non-debug
//! PROGBITS section retains the bounded MZX payload when ELF tools rewrite EOF.
//! No objcopy/linker/compiler subprocess is used to build or run the container.
use mozhi_mir::Module;
use std::{fs::File, io::Read};

const MODE_SECTION: &str = ".mozhi.mode";
const PAYLOAD_SECTION: &str = ".mozhi.mzx";
const MAGIC: &[u8; 8] = b"MZLAUNCH";
const MAX_IMAGE: usize = 160 << 20;
const MAX_SECTIONS: usize = 8192;
const MAX_NAMES: usize = 1 << 20;

const fn cli_marker() -> [u8; 32] {
    let mut bytes = [0; 32];
    let mut i = 0;
    while i < 8 {
        bytes[i] = MAGIC[i];
        i += 1;
    }
    bytes[16] = 255;
    bytes[17] = 255;
    bytes[18] = 255;
    bytes[19] = 255; // complement of CLI mode, detects accidental mode damage
    bytes[8] = 1; // launch marker version, not MZX/ABI version
    bytes
}
#[used]
#[link_section = ".mozhi.mode"]
static LAUNCH: [u8; 32] = cli_marker();

fn error(message: &str) -> String {
    format!("MZX001: standalone: {message}")
}
fn range(bytes: &[u8], offset: usize, size: usize) -> Result<&[u8], String> {
    bytes
        .get(
            offset
                ..offset
                    .checked_add(size)
                    .ok_or_else(|| error("range overflow"))?,
        )
        .ok_or_else(|| error("truncated ELF range"))
}
fn u16_at(bytes: &[u8], offset: usize) -> Result<usize, String> {
    Ok(u16::from_le_bytes(range(bytes, offset, 2)?.try_into().unwrap()) as usize)
}
fn u32_at(bytes: &[u8], offset: usize) -> Result<u32, String> {
    Ok(u32::from_le_bytes(
        range(bytes, offset, 4)?.try_into().unwrap(),
    ))
}
fn u64_at(bytes: &[u8], offset: usize) -> Result<usize, String> {
    usize::try_from(u64::from_le_bytes(
        range(bytes, offset, 8)?.try_into().unwrap(),
    ))
    .map_err(|_| error("ELF offset exceeds host size"))
}
fn marker_kind(marker: &[u8]) -> Result<bool, String> {
    if marker.len() != 32
        || &marker[..8] != MAGIC
        || marker[8..12] != 1u32.to_le_bytes()
        || marker[20..] != [0; 12]
        || u32_at(marker, 16)? != !u32_at(marker, 12)?
    {
        return Err(error("invalid launch marker"));
    }
    match u32_at(marker, 12)? {
        0 => Ok(false),
        1 => Ok(true),
        _ => Err(error("unsupported launch mode")),
    }
}
/// Must run before collecting/decoding user arguments or entering the CLI.
pub fn is_standalone() -> Result<bool, String> {
    // SAFETY: immutable mapped bytes; the builder patches the file, never live
    // memory. Volatile prevents LLVM from folding the unpatched static to zero.
    let marker = unsafe { std::ptr::read_volatile(std::ptr::addr_of!(LAUNCH)) };
    marker_kind(&marker)
}

struct Section {
    name: String,
    kind: u32,
    flags: usize,
    offset: usize,
    size: usize,
}
struct Elf {
    table: usize,
    names_index: usize,
    sections: Vec<Section>,
}
impl Elf {
    fn parse(bytes: &[u8]) -> Result<Self, String> {
        if bytes.len() > MAX_IMAGE
            || range(bytes, 0, 7)? != b"\x7fELF\x02\x01\x01"
            || !matches!(u16_at(bytes, 16)?, 2 | 3)
            || !matches!(u16_at(bytes, 18)?, 62 | 183)
            || u16_at(bytes, 52)? != 64
            || u16_at(bytes, 58)? != 64
        {
            return Err(error("expected supported little-endian ELF64 executable"));
        }
        let table = u64_at(bytes, 40)?;
        let count = u16_at(bytes, 60)?;
        let names_index = u16_at(bytes, 62)?;
        if count == 0 || count >= MAX_SECTIONS || names_index == 0 || names_index >= count {
            return Err(error("invalid/unsupported ELF section table"));
        }
        range(bytes, table, count * 64)?;
        let names_header = table + names_index * 64;
        let names_offset = u64_at(bytes, names_header + 24)?;
        let names_size = u64_at(bytes, names_header + 32)?;
        if u32_at(bytes, names_header + 4)? != 3 || names_size > MAX_NAMES {
            return Err(error("invalid ELF section name table"));
        }
        let names = range(bytes, names_offset, names_size)?;
        let mut sections = Vec::with_capacity(count);
        for i in 0..count {
            let header = table + i * 64;
            let name_index = u32_at(bytes, header)? as usize;
            let name_bytes = names
                .get(name_index..)
                .ok_or_else(|| error("bad section name index"))?;
            let end = name_bytes
                .iter()
                .take(257)
                .position(|b| *b == 0)
                .ok_or_else(|| error("unterminated/oversized section name"))?;
            let name = std::str::from_utf8(&name_bytes[..end])
                .map_err(|_| error("invalid section name UTF-8"))?
                .to_owned();
            let kind = u32_at(bytes, header + 4)?;
            let flags = u64_at(bytes, header + 8)?;
            let offset = u64_at(bytes, header + 24)?;
            let size = u64_at(bytes, header + 32)?;
            if kind != 8 {
                // NOBITS (.bss) occupies memory, not file bytes
                range(bytes, offset, size)?;
            }
            sections.push(Section {
                name,
                kind,
                flags,
                offset,
                size,
            });
        }
        Ok(Self {
            table,
            names_index,
            sections,
        })
    }
    fn unique(&self, name: &str) -> Result<&Section, String> {
        let mut matches = self.sections.iter().filter(|s| s.name == name);
        let section = matches
            .next()
            .ok_or_else(|| error(&format!("{name} section missing")))?;
        if matches.next().is_some() {
            return Err(error("duplicate standalone section"));
        }
        Ok(section)
    }
    fn mode(&self, bytes: &[u8]) -> Result<bool, String> {
        let section = self.unique(MODE_SECTION)?;
        // The marker must be in read-only loadable data, never writable/executable.
        // Newer LLVM sets SHF_GNU_RETAIN on #[used] statics. This linker GC hint
        // changes no memory permissions; accept only it in addition to SHF_ALLOC.
        const SHF_GNU_RETAIN: usize = 0x20_0000;
        if section.kind != 1
            || section.flags & !SHF_GNU_RETAIN != 2
            || !(32..=4096).contains(&section.size)
        {
            return Err(error("invalid launch section"));
        }
        let data = range(bytes, section.offset, section.size)?;
        // ASan can append zero-filled global redzones/alignment in this section.
        // Only the first 32 bytes are the live marker; never read a live redzone.
        if data[32..].iter().any(|b| *b != 0) {
            return Err(error("nonzero launch-section padding"));
        }
        marker_kind(&data[..32])
    }
}

pub(crate) fn decode_image(bytes: &[u8]) -> Result<Module, String> {
    let elf = Elf::parse(bytes)?;
    if !elf.mode(bytes)? {
        return Err(error("executable is not marked standalone"));
    }
    let section = elf.unique(PAYLOAD_SECTION)?;
    if section.kind != 1 || section.flags != 0 || section.size > mozhi_mzx::MAX_FILE {
        return Err(error("invalid/oversized embedded MZX section"));
    }
    mozhi_mzx::decode(range(bytes, section.offset, section.size)?)
        .map_err(|e| format!("MZX001: standalone embedded program invalid: {e}"))
}
/// Dedicated native program entry. No CLI usage/options/project discovery occurs.
pub fn entry() -> Result<(), String> {
    let path = std::env::current_exe().map_err(|e| error(&format!("locate executable: {e}")))?;
    let file = File::open(path).map_err(|e| error(&format!("open executable: {e}")))?;
    let mut bytes = Vec::new();
    file.take(MAX_IMAGE as u64 + 1)
        .read_to_end(&mut bytes)
        .map_err(|e| error(&format!("read executable: {e}")))?;
    super::run(
        decode_image(&bytes)?,
        mozhi_engine::Limits::default(),
        false,
    )
}

fn put64(bytes: &mut [u8], at: usize, value: usize) {
    bytes[at..at + 8].copy_from_slice(&(value as u64).to_le_bytes());
}
/// Add a real, non-debug ELF section rather than an unreferenced EOF trailer.
/// Keep the ELF entry point, program headers and all segment permissions unchanged.
pub fn build(mut image: Vec<u8>, payload: &[u8]) -> Result<Vec<u8>, String> {
    mozhi_mzx::decode(payload)?;
    let elf = Elf::parse(&image)?;
    if elf.mode(&image)? || elf.sections.iter().any(|s| s.name == PAYLOAD_SECTION) {
        return Err(error("build host must be the normal mz CLI"));
    }
    let mode_offset = elf.unique(MODE_SECTION)?.offset;
    let count = elf.sections.len();
    let names_section = &elf.sections[elf.names_index];
    let mut names = range(&image, names_section.offset, names_section.size)?.to_vec();
    let name_index = names.len();
    names.extend(PAYLOAD_SECTION.as_bytes());
    names.push(0);
    if names.len() > MAX_NAMES || count + 1 >= MAX_SECTIONS {
        return Err(error("section metadata budget exceeded"));
    }
    let mut headers = range(&image, elf.table, count * 64)?.to_vec();
    image[mode_offset + 12..mode_offset + 16].copy_from_slice(&1u32.to_le_bytes());
    image[mode_offset + 16..mode_offset + 20].copy_from_slice(&(!1u32).to_le_bytes());
    let payload_offset = image.len();
    image.extend(payload);
    let names_offset = image.len();
    image.extend(&names);
    while image.len() % 8 != 0 {
        image.push(0);
    }
    let table_offset = image.len();
    put64(&mut headers, elf.names_index * 64 + 24, names_offset);
    put64(&mut headers, elf.names_index * 64 + 32, names.len());
    let mut section = [0; 64];
    section[..4].copy_from_slice(&(name_index as u32).to_le_bytes());
    section[4..8].copy_from_slice(&1u32.to_le_bytes()); // SHT_PROGBITS, flags=0
    put64(&mut section, 24, payload_offset);
    put64(&mut section, 32, payload.len());
    put64(&mut section, 48, 1); // byte alignment, not mapped/executable memory
    image.extend(headers);
    image.extend(section);
    if image.len() > MAX_IMAGE {
        return Err(error("standalone image budget exceeded"));
    }
    put64(&mut image, 40, table_offset);
    image[60..62].copy_from_slice(&((count + 1) as u16).to_le_bytes());
    Ok(image)
}

#[cfg(test)]
mod tests {
    use super::*;
    /// Explicit host-side verification of a real cross-compiled ARM ELF. This
    /// validates container rewriting/decoding, NOT execution on ARM hardware.
    #[test]
    #[ignore = "set MOZHI_ARM64_ELF to a real cross-compiled CLI or standalone"]
    fn cross_compiled_arm64_container_layout() {
        let path = std::env::var_os("MOZHI_ARM64_ELF").expect("MOZHI_ARM64_ELF is required");
        let image = std::fs::read(path).unwrap();
        assert_eq!(u16_at(&image, 18).unwrap(), 183);
        let m = mozhi_frontend::compile("echo(\"Hello from ARM64!\") echo(6*7)").unwrap();
        let elf = Elf::parse(&image).unwrap();
        let embedded = if elf.mode(&image).unwrap() {
            image.clone()
        } else {
            build(image.clone(), &mozhi_mzx::encode(&m).unwrap()).unwrap()
        };
        assert_eq!(&embedded[16..40], &image[16..40]);
        assert_eq!(decode_image(&embedded).unwrap(), m);
        if let Some(path) = std::env::var_os("MOZHI_ARM64_CONTAINER_OUT") {
            std::fs::write(path, &embedded).unwrap();
        }
        println!("Real AArch64 ELF container round trip verified; ARM execution NOT performed");
    }
    #[test]
    fn launch_flags_allow_only_readonly_alloc_and_optional_retain() {
        let image = std::fs::read(std::env::current_exe().unwrap()).unwrap();
        let elf = Elf::parse(&image).unwrap();
        let index = elf
            .sections
            .iter()
            .position(|s| s.name == MODE_SECTION)
            .unwrap();
        let header = elf.table + index * 64;
        for flags in [2u64, 0x20_0002] {
            let mut candidate = image.clone();
            candidate[header + 8..header + 16].copy_from_slice(&flags.to_le_bytes());
            assert!(!Elf::parse(&candidate).unwrap().mode(&candidate).unwrap());
        }
        // Writable, executable, missing ALLOC, and unknown flag bits fail closed.
        for flags in [0u64, 1, 3, 6, 0x20_0003, 0x20_0006, 0x40_0002] {
            let mut candidate = image.clone();
            candidate[header + 8..header + 16].copy_from_slice(&flags.to_le_bytes());
            assert!(Elf::parse(&candidate).unwrap().mode(&candidate).is_err());
        }
    }

    #[test]
    fn native_image_round_trip_and_malformed_bounds() {
        assert!(!is_standalone().unwrap());
        let image = std::fs::read(std::env::current_exe().unwrap()).unwrap();
        let m = mozhi_frontend::compile("echo(42)").unwrap();
        let payload = mozhi_mzx::encode(&m).unwrap();
        let embedded = build(image.clone(), &payload).unwrap();
        assert_eq!(decode_image(&embedded).unwrap(), m);
        assert!(build(embedded.clone(), &payload).is_err());
        for end in [0, 7, 63, embedded.len() - 1] {
            assert!(decode_image(&embedded[..end]).is_err());
        }
        let mut bad = embedded.clone();
        bad[40..48].copy_from_slice(&u64::MAX.to_le_bytes());
        assert!(decode_image(&bad).is_err());
        let elf = Elf::parse(&embedded).unwrap();
        let mut bad = embedded.clone();
        let section = elf.unique(PAYLOAD_SECTION).unwrap();
        bad[section.offset] ^= 1;
        assert!(decode_image(&bad).is_err());
        let mut bad = embedded.clone();
        let mode = elf.unique(MODE_SECTION).unwrap();
        bad[mode.offset + 12] = 9;
        assert!(decode_image(&bad).is_err());
    }
}
