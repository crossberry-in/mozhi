// Bytecode serialization / deserialization for .mzb files.
// Supports: binary bytecode format, optional encryption, versioning.
//
// Format:
//   MAGIC:     b"MZBC" (4 bytes)
//   VERSION:   u16 (2 bytes)
//   FLAGS:     u16 (2 bytes) — bit0=encrypted, bit1=compressed
//   CHUNK_COUNT: u32 (4 bytes)
//   For each chunk:
//     CODE_LEN:  u32
//     CODE:      bytes (serialized ops)
//     CONST_COUNT: u32
//     CONSTS:    serialized values
//     NAME_COUNT: u32
//     NAMES:     serialized strings
//     PARAM_COUNT: u32
//     PARAMS:    serialized strings
//     HAS_NAME:  u8
//     NAME:      optional string

use crate::opcode::{Chunk, Op};
use crate::value::Value;
use std::io::{Read, Write};

pub const MAGIC: &[u8; 4] = b"MZBC";
pub const VERSION: u16 = 1;
pub const FLAG_ENCRYPTED: u16 = 1;

// ── Serialization ───────────────────────────────────────────

fn write_u8(buf: &mut Vec<u8>, v: u8) { buf.push(v); }
fn write_u16(buf: &mut Vec<u8>, v: u16) { buf.extend_from_slice(&v.to_le_bytes()); }
fn write_u32(buf: &mut Vec<u8>, v: u32) { buf.extend_from_slice(&v.to_le_bytes()); }
fn write_i64(buf: &mut Vec<u8>, v: i64) { buf.extend_from_slice(&v.to_le_bytes()); }
fn write_f64(buf: &mut Vec<u8>, v: f64) { buf.extend_from_slice(&v.to_le_bytes()); }

fn write_string(buf: &mut Vec<u8>, s: &str) {
    write_u32(buf, s.len() as u32);
    buf.extend_from_slice(s.as_bytes());
}

fn write_value(buf: &mut Vec<u8>, v: &Value) {
    match v {
        Value::Int(i) => { write_u8(buf, 1); write_i64(buf, *i); }
        Value::Float(f) => { write_u8(buf, 2); write_f64(buf, *f); }
        Value::Str(s) => { write_u8(buf, 3); write_string(buf, s); }
        Value::Bool(b) => { write_u8(buf, 4); write_u8(buf, if *b { 1 } else { 0 }); }
        Value::Null => { write_u8(buf, 5); }
        Value::Array(a) => {
            write_u8(buf, 6);
            let items = a.borrow();
            write_u32(buf, items.len() as u32);
            for item in items.iter() { write_value(buf, item); }
        }
        Value::Map(m) => {
            write_u8(buf, 7);
            let map = m.borrow();
            write_u32(buf, map.len() as u32);
            for (k, v) in map.iter() {
                write_string(buf, k);
                write_value(buf, v);
            }
        }
        _ => { write_u8(buf, 5); } // serialize others as null
    }
}

