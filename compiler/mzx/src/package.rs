//! MZX package 2.0, phase 1: one verified scalar MIR 1.0 program, no foreign code.
//! See docs/UNIVERSAL_312_FORMAT.md. Never extracts files or loads native modules.
use crate::{sha256::digest, Module, MAX_FILE, RUNTIME_ABI};

pub const MAJOR: u16 = 2;
pub const MINOR: u16 = 0;
const HEADER: usize = 96;
const INDEX: usize = 64;
const ENTRY: &str = "mozhi/entry.mzx";
const PROFILE: &str = "mozhi-native-scalar";

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Manifest {
    pub name: String,
    pub entry: String,
    pub profile: String,
    pub minimum_runtime: String,
}
fn error(s: &str) -> String { format!("PKG001: {s}") }
fn valid_name(s: &str) -> bool {
    !s.is_empty() && s.len() <= 128 && s.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')
}
fn put32(b: &mut [u8], at: usize, n: usize) { b[at..at+4].copy_from_slice(&(n as u32).to_le_bytes()); }
fn put64(b: &mut [u8], at: usize, n: usize) { b[at..at+8].copy_from_slice(&(n as u64).to_le_bytes()); }
fn word(b: &[u8], at: usize) -> Result<usize,String> {
    let bytes=b.get(at..at+4).ok_or_else(||error("truncated metadata"))?;
    Ok(u32::from_le_bytes(bytes.try_into().unwrap()) as usize)
}
fn wide(b: &[u8], at: usize) -> Result<usize,String> {
    let bytes=b.get(at..at+8).ok_or_else(||error("truncated metadata"))?;
    usize::try_from(u64::from_le_bytes(bytes.try_into().unwrap())).map_err(|_|error("offset exceeds host size"))
}
fn text(b: &mut Vec<u8>, s: &str) { b.extend((s.len() as u32).to_le_bytes()); b.extend(s.as_bytes()); }
fn read_text<'a>(b: &'a [u8], pos: &mut usize) -> Result<&'a str,String> {
    let n=word(b,*pos)?; *pos+=4;
    if n>128 {return Err(error("manifest string limit"));}
    let end=pos.checked_add(n).ok_or_else(||error("manifest overflow"))?;
    let s=std::str::from_utf8(b.get(*pos..end).ok_or_else(||error("truncated manifest"))?)
        .map_err(|_|error("manifest must be UTF-8"))?;
    *pos=end; Ok(s)
}
fn checksum(b: &[u8]) -> [u8;32] { digest(&[&b[..64], &[0;32], &b[HEADER..]]) }

/// Deterministic writer: validates MIR before packaging. No timestamps/host paths.
pub fn encode(module: &Module, name: &str) -> Result<Vec<u8>,String> {
    if !valid_name(name) { return Err(error("package name must be 1..128 ASCII letters/digits/_/-")); }
    let payload=crate::encode(module)?;
    let mut manifest=vec![];
    for s in [name,ENTRY,PROFILE,"3.12.0"] { text(&mut manifest,s); }
    let index_at=HEADER+manifest.len();
    let payload_at=index_at+INDEX;
    let total=payload_at.checked_add(payload.len()).ok_or_else(||error("package size overflow"))?;
    if total>MAX_FILE { return Err(error("package exceeds the MZX file budget")); }
    let mut b=vec![0u8;HEADER];
    b[..4].copy_from_slice(b"MZX\0");
    b[4..6].copy_from_slice(&MAJOR.to_le_bytes());
    b[6..8].copy_from_slice(&MINOR.to_le_bytes());
    put32(&mut b,8,HEADER); put32(&mut b,12,RUNTIME_ABI as usize);
    put64(&mut b,16,total); put32(&mut b,24,manifest.len()); put32(&mut b,28,1);
    put64(&mut b,32,index_at); put64(&mut b,40,payload_at);
    // 48..64 reserved flags/compression/signature fields: all zero for phase 1.
    b.extend(manifest);
    let mut index=[0u8;INDEX];
    put32(&mut index,0,1); // kind: verified Mozhi MIR 1.0
    put32(&mut index,4,0); // target: architecture-independent scalar MIR
    put64(&mut index,8,payload_at); put64(&mut index,16,payload.len());
    index[24..56].copy_from_slice(&digest(&[&payload]));
    b.extend(index); b.extend(payload);
    let hash=checksum(&b); b[64..96].copy_from_slice(&hash);
    Ok(b)
}

