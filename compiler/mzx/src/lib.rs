pub mod package;
mod sha256;

/// MZ-Safe feature gate: the MZX 1.0 bytecode and the package 2.0 scalar
/// profile have no representation for memory-bearing MIR. Fail closed.
fn mzs010_gate() -> String {
    mozhi_mir::safety::Mzs::UnsupportedForBackend
        .plain("memory-bearing MIR is not supported by the MZX scalar profile")
}

/// Decode either legacy MIR 1.0 or the explicit package 2.0 envelope.
/// Old artifacts retain their exact encoder and verifier behavior.
pub fn decode_program(bytes: &[u8]) -> Result<mozhi_mir::Module, String> {
    if bytes.get(..6) == Some(&b"MZX\0\x02\0"[..]) {
        Ok(package::decode(bytes)?.module)
    } else {
        decode(bytes)
    }
}

// Legacy MIR 1.0 encoder/decoder. Keep byte compatibility.
use mozhi_mir::*;
// File budget: raised from 16 MiB (3.15) to 1 GiB in 3.16.1 so large MZX
// modules can be built, distributed via release tags and run with
// `mz run <url>` without an artificial ceiling. All length fields in the
// format are u32, so 1 GiB stays well inside the wire-format range; CRC32
// and the strict header/section checks are unchanged.
pub const MAX_FILE: usize = 1 << 30;
pub const FORMAT_MAJOR: u16 = 1;
pub const FORMAT_MINOR: u16 = 0;
pub const RUNTIME_ABI: u32 = 1;
fn crc32(bytes: &[u8]) -> u32 {
    let mut c = !0u32;
    for (i, b) in bytes.iter().enumerate() {
        c ^= if (40..44).contains(&i) { 0 } else { *b as u32 };
        for _ in 0..8 {
            c = (c >> 1) ^ ((0u32.wrapping_sub(c & 1)) & 0xedb88320);
        }
    }
    !c
}
fn u32w(b: &mut Vec<u8>, v: u32) {
    b.extend(v.to_le_bytes());
}
fn u64w(b: &mut Vec<u8>, v: u64) {
    b.extend(v.to_le_bytes());
}
fn string(b: &mut Vec<u8>, s: &str) {
    u32w(b, s.len() as u32);
    b.extend(s.as_bytes());
}
pub fn encode(m: &Module) -> Result<Vec<u8>, String> {
    m.verify()?;
    let mut b = vec![0; 72];
    u32w(&mut b, m.entry);
    u32w(&mut b, m.strings.len() as u32);
    for s in &m.strings {
        string(&mut b, s);
    }
    u32w(&mut b, m.functions.len() as u32);
    for f in &m.functions {
        string(&mut b, &f.name);
        u32w(&mut b, f.params);
        u32w(&mut b, f.slots.len() as u32);
        for t in &f.slots {
            b.push(match t {
                Type::Number => 0,
                Type::Bool => 1,
                Type::String => 2,
                Type::Owned(_) => return Err(mzs010_gate()),
                Type::Ref(..) => return Err(mzs010_gate()),
            });
        }
        u32w(&mut b, f.blocks.len() as u32);
        for block in &f.blocks {
            u32w(&mut b, block.instructions.len() as u32);
            for i in &block.instructions {
                match i {
                    Inst::Const(d, c) => {
                        b.push(0);
                        u32w(&mut b, *d);
                        match c {
                            Constant::Int(v) => {
                                b.push(0);
                                u64w(&mut b, *v as u64)
                            }
                            Constant::Float(v) => {
                                b.push(1);
                                u64w(&mut b, *v)
                            }
                            Constant::Bool(v) => {
                                b.push(2);
                                b.push(*v as u8)
                            }
                            Constant::String(s) => {
                                b.push(3);
                                u32w(&mut b, *s)
                            }
                        }
                    }
                    Inst::Copy(d, s) => {
                        b.push(1);
                        u32w(&mut b, *d);
                        u32w(&mut b, *s)
                    }
                    Inst::Binary(d, op, a, c) => {
                        b.push(2);
                        u32w(&mut b, *d);
                        b.push(*op as u8);
                        u32w(&mut b, *a);
                        u32w(&mut b, *c)
                    }
                    Inst::Truthy(d, s) | Inst::Not(d, s) | Inst::Neg(d, s) => {
                        b.push(match i {
                            Inst::Truthy(..) => 3,
                            Inst::Not(..) => 4,
                            _ => 5,
                        });
                        u32w(&mut b, *d);
                        u32w(&mut b, *s)
                    }
                    Inst::Call {
                        dst,
                        function,
                        args,
                    } => {
                        b.push(6);
                        u32w(&mut b, *dst);
                        u32w(&mut b, *function);
                        u32w(&mut b, args.len() as u32);
                        for a in args {
                            u32w(&mut b, *a);
                        }
                    }
                    Inst::Print(s) => {
                        b.push(7);
                        u32w(&mut b, *s)
                    }
                    Inst::Move(..) | Inst::Drop(_) | Inst::AllocOwned(..) => {
                        return Err(mzs010_gate())
                    }
                    Inst::BorrowShared(..)
                    | Inst::BorrowMut(..)
                    | Inst::ReadRef(..)
                    | Inst::EndBorrow(_) => return Err(mzs010_gate()),
                }
            }
            match block.term {
                Term::Return(s) => {
                    b.push(0);
                    u32w(&mut b, s)
                }
                Term::Jump(t) => {
                    b.push(1);
                    u32w(&mut b, t)
                }
                Term::Branch { cond, yes, no } => {
                    b.push(2);
                    u32w(&mut b, cond);
                    u32w(&mut b, yes);
                    u32w(&mut b, no)
                }
            }
        }
    }
    if b.len() > MAX_FILE {
        return Err("MZX001: file budget exceeded".into());
    }
    let len = b.len() as u64;
    let mut h = Vec::new();
    h.extend(b"MZX\0");
    h.extend(FORMAT_MAJOR.to_le_bytes());
    h.extend(FORMAT_MINOR.to_le_bytes());
    u32w(&mut h, 48);
    u32w(&mut h, RUNTIME_ABI);
    u32w(&mut h, 0);
    u32w(&mut h, 1);
    u64w(&mut h, 48);
    u64w(&mut h, len);
    u32w(&mut h, 0);
    u32w(&mut h, 0);
    u32w(&mut h, 1);
    u32w(&mut h, 0);
    u64w(&mut h, 72);
    u64w(&mut h, len - 72);
    b[..72].copy_from_slice(&h);
    let crc = crc32(&b);
    b[40..44].copy_from_slice(&crc.to_le_bytes());
    Ok(b)
}
struct Reader<'a> {
    bytes: &'a [u8],
    pos: usize,
    string_bytes: usize,
    blocks: usize,
    insts: usize,
}
impl Reader<'_> {
    fn take(&mut self, n: usize) -> Result<&[u8], String> {
        let end = self
            .pos
            .checked_add(n)
            .filter(|e| *e <= self.bytes.len())
            .ok_or("MZX001: truncated/overflowed input")?;
        let s = &self.bytes[self.pos..end];
        self.pos = end;
        Ok(s)
    }
    fn byte(&mut self) -> Result<u8, String> {
        Ok(self.take(1)?[0])
    }
    fn u16(&mut self) -> Result<u16, String> {
        Ok(u16::from_le_bytes(self.take(2)?.try_into().unwrap()))
    }
    fn u32(&mut self) -> Result<u32, String> {
        Ok(u32::from_le_bytes(self.take(4)?.try_into().unwrap()))
    }
    fn u64(&mut self) -> Result<u64, String> {
        Ok(u64::from_le_bytes(self.take(8)?.try_into().unwrap()))
    }
    fn count(&mut self, max: usize) -> Result<usize, String> {
        let n = self.u32()? as usize;
        if n > max || n > self.bytes.len() - self.pos {
            return Err("MZX001: count budget exceeded".into());
        }
        Ok(n)
    }
    fn string(&mut self) -> Result<String, String> {
        let n = self.count(MAX_STRING)?;
        self.string_bytes = self
            .string_bytes
            .checked_add(n)
            .ok_or("MZX001: string overflow")?;
        if self.string_bytes > MAX_STRING_BYTES {
            return Err("MZX001: string budget exceeded".into());
        }
        String::from_utf8(self.take(n)?.to_vec()).map_err(|_| "MZX001: invalid UTF-8".into())
    }
}
pub fn decode(bytes: &[u8]) -> Result<Module, String> {
    if bytes.len() < 72 || bytes.len() > MAX_FILE {
        return Err("MZX001: invalid file size".into());
    }
    let mut r = Reader {
        bytes,
        pos: 0,
        string_bytes: 0,
        blocks: 0,
        insts: 0,
    };
    if r.take(4)? != b"MZX\0"
        || r.u16()? != FORMAT_MAJOR
        || r.u16()? != FORMAT_MINOR
        || r.u32()? != 48
        || r.u32()? != RUNTIME_ABI
        || r.u32()? != 0
        || r.u32()? != 1
        || r.u64()? != 48
        || r.u64()? != bytes.len() as u64
    {
        return Err("MZX001: unsupported header/version/ABI/features".into());
    }
    let crc = r.u32()?;
    if r.u32()? != 0
        || r.u32()? != 1
        || r.u32()? != 0
        || r.u64()? != 72
        || r.u64()? != bytes.len() as u64 - 72
    {
        return Err("MZX001: invalid section directory".into());
    }
    if crc != crc32(bytes) {
        return Err("MZX001: checksum mismatch (not a signature)".into());
    }
    let entry = r.u32()?;
    let ns = r.count(MAX_STRINGS)?;
    let mut strings = Vec::new();
    for _ in 0..ns {
        strings.push(r.string()?);
    }
    let nf = r.count(MAX_FUNCTIONS)?;
    let mut functions = Vec::new();
    for _ in 0..nf {
        let name = r.string()?;
        let params = r.u32()?;
        if params as usize > MAX_PARAMS {
            return Err("MZX001: parameter budget exceeded".into());
        }
        let ns = r.count(MAX_SLOTS)?;
        let mut slots = Vec::new();
        for _ in 0..ns {
            slots.push(match r.byte()? {
                0 => Type::Number,
                1 => Type::Bool,
                2 => Type::String,
                _ => return Err("MZX001: invalid type".into()),
            });
        }
        let nb = r.count(MAX_BLOCKS)?;
        r.blocks += nb;
        if r.blocks > MAX_BLOCKS {
            return Err("MZX001: block budget exceeded".into());
        }
        let mut blocks = Vec::new();
        for _ in 0..nb {
            let ni = r.count(MAX_INSTS)?;
            r.insts += ni;
            if r.insts > MAX_INSTS {
                return Err("MZX001: instruction budget exceeded".into());
            }
            let mut instructions = Vec::new();
            for _ in 0..ni {
                let tag = r.byte()?;
                let d = r.u32()?;
                instructions.push(match tag {
                    0 => Inst::Const(
                        d,
                        match r.byte()? {
                            0 => Constant::Int(r.u64()? as i64),
                            1 => Constant::Float(r.u64()?),
                            2 => Constant::Bool(match r.byte()? {
                                0 => false,
                                1 => true,
                                _ => return Err("MZX001: noncanonical bool".into()),
                            }),
                            3 => Constant::String(r.u32()?),
                            _ => return Err("MZX001: invalid constant".into()),
                        },
                    ),
                    1 => Inst::Copy(d, r.u32()?),
                    2 => {
                        let op = match r.byte()? {
                            0 => Bin::Add,
                            1 => Bin::Sub,
                            2 => Bin::Mul,
                            3 => Bin::Div,
                            4 => Bin::Rem,
                            5 => Bin::Eq,
                            6 => Bin::Ne,
                            7 => Bin::Lt,
                            8 => Bin::Le,
                            9 => Bin::Gt,
                            10 => Bin::Ge,
                            _ => return Err("MZX001: invalid operator".into()),
                        };
                        Inst::Binary(d, op, r.u32()?, r.u32()?)
                    }
                    3 => Inst::Truthy(d, r.u32()?),
                    4 => Inst::Not(d, r.u32()?),
                    5 => Inst::Neg(d, r.u32()?),
                    6 => {
                        let function = r.u32()?;
                        let n = r.count(MAX_PARAMS)?;
                        let mut args = Vec::new();
                        for _ in 0..n {
                            args.push(r.u32()?);
                        }
                        Inst::Call {
                            dst: d,
                            function,
                            args,
                        }
                    }
                    7 => Inst::Print(d),
                    _ => return Err("MZX001: invalid instruction".into()),
                });
            }
            let term = match r.byte()? {
                0 => Term::Return(r.u32()?),
                1 => Term::Jump(r.u32()?),
                2 => Term::Branch {
                    cond: r.u32()?,
                    yes: r.u32()?,
                    no: r.u32()?,
                },
                _ => return Err("MZX001: invalid terminator".into()),
            };
            blocks.push(Block { instructions, term });
        }
        functions.push(Function {
            name,
            params,
            slots,
            blocks,
        });
    }
    if r.pos != bytes.len() {
        return Err("MZX001: trailing payload".into());
    }
    let m = Module {
        entry,
        strings,
        functions,
    };
    m.verify()?;
    Ok(m)
}
#[cfg(test)]
mod tests {
    use super::*;
    fn m() -> Module {
        Module {
            entry: 0,
            strings: vec!["தமிழ்".into()],
            functions: vec![Function {
                name: "main".into(),
                params: 0,
                slots: vec![Type::Number],
                blocks: vec![Block {
                    instructions: vec![Inst::Const(0, Constant::Int(42))],
                    term: Term::Return(0),
                }],
            }],
        }
    }
    #[test]
    fn roundtrip_deterministic() {
        let a = encode(&m()).unwrap();
        assert_eq!(decode(&a).unwrap(), m());
        assert_eq!(a, encode(&m()).unwrap());
    }
    #[test]
    fn rejects_memory_bearing_modules() {
        let mut m = m();
        m.functions[0]
            .slots
            .push(mozhi_mir::Type::Owned(mozhi_mir::Scalar::Number));
        m.functions[0].blocks[0].instructions = vec![
            Inst::AllocOwned(1, mozhi_mir::Scalar::Number),
            Inst::Drop(1),
            Inst::Const(0, Constant::Int(1)),
        ];
        let e = encode(&m).unwrap_err();
        assert!(e.contains("MZS010"), "{e}");
    }
    #[test]
    fn rejects_every_truncation() {
        let a = encode(&m()).unwrap();
        for n in 0..a.len() {
            assert!(decode(&a[..n]).is_err(), "{n}");
        }
    }
    #[test]
    fn rejects_every_single_byte_mutation() {
        let a = encode(&m()).unwrap();
        for n in 0..a.len() {
            let mut b = a.clone();
            b[n] ^= 128;
            assert!(decode(&b).is_err(), "{n}");
        }
    }
    #[test]
    fn checksum_does_not_replace_verification() {
        let mut a = encode(&m()).unwrap();
        let n = a.len();
        a[n - 4..].copy_from_slice(&999u32.to_le_bytes());
        let c = crc32(&a);
        a[40..44].copy_from_slice(&c.to_le_bytes());
        assert!(decode(&a).is_err());
    }
    #[test]
    fn hostile_counts_and_random_input_never_panic() {
        let mut x = 42u64;
        for len in 0..512 {
            let mut a = vec![0; len];
            for b in &mut a {
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                *b = x as u8;
            }
            assert!(decode(&a).is_err());
        }
    }
}