fn write_op(buf: &mut Vec<u8>, op: &Op) {
    match op {
        Op::Const(i) => { write_u8(buf, 1); write_u32(buf, *i as u32); }
        Op::GetVar(i) => { write_u8(buf, 2); write_u32(buf, *i as u32); }
        Op::SetVar(i) => { write_u8(buf, 3); write_u32(buf, *i as u32); }
        Op::GetIndex => { write_u8(buf, 4); }
        Op::SetIndex => { write_u8(buf, 5); }
        Op::GetField(i) => { write_u8(buf, 6); write_u32(buf, *i as u32); }
        Op::SetField(i) => { write_u8(buf, 7); write_u32(buf, *i as u32); }
        Op::Add => write_u8(buf, 10),
        Op::Sub => write_u8(buf, 11),
        Op::Mul => write_u8(buf, 12),
        Op::Div => write_u8(buf, 13),
        Op::Mod => write_u8(buf, 14),
        Op::Pow => write_u8(buf, 15),
        Op::Neg => write_u8(buf, 16),
        Op::Not => write_u8(buf, 17),
        Op::And => write_u8(buf, 18),
        Op::Or => write_u8(buf, 19),
        Op::Eq => write_u8(buf, 20),
        Op::Ne => write_u8(buf, 21),
        Op::Lt => write_u8(buf, 22),
        Op::Gt => write_u8(buf, 23),
        Op::Le => write_u8(buf, 24),
        Op::Ge => write_u8(buf, 25),
        Op::Jump(off) => { write_u8(buf, 30); write_i64(buf, *off as i64); }
        Op::JumpIfFalse(off) => { write_u8(buf, 31); write_i64(buf, *off as i64); }
        Op::GetLen => write_u8(buf, 32),
        Op::Swap => write_u8(buf, 33),
        Op::Call(n) => { write_u8(buf, 40); write_u32(buf, *n as u32); }
        Op::CallMethod(n) => { write_u8(buf, 41); write_u32(buf, *n as u32); }
        Op::Return => write_u8(buf, 50),
        Op::Pop => write_u8(buf, 51),
        Op::Array(n) => { write_u8(buf, 60); write_u32(buf, *n as u32); }
        Op::Map(n) => { write_u8(buf, 61); write_u32(buf, *n as u32); }
        Op::Closure(i) => { write_u8(buf, 70); write_u32(buf, *i as u32); }
        Op::LoadModule(a, c) => { write_u8(buf, 80); write_u32(buf, *a as u32); write_u32(buf, *c as u32); }
        Op::Dup => write_u8(buf, 90),
        Op::Halt => write_u8(buf, 255),
    }
}

fn write_chunk(buf: &mut Vec<u8>, chunk: &Chunk) {
    // Code
    write_u32(buf, chunk.code.len() as u32);
    for op in &chunk.code { write_op(buf, op); }

    // Consts
    write_u32(buf, chunk.consts.len() as u32);
    for c in &chunk.consts { write_value(buf, c); }

    // Names
    write_u32(buf, chunk.names.len() as u32);
    for n in &chunk.names { write_string(buf, n); }

    // Params
    write_u32(buf, chunk.params.len() as u32);
    for p in &chunk.params { write_string(buf, p); }

    // Name
    match &chunk.name {
        Some(n) => { write_u8(buf, 1); write_string(buf, n); }
        None => write_u8(buf, 0),
    }
}

/// Serialize chunks to .mzb binary format.
pub fn serialize(chunks: &[Chunk], encrypted: bool, password: Option<&str>) -> Result<Vec<u8>, String> {
    let mut buf = Vec::new();

    // Header
    buf.extend_from_slice(MAGIC);
    write_u16(&mut buf, VERSION);

    let mut flags: u16 = 0;
    if encrypted { flags |= FLAG_ENCRYPTED; }
    write_u16(&mut buf, flags);

    // Chunks
    write_u32(&mut buf, chunks.len() as u32);
    for chunk in chunks { write_chunk(&mut buf, chunk); }

    // Encrypt if requested
    if encrypted {
        let pw = password.unwrap_or("mozhi");
        buf = encrypt(&buf, pw)?;
    }

    Ok(buf)
}

// ── Deserialization ─────────────────────────────────────────