/// Borrowed payload, fully integrity/structure/MIR verified. No execution occurs.
pub struct Package<'a> {
    pub manifest: Manifest,
    pub payload: &'a [u8],
    pub module: Module,
}
pub fn decode(b: &[u8]) -> Result<Package<'_>,String> {
    if b.len()<HEADER || b.len()>MAX_FILE {return Err(error("invalid package size"));}
    if &b[..4]!=b"MZX\0" || b[4..6]!=MAJOR.to_le_bytes() || b[6..8]!=MINOR.to_le_bytes() {
        return Err(error("unsupported package format; expected MZX 2.0"));
    }
    if word(b,8)?!=HEADER || word(b,12)?!=RUNTIME_ABI as usize || wide(b,16)?!=b.len() {
        return Err(error("header size/runtime ABI/length mismatch"));
    }
    if b[48..64].iter().any(|x|*x!=0) {return Err(error("unsupported flags/compression/signature"));}
    if b[64..96]!=checksum(b) {return Err(error("package SHA256 mismatch"));}
    let manifest_size=word(b,24)?;
    if manifest_size>1024 || word(b,28)?!=1 {return Err(error("manifest/artifact count limit"));}
    let index_at=HEADER+manifest_size;
    let payload_at=index_at+INDEX;
    if wide(b,32)?!=index_at || wide(b,40)?!=payload_at || payload_at>=b.len() {
        return Err(error("noncanonical/overlapping package offsets"));
    }
    let mut pos=0;
    let manifest_bytes=&b[HEADER..index_at];
    let name=read_text(manifest_bytes,&mut pos)?;
    let entry=read_text(manifest_bytes,&mut pos)?;
    let profile=read_text(manifest_bytes,&mut pos)?;
    let minimum_runtime=read_text(manifest_bytes,&mut pos)?;
    if pos!=manifest_bytes.len() || !valid_name(name) || entry!=ENTRY || profile!=PROFILE || minimum_runtime!="3.12.0" {
        return Err(error("unsupported or invalid manifest/profile/runtime"));
    }
    let index=&b[index_at..payload_at];
    if word(index,0)?!=1 || word(index,4)?!=0 || wide(index,8)?!=payload_at
        || wide(index,16)?!=b.len()-payload_at || index[56..].iter().any(|x|*x!=0) {
        return Err(error("unsupported artifact kind/target or invalid index"));
    }
    let payload=&b[payload_at..];
    if index[24..56]!=digest(&[payload]) {return Err(error("artifact SHA256 mismatch"));}
    // Deliberately not recursive: an artifact must be a legacy MIR, never a
    // nested package, source, opaque native executable or foreign module.
    let module=crate::decode(payload).map_err(|e|format!("PKG001: invalid MIR artifact: {e}"))?;
    Ok(Package { manifest: Manifest { name:name.into(),entry:entry.into(),profile:profile.into(),minimum_runtime:minimum_runtime.into() }, payload,module })
}

#[cfg(test)]
mod tests {
    use super::*;
    fn sample() -> Module { crate::decode(include_bytes!("../../../tests/fixtures/native311/scalar.mzx")).unwrap() }
    fn rehash(b: &mut [u8]) { let h=checksum(b); b[64..96].copy_from_slice(&h); }
    #[test]
    fn deterministic_roundtrip_and_legacy_identity() {
        let m=sample(); let a=encode(&m,"hello").unwrap();
        assert_eq!(a,encode(&m,"hello").unwrap());
        let p=decode(&a).unwrap(); assert_eq!(p.module,m);
        assert_eq!(p.manifest.name,"hello");
        assert_eq!(p.payload,crate::encode(&m).unwrap());
        assert!(crate::decode(&a).is_err(),"old decoder must not misread a package");
    }
    #[test]
    fn every_truncation_and_byte_mutation_rejected() {
        let a=encode(&sample(),"hello").unwrap();
        for n in 0..a.len() {
            assert!(decode(&a[..n]).is_err(),"truncation {n}");
            let mut b=a.clone(); b[n]^=0x80;
            assert!(decode(&b).is_err(),"mutation {n}");
        }
    }
    #[test]
    fn rechecksummed_invalid_metadata_and_payload_rejected() {
        let a=encode(&sample(),"hello").unwrap();
        for (at,n) in [(8,0),(12,99),(24,u32::MAX as usize),(28,2),(32,1),(40,1),(48,1)] {
            let mut b=a.clone(); put32(&mut b,at,n); rehash(&mut b);
            assert!(decode(&b).is_err(),"header {at}");
        }
        let index=wide(&a,32).unwrap();
        for (off,n) in [(0,2),(4,1),(8,0),(16,0),(56,1)] {
            let mut b=a.clone(); put32(&mut b,index+off,n); rehash(&mut b);
            assert!(decode(&b).is_err(),"index {off}");
        }
        let mut b=a.clone(); b[HEADER+4]=b'/'; rehash(&mut b);
        assert!(decode(&b).is_err());
        let mut b=a.clone(); let n=b.len(); b[n-4..].copy_from_slice(&999u32.to_le_bytes());
        let at=wide(&b,40).unwrap(); let h=digest(&[&b[at..]]);
        b[index+24..index+56].copy_from_slice(&h); rehash(&mut b);
        assert!(decode(&b).is_err(),"hashes cannot replace MIR verification");
    }
    #[test]
    fn names_and_oversized_inputs_fail_closed() {
        for name in ["", "..", "../evil", "a/b", "தமிழ்", "space here", "a\0b"] {
            assert!(encode(&sample(),name).is_err());
        }
        assert!(encode(&sample(),&"a".repeat(129)).is_err());
        assert!(decode(&vec![0;MAX_FILE+1]).is_err());
    }
}