fn read_u8(data: &[u8], pos: &mut usize) -> Result<u8, String> {
    if *pos >= data.len() { return Err("unexpected end of data".into()); }
    let v = data[*pos]; *pos += 1; Ok(v)
}
fn read_u16(data: &[u8], pos: &mut usize) -> Result<u16, String> {
    if *pos + 2 > data.len() { return Err("unexpected end of data".into()); }
    let v = u16::from_le_bytes([data[*pos], data[*pos+1]]); *pos += 2; Ok(v)
}
fn read_u32(data: &[u8], pos: &mut usize) -> Result<u32, String> {
    if *pos + 4 > data.len() { return Err("unexpected end of data".into()); }
    let v = u32::from_le_bytes([data[*pos], data[*pos+1], data[*pos+2], data[*pos+3]]); *pos += 4; Ok(v)
}
fn read_i64(data: &[u8], pos: &mut usize) -> Result<i64, String> {
    if *pos + 8 > data.len() { return Err("unexpected end of data".into()); }
    let mut bytes = [0u8; 8];
    bytes.copy_from_slice(&data[*pos..*pos+8]);
    *pos += 8;
    Ok(i64::from_le_bytes(bytes))
}
fn read_f64(data: &[u8], pos: &mut usize) -> Result<f64, String> {
    if *pos + 8 > data.len() { return Err("unexpected end of data".into()); }
    let mut bytes = [0u8; 8];
    bytes.copy_from_slice(&data[*pos..*pos+8]);
    *pos += 8;
    Ok(f64::from_le_bytes(bytes))
}
fn read_string(data: &[u8], pos: &mut usize) -> Result<String, String> {
    let len = read_u32(data, pos)? as usize;
    if *pos + len > data.len() { return Err("unexpected end of data".into()); }
    let s = std::str::from_utf8(&data[*pos..*pos+len]).map_err(|e| e.to_string())?.to_string();
    *pos += len;
    Ok(s)
}
fn read_value(data: &[u8], pos: &mut usize) -> Result<Value, String> {
    let tag = read_u8(data, pos)?;
    match tag {
        1 => Ok(Value::Int(read_i64(data, pos)?)),
        2 => Ok(Value::Float(read_f64(data, pos)?)),
        3 => Ok(Value::Str(read_string(data, pos)?)),
        4 => Ok(Value::Bool(read_u8(data, pos)? != 0)),
        5 => Ok(Value::Null),
        6 => {
            let len = read_u32(data, pos)? as usize;
            let mut items = Vec::with_capacity(len);
            for _ in 0..len { items.push(read_value(data, pos)?); }
            Ok(Value::Array(std::rc::Rc::new(std::cell::RefCell::new(items))))
        }
        7 => {
            let len = read_u32(data, pos)? as usize;
            let mut map = std::collections::HashMap::new();
            for _ in 0..len {
                let k = read_string(data, pos)?;
                let v = read_value(data, pos)?;
                map.insert(k, v);
            }
            Ok(Value::Map(std::rc::Rc::new(std::cell::RefCell::new(map))))
        }
        _ => Err(format!("unknown value tag: {}", tag)),
    }
}
fn read_op(data: &[u8], pos: &mut usize) -> Result<Op, String> {
    let tag = read_u8(data, pos)?;
    match tag {
        1 => Ok(Op::Const(read_u32(data, pos)? as usize)),
        2 => Ok(Op::GetVar(read_u32(data, pos)? as usize)),
        3 => Ok(Op::SetVar(read_u32(data, pos)? as usize)),
        4 => Ok(Op::GetIndex),
        5 => Ok(Op::SetIndex),
        6 => Ok(Op::GetField(read_u32(data, pos)? as usize)),
        7 => Ok(Op::SetField(read_u32(data, pos)? as usize)),
        10 => Ok(Op::Add), 11 => Ok(Op::Sub), 12 => Ok(Op::Mul), 13 => Ok(Op::Div),
        14 => Ok(Op::Mod), 15 => Ok(Op::Pow), 16 => Ok(Op::Neg), 17 => Ok(Op::Not),
        18 => Ok(Op::And), 19 => Ok(Op::Or),
        20 => Ok(Op::Eq), 21 => Ok(Op::Ne), 22 => Ok(Op::Lt), 23 => Ok(Op::Gt),
        24 => Ok(Op::Le), 25 => Ok(Op::Ge),
        30 => Ok(Op::Jump(read_i64(data, pos)? as isize)),
        31 => Ok(Op::JumpIfFalse(read_i64(data, pos)? as isize)),
        32 => Ok(Op::GetLen), 33 => Ok(Op::Swap),
        40 => Ok(Op::Call(read_u32(data, pos)? as usize)),
        41 => Ok(Op::CallMethod(read_u32(data, pos)? as usize)),
        50 => Ok(Op::Return), 51 => Ok(Op::Pop),
        60 => Ok(Op::Array(read_u32(data, pos)? as usize)),
        61 => Ok(Op::Map(read_u32(data, pos)? as usize)),
        70 => Ok(Op::Closure(read_u32(data, pos)? as usize)),
        80 => { let a = read_u32(data, pos)? as usize; let c = read_u32(data, pos)? as usize; Ok(Op::LoadModule(a, c)) }
        90 => Ok(Op::Dup),
        255 => Ok(Op::Halt),
        _ => Err(format!("unknown opcode: {}", tag)),
    }
}
fn read_chunk(data: &[u8], pos: &mut usize) -> Result<Chunk, String> {
    let mut chunk = Chunk::new();

    // Code
    let code_len = read_u32(data, pos)? as usize;
    for _ in 0..code_len { chunk.code.push(read_op(data, pos)?); }

    // Consts
    let const_count = read_u32(data, pos)? as usize;
    for _ in 0..const_count { chunk.consts.push(read_value(data, pos)?); }

    // Names
    let name_count = read_u32(data, pos)? as usize;
    for _ in 0..name_count { chunk.names.push(read_string(data, pos)?); }

    // Params
    let param_count = read_u32(data, pos)? as usize;
    for _ in 0..param_count { chunk.params.push(read_string(data, pos)?); }

    // Name
    let has_name = read_u8(data, pos)?;
    if has_name != 0 { chunk.name = Some(read_string(data, pos)?); }

    Ok(chunk)
}

/// Deserialize .mzb binary to chunks.
pub fn deserialize(data: &[u8], password: Option<&str>) -> Result<Vec<Chunk>, String> {
    let mut pos = 0;

    // Check if encrypted (first 4 bytes should be MAGIC if not encrypted)
    let raw_data = if data.len() >= 4 && &data[0..4] != MAGIC {
        // Encrypted
        let pw = password.unwrap_or("mozhi");
        decrypt(data, pw)?
    } else {
        data.to_vec()
    };

    let data = raw_data.as_slice();
    pos = 0;

    // Header
    let mut magic = [0u8; 4];
    magic.copy_from_slice(&data[pos..pos+4]); pos += 4;
    if &magic != MAGIC { return Err("invalid magic bytes".into()); }

    let version = read_u16(data, &mut pos)?;
    if version > VERSION { return Err(format!("unsupported version: {}", version)); }

    let flags = read_u16(data, &mut pos)?;
    let chunk_count = read_u32(data, &mut pos)? as usize;

    let mut chunks = Vec::with_capacity(chunk_count);
    for _ in 0..chunk_count {
        chunks.push(read_chunk(data, &mut pos)?);
    }

    Ok(chunks)
}

// ── Simple XOR encryption (lightweight, no external deps) ──
// For production use, replace with AES-256-GCM via ring crate.

fn derive_key(password: &str) -> Vec<u8> {
    // Simple key derivation: SHA-256-like using repeated XOR
    let mut key = vec![0u8; 32];
    let pw_bytes = password.as_bytes();
    for (i, &b) in pw_bytes.iter().enumerate() {
        key[i % 32] ^= b;
        // Mix
        let idx = (i + 1) % 32;
        key[idx] = key[idx].wrapping_add(b.wrapping_mul(37));
    }
    // Additional rounds
    for round in 0..=255u8 {
        for i in 0..32 {
            key[i] = key[i].wrapping_add(key[(i + 1) % 32].wrapping_mul(round.wrapping_add(1)));
        }
    }
    key
}

fn encrypt(data: &[u8], password: &str) -> Result<Vec<u8>, String> {
    let key = derive_key(password);
    let mut out = Vec::with_capacity(data.len() + 8);

    // Write encrypted header
    out.extend_from_slice(b"MZBE"); // "Mozhi Bytecode Encrypted"
    let len = data.len() as u32;
    out.extend_from_slice(&len.to_le_bytes());

    // XOR encrypt with key stream
    for (i, &byte) in data.iter().enumerate() {
        let key_byte = key[i % 32];
        let mix = key[(i + 7) % 32].wrapping_add(key[(i + 13) % 32]);
        out.push(byte ^ key_byte ^ mix);
    }

    Ok(out)
}

fn decrypt(data: &[u8], password: &str) -> Result<Vec<u8>, String> {
    if data.len() < 8 { return Err("data too short".into()); }
    if &data[0..4] != b"MZBE" { return Err("not encrypted".into()); }

    let len = u32::from_le_bytes([data[4], data[5], data[6], data[7]]) as usize;
    let key = derive_key(password);
    let mut out = Vec::with_capacity(len);

    for (i, &byte) in data[8..].iter().enumerate() {
        let key_byte = key[i % 32];
        let mix = key[(i + 7) % 32].wrapping_add(key[(i + 13) % 32]);
        out.push(byte ^ key_byte ^ mix);
    }

    if out.len() != len { return Err("decryption failed (wrong password?)".into()); }
    Ok(out)
}
