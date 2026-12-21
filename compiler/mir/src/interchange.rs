//! Versioned MIR interchange format (v1) — the stable Rust ↔ Mozhi boundary.
//!
//! The Mozhi-written native backend (`native/` in the repository root) never
//! links against Rust code. It receives verified MIR through this textual,
//! deterministic, human-inspectable format and re-validates everything it
//! imports before code generation (never trust malformed backend input).
//!
//! Format: JSON, top-level object
//! ```text
//! {
//!   "format": "mozhi-mir-interchange",
//!   "version": 1,
//!   "entry": <u32 index into functions>,
//!   "strings": ["...", ...],
//!   "functions": [
//!     {
//!       "name": "<non-empty utf8>",
//!       "params": <u32>,
//!       "slots": ["Number"|"Bool"|"String", ...],
//!       "blocks": [
//!         {
//!           "instructions": [ <inst>, ... ],
//!           "term": <term>
//!         }
//!       ]
//!     }
//!   ]
//! }
//! ```
//! Instructions (all `dst`/`src`/`lhs`/`rhs`/slot fields are u32 slot ids):
//! ```text
//!   {"op":"const","dst":d,"value":V}
//!       V = {"int": <number, |v| < 2^53>}
//!         | {"int_str": "<exact decimal i64, used when |v| >= 2^53>"}
//!         | {"float_bits": "<16 lowercase hex digits of the f64 bits>"}
//!         | {"bool": true|false}
//!         | {"string": <u32 index into strings>}
//!   {"op":"copy","dst":d,"src":s}
//!   {"op":"add"|"sub"|"mul"|"div"|"rem"|"eq"|"ne"|"lt"|"le"|"gt"|"ge",
//!    "dst":d,"lhs":a,"rhs":b}
//!   {"op":"truthy"|"not"|"neg","dst":d,"src":s}
//!   {"op":"call","dst":d,"function":f,"args":[s, ...]}
//!   {"op":"print","src":s}
//! Terms:
//!   {"op":"return","slot":s}
//!   {"op":"jump","block":b}
//!   {"op":"branch","cond":c,"yes":b1,"no":b2}
//! ```
//! Determinism: field order is fixed by the writer, numbers are plain
//! integers, float constants always travel as hex bit strings, and no map
//! ordering is relied upon by either side. Decoding always re-runs
//! `Module::verify()`; error codes use the unified `MIR002` family.

use crate::{Block, Bin, Constant, Function, Inst, Module, RefKind, Scalar, Term, Type};
use std::fmt::Write as _;

pub const FORMAT_NAME: &str = "mozhi-mir-interchange";
/// Version 1: scalar-only grammar, frozen. Scalar modules write v1
/// byte-identically so old readers keep accepting old documents.
pub const FORMAT_VERSION: u32 = 1;
/// Version 2: adds `Owned:<scalar>` slot types and the `move`, `drop`,
/// `alloc_owned` opcodes. Memory-bearing modules always write version 2.
pub const FORMAT_VERSION_MEMORY: u32 = 2;

/// |value| below which an i64 is exactly representable as an f64.
const INT_SAFE_LIMIT: i64 = 1i64 << 53;

fn scalar_name(s: Scalar) -> &'static str {
    match s {
        Scalar::Number => "Number",
        Scalar::Bool => "Bool",
        Scalar::String => "String",
    }
}

fn ty_name(t: Type) -> String {
    match t {
        Type::Number => "Number".into(),
        Type::Bool => "Bool".into(),
        Type::String => "String".into(),
        Type::Owned(inner) => format!("Owned:{}", scalar_name(inner)),
        Type::Ref(inner, kind) => format!("Ref:{}:{}", kind.name(), scalar_name(inner)),
    }
}

/// Interchange type names. The v1 grammar is frozen: only the three scalar
/// names. Version 2 adds the `Owned:<scalar>` family and the
/// `Ref:<Shared|Mut>:<scalar>` loan handles; anything else (including
/// nested `Owned:Owned:..`) is rejected as unknown.
fn ty_of_name(s: &str, version: u32) -> Option<Type> {
    match s {
        "Number" => Some(Type::Number),
        "Bool" => Some(Type::Bool),
        "String" => Some(Type::String),
        "Owned:Number" if version >= FORMAT_VERSION_MEMORY => {
            Some(Type::Owned(Scalar::Number))
        }
        "Owned:Bool" if version >= FORMAT_VERSION_MEMORY => Some(Type::Owned(Scalar::Bool)),
        "Owned:String" if version >= FORMAT_VERSION_MEMORY => {
            Some(Type::Owned(Scalar::String))
        }
        "Ref:Shared:Number" if version >= FORMAT_VERSION_MEMORY => {
            Some(Type::Ref(Scalar::Number, RefKind::Shared))
        }
        "Ref:Shared:Bool" if version >= FORMAT_VERSION_MEMORY => {
            Some(Type::Ref(Scalar::Bool, RefKind::Shared))
        }
        "Ref:Shared:String" if version >= FORMAT_VERSION_MEMORY => {
            Some(Type::Ref(Scalar::String, RefKind::Shared))
        }
        "Ref:Mut:Number" if version >= FORMAT_VERSION_MEMORY => {
            Some(Type::Ref(Scalar::Number, RefKind::Mutable))
        }
        "Ref:Mut:Bool" if version >= FORMAT_VERSION_MEMORY => {
            Some(Type::Ref(Scalar::Bool, RefKind::Mutable))
        }
        "Ref:Mut:String" if version >= FORMAT_VERSION_MEMORY => {
            Some(Type::Ref(Scalar::String, RefKind::Mutable))
        }
        _ => None,
    }
}

fn bin_name(b: Bin) -> &'static str {
    match b {
        Bin::Add => "add",
        Bin::Sub => "sub",
        Bin::Mul => "mul",
        Bin::Div => "div",
        Bin::Rem => "rem",
        Bin::Eq => "eq",
        Bin::Ne => "ne",
        Bin::Lt => "lt",
        Bin::Le => "le",
        Bin::Gt => "gt",
        Bin::Ge => "ge",
    }
}

fn bin_of_name(s: &str) -> Option<Bin> {
    match s {
        "add" => Some(Bin::Add),
        "sub" => Some(Bin::Sub),
        "mul" => Some(Bin::Mul),
        "div" => Some(Bin::Div),
        "rem" => Some(Bin::Rem),
        "eq" => Some(Bin::Eq),
        "ne" => Some(Bin::Ne),
        "lt" => Some(Bin::Lt),
        "le" => Some(Bin::Le),
        "gt" => Some(Bin::Gt),
        "ge" => Some(Bin::Ge),
        _ => None,
    }
}

fn escape_json(s: &str, out: &mut String) {
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {
                let _ = write!(out, "\\u{:04x}", c as u32);
            }
            c => out.push(c),
        }
    }
}

/// Serialize a verified-or-unverified module. The writer never mutates or
/// validates; call `Module::verify()` beforehand when required (the CLI does).
pub fn to_interchange(m: &Module) -> String {
    let version = if m.is_memory_bearing() {
        FORMAT_VERSION_MEMORY
    } else {
        FORMAT_VERSION
    };
    let mut s = String::with_capacity(4096);
    s.push_str("{\"format\":\"");
    s.push_str(FORMAT_NAME);
    s.push_str("\",\"version\":");
    let _ = write!(s, "{version}");
    let _ = write!(s, ",\"entry\":{}", m.entry);
    s.push_str(",\"strings\":[");
    for (i, st) in m.strings.iter().enumerate() {
        if i > 0 {
            s.push(',');
        }
        s.push('"');
        escape_json(st, &mut s);
        s.push('"');
    }
    s.push_str("],\"functions\":[");
    for (fi, f) in m.functions.iter().enumerate() {
        if fi > 0 {
            s.push(',');
        }
        s.push_str("{\"name\":\"");
        escape_json(&f.name, &mut s);
        let _ = write!(s, "\",\"params\":{}", f.params);
        s.push_str(",\"slots\":[");
        for (si, t) in f.slots.iter().enumerate() {
            if si > 0 {
                s.push(',');
            }
            s.push('"');
            s.push_str(&ty_name(*t));
            s.push('"');
        }
        s.push_str("],\"blocks\":[");
        for (bi, b) in f.blocks.iter().enumerate() {
            if bi > 0 {
                s.push(',');
            }
            s.push_str("{\"instructions\":[");
            for (ii, i) in b.instructions.iter().enumerate() {
                if ii > 0 {
                    s.push(',');
                }
                write_inst(i, m, &mut s);
            }
            s.push_str("],\"term\":");
            write_term(&b.term, &mut s);
            s.push('}');
        }
        s.push_str("]}");
    }
    s.push_str("]}");
    s
}

fn write_inst(i: &Inst, m: &Module, s: &mut String) {
    match i {
        Inst::Const(d, c) => {
            let _ = write!(s, "{{\"op\":\"const\",\"dst\":{},\"value\":", d);
            match c {
                Constant::Int(v) => {
                    if v.unsigned_abs() < INT_SAFE_LIMIT.unsigned_abs() {
                        let _ = write!(s, "{{\"int\":{}}}", v);
                    } else {
                        let _ = write!(s, "{{\"int_str\":\"{}\"}}", v);
                    }
                }
                Constant::Float(bits) => {
                    let _ = write!(s, "{{\"float_bits\":\"{:016x}\"}}", bits);
                }
                Constant::Bool(b) => {
                    let _ = write!(s, "{{\"bool\":{}}}", b);
                }
                Constant::String(idx) => {
                    let _ = write!(s, "{{\"string\":{}}}", idx);
                }
            }
            s.push('}');
        }
        Inst::Copy(d, src) => {
            let _ = write!(s, "{{\"op\":\"copy\",\"dst\":{},\"src\":{}}}", d, src);
        }
        Inst::Binary(d, op, a, b) => {
            let _ = write!(
                s,
                "{{\"op\":\"{}\",\"dst\":{},\"lhs\":{},\"rhs\":{}}}",
                bin_name(*op),
                d,
                a,
                b
            );
        }
        Inst::Truthy(d, src) => {
            let _ = write!(s, "{{\"op\":\"truthy\",\"dst\":{},\"src\":{}}}", d, src);
        }
        Inst::Not(d, src) => {
            let _ = write!(s, "{{\"op\":\"not\",\"dst\":{},\"src\":{}}}", d, src);
        }
        Inst::Neg(d, src) => {
            let _ = write!(s, "{{\"op\":\"neg\",\"dst\":{},\"src\":{}}}", d, src);
        }
        Inst::Call { dst, function, args } => {
            let _ = write!(
                s,
                "{{\"op\":\"call\",\"dst\":{},\"function\":{},\"args\":[",
                dst, function
            );
            for (ai, a) in args.iter().enumerate() {
                if ai > 0 {
                    s.push(',');
                }
                let _ = write!(s, "{}", a);
            }
            s.push_str("]}");
        }
        Inst::Print(src) => {
            let _ = write!(s, "{{\"op\":\"print\",\"src\":{}}}", src);
        }
        Inst::Move(d, src) => {
            let _ = write!(s, "{{\"op\":\"move\",\"dst\":{},\"src\":{}}}", d, src);
        }
        Inst::Drop(slot) => {
            let _ = write!(s, "{{\"op\":\"drop\",\"slot\":{}}}", slot);
        }
        Inst::AllocOwned(d, inner) => {
            let _ = write!(
                s,
                "{{\"op\":\"alloc_owned\",\"dst\":{},\"type\":\"{}\"}}",
                d,
                scalar_name(*inner)
            );
        }
        Inst::BorrowShared(d, src, r) => {
            let _ = write!(
                s,
                "{{\"op\":\"borrow_shared\",\"dst\":{},\"src\":{},\"region\":{}}}",
                d, src, r
            );
        }
        Inst::BorrowMut(d, src, r) => {
            let _ = write!(
                s,
                "{{\"op\":\"borrow_mut\",\"dst\":{},\"src\":{},\"region\":{}}}",
                d, src, r
            );
        }
        Inst::ReadRef(d, b) => {
            let _ = write!(s, "{{\"op\":\"read_ref\",\"dst\":{},\"ref\":{}}}", d, b);
        }
        Inst::EndBorrow(b) => {
            let _ = write!(s, "{{\"op\":\"end_borrow\",\"ref\":{}}}", b);
        }
    }
    let _ = m; // strings are referenced by index; no cross-check needed here
}

fn write_term(t: &Term, s: &mut String) {
    match t {
        Term::Return(slot) => {
            let _ = write!(s, "{{\"op\":\"return\",\"slot\":{}}}", slot);
        }
        Term::Jump(b) => {
            let _ = write!(s, "{{\"op\":\"jump\",\"block\":{}}}", b);
        }
        Term::Branch { cond, yes, no } => {
            let _ = write!(
                s,
                "{{\"op\":\"branch\",\"cond\":{},\"yes\":{},\"no\":{}}}",
                cond, yes, no
            );
        }
    }
}

// ------------------------------ decoder ------------------------------------

struct Json<'a> {
    b: &'a [u8],
    p: usize,
}

impl<'a> Json<'a> {
    fn err<T>(what: &str) -> Result<T, String> {
        Err(format!("MIR002: interchange: {what}"))
    }
    fn err_at<T>(&self, what: &str) -> Result<T, String> {
        Err(format!(
            "MIR002: interchange at byte {}: {what}",
            self.p
        ))
    }
    fn new(b: &'a [u8]) -> Self {
        Self { b, p: 0 }
    }
    fn ws(&mut self) {
        while self.p < self.b.len() && matches!(self.b[self.p], b' ' | b'\t' | b'\n' | b'\r') {
            self.p += 1;
        }
    }
    fn peek(&mut self) -> Option<u8> {
        self.ws();
        self.b.get(self.p).copied()
    }
    fn eat(&mut self, c: u8) -> Result<(), String> {
        if self.peek() == Some(c) {
            self.p += 1;
            Ok(())
        } else {
            self.err_at(&format!("expected '{}'", c as char))
        }
    }
    fn lit(&mut self, s: &str) -> Result<(), String> {
        self.ws();
        if self.b[self.p..].starts_with(s.as_bytes()) {
            self.p += s.len();
            Ok(())
        } else {
            Self::err(&format!("expected '{s}'"))
        }
    }
    fn u32(&mut self) -> Result<u32, String> {
        self.ws();
        let start = self.p;
        while self.p < self.b.len() && self.b[self.p].is_ascii_digit() {
            self.p += 1;
        }
        if start == self.p {
            return Self::err("expected number");
        }
        std::str::from_utf8(&self.b[start..self.p])
            .ok()
            .and_then(|s| s.parse::<u32>().ok())
            .ok_or_else(|| "MIR002: interchange: number out of range".to_string())
    }
    fn string(&mut self) -> Result<String, String> {
        self.eat(b'"')?;
        let mut out = String::new();
        loop {
            if self.p >= self.b.len() {
                return Self::err("unterminated string");
            }
            match self.b[self.p] {
                b'"' => {
                    self.p += 1;
                    return Ok(out);
                }
                b'\\' => {
                    self.p += 1;
                    if self.p >= self.b.len() {
                        return Self::err("bad escape");
                    }
                    match self.b[self.p] {
                        b'"' => out.push('"'),
                        b'\\' => out.push('\\'),
                        b'/' => out.push('/'),
                        b'n' => out.push('\n'),
                        b'r' => out.push('\r'),
                        b't' => out.push('\t'),
                        b'b' => out.push('\u{8}'),
                        b'f' => out.push('\u{c}'),
                        b'u' => {
                            if self.p + 4 >= self.b.len() {
                                return Self::err("bad \\u escape");
                            }
                            let hex = std::str::from_utf8(&self.b[self.p + 1..self.p + 5])
                                .map_err(|_| "MIR002: interchange: bad \\u".to_string())?;
                            let cp = u32::from_str_radix(hex, 16)
                                .map_err(|_| "MIR002: interchange: bad \\u".to_string())?;
                            self.p += 4;
                            // Encode the code point as UTF-8 (surrogate halves are rejected).
                            if (0xD800..0xE000).contains(&cp) {
                                return Self::err("surrogate halves not supported");
                            }
                            match char::from_u32(cp) {
                                Some(c) => out.push(c),
                                None => return Self::err("invalid code point"),
                            }
                        }
                        _ => return Self::err("unknown escape"),
                    }
                    self.p += 1;
                }
                _ => {
                    // Copy one UTF-8 code point verbatim.
                    let rest = &self.b[self.p..];
                    let len = utf8_len(rest.first().copied().unwrap_or(0));
                    if len == 0 || self.p + len > self.b.len() {
                        return Self::err("invalid utf-8 in string");
                    }
                    match std::str::from_utf8(&rest[..len]) {
                        Ok(s) => out.push_str(s),
                        Err(_) => return Self::err("invalid utf-8 in string"),
                    }
                    self.p += len;
                }
            }
        }
    }
    fn field(&mut self, name: &str) -> Result<(), String> {
        let k = self.string()?; // consumes both quotes
        self.eat(b':')?;
        if k != name {
            return Self::err(&format!("expected field '{name}', got '{k}' (field order is fixed by the format)"));
        }
        Ok(())
    }
}

fn utf8_len(first: u8) -> usize {
    match first {
        0x00..=0x7F => 1,
        0xC0..=0xDF => 2,
        0xE0..=0xEF => 3,
        0xF0..=0xF7 => 4,
        _ => 0,
    }
}

/// Parse and re-verify an interchange document.
pub fn from_interchange(text: &str) -> Result<Module, String> {
    let mut j = Json::new(text.as_bytes());
    j.eat(b'{')?;
    j.field("format")?;
    let format = j.string()?;
    if format != FORMAT_NAME {
        return Json::err(&format!("unknown format '{format}'"));
    }
    j.eat(b',')?;
    j.field("version")?;
    let version = j.u32()?;
    if version != FORMAT_VERSION && version != FORMAT_VERSION_MEMORY {
        return Json::err(&format!(
            "unsupported interchange version {} (this decoder speaks {} and {})",
            version, FORMAT_VERSION, FORMAT_VERSION_MEMORY
        ));
    }
    j.eat(b',')?;
    j.field("entry")?;
    let entry = j.u32()?;
    j.eat(b',')?;
    j.field("strings")?;
    let strings = parse_strings(&mut j)?;
    j.eat(b',')?;
    j.field("functions")?;
    let functions = parse_functions(&mut j, version)?;
    j.eat(b'}')?;
    j.ws();
    if j.p != text.len() {
        return Json::err("trailing data after document");
    }
    let m = Module {
        entry,
        strings,
        functions,
    };
    // Never trust backend input: the verifier is the import gate.
    m.verify()?;
    Ok(m)
}

fn parse_strings(j: &mut Json) -> Result<Vec<String>, String> {
    j.eat(b'[')?;
    let mut out = Vec::new();
    if j.peek() == Some(b']') {
        j.p += 1;
        return Ok(out);
    }
    loop {
        out.push(j.string()?);
        match j.peek() {
            Some(b',') => j.p += 1,
            Some(b']') => {
                j.p += 1;
                return Ok(out);
            }
            _ => return Json::err("expected ',' or ']' in strings"),
        }
    }
}

fn parse_functions(j: &mut Json, version: u32) -> Result<Vec<Function>, String> {
    j.eat(b'[')?;
    let mut out = Vec::new();
    if j.peek() == Some(b']') {
        j.p += 1;
        return Ok(out);
    }
    loop {
        j.eat(b'{')?;
        j.field("name")?;
        let name = j.string()?;
        j.eat(b',')?;
        j.field("params")?;
        let params = j.u32()?;
        j.eat(b',')?;
        j.field("slots")?;
        let slots = parse_slots(j, version)?;
        j.eat(b',')?;
        j.field("blocks")?;
        let blocks = parse_blocks(j, version)?;
        j.eat(b'}')?;
        out.push(Function {
            name,
            params,
            slots,
            blocks,
        });
        match j.peek() {
            Some(b',') => j.p += 1,
            Some(b']') => {
                j.p += 1;
                return Ok(out);
            }
            _ => return Json::err("expected ',' or ']' in functions"),
        }
    }
}

fn parse_slots(j: &mut Json, version: u32) -> Result<Vec<Type>, String> {
    j.eat(b'[')?;
    let mut out = Vec::new();
    if j.peek() == Some(b']') {
        j.p += 1;
        return Ok(out);
    }
    loop {
        let t = j.string()?;
        let ty = ty_of_name(&t, version)
            .ok_or_else(|| format!("MIR002: interchange: unknown type '{t}'"))?;
        out.push(ty);
        match j.peek() {
            Some(b',') => j.p += 1,
            Some(b']') => {
                j.p += 1;
                return Ok(out);
            }
            _ => return Json::err("expected ',' or ']' in slots"),
        }
    }
}

fn parse_blocks(j: &mut Json, version: u32) -> Result<Vec<Block>, String> {
    j.eat(b'[')?;
    let mut out = Vec::new();
    if j.peek() == Some(b']') {
        j.p += 1;
        return Ok(out);
    }
    loop {
        j.eat(b'{')?;
        j.field("instructions")?;
        let instructions = parse_insts(j, version)?;
        j.eat(b',')?;
        j.field("term")?;
        let term = parse_term(j)?;
        j.eat(b'}')?;
        out.push(Block {
            instructions,
            term,
        });
        match j.peek() {
            Some(b',') => j.p += 1,
            Some(b']') => {
                j.p += 1;
                return Ok(out);
            }
            _ => return Json::err("expected ',' or ']' in blocks"),
        }
    }
}

fn parse_insts(j: &mut Json, version: u32) -> Result<Vec<Inst>, String> {
    j.eat(b'[')?;
    let mut out = Vec::new();
    if j.peek() == Some(b']') {
        j.p += 1;
        return Ok(out);
    }
    loop {
        out.push(parse_inst(j, version)?);
        match j.peek() {
            Some(b',') => j.p += 1,
            Some(b']') => {
                j.p += 1;
                return Ok(out);
            }
            _ => return Json::err("expected ',' or ']' in instructions"),
        }
    }
}

fn parse_u32_field(j: &mut Json, name: &str) -> Result<u32, String> {
    let k = j.string()?; // consumes both quotes
    j.eat(b':')?;
    if k != name {
        return Json::err(&format!("expected field '{name}', got '{k}'"));
    }
    j.u32()
}

fn parse_inst(j: &mut Json, version: u32) -> Result<Inst, String> {
    j.eat(b'{')?;
    j.field("op")?;
    let op = j.string()?;
    let inst = match op.as_str() {
        "const" => {
            j.eat(b',')?;
            let dst = parse_u32_field(j, "dst")?;
            j.eat(b',')?;
            j.field("value")?;
            Inst::Const(dst, parse_constant(j)?)
        }
        "copy" => {
            j.eat(b',')?;
            let dst = parse_u32_field(j, "dst")?;
            j.eat(b',')?;
            let src = parse_u32_field(j, "src")?;
            Inst::Copy(dst, src)
        }
        "truthy" | "not" | "neg" => {
            j.eat(b',')?;
            let dst = parse_u32_field(j, "dst")?;
            j.eat(b',')?;
            let src = parse_u32_field(j, "src")?;
            match op.as_str() {
                "truthy" => Inst::Truthy(dst, src),
                "not" => Inst::Not(dst, src),
                _ => Inst::Neg(dst, src),
            }
        }
        "print" => {
            j.eat(b',')?;
            let src = parse_u32_field(j, "src")?;
            Inst::Print(src)
        }
        "call" => {
            j.eat(b',')?;
            let dst = parse_u32_field(j, "dst")?;
            j.eat(b',')?;
            let function = parse_u32_field(j, "function")?;
            j.eat(b',')?;
            j.field("args")?;
            j.eat(b'[')?;
            let mut args = Vec::new();
            if j.peek() == Some(b']') {
                j.p += 1;
            } else {
                loop {
                    args.push(j.u32()?);
                    match j.peek() {
                        Some(b',') => j.p += 1,
                        Some(b']') => {
                            j.p += 1;
                            break;
                        }
                        _ => return Json::err("expected ',' or ']' in args"),
                    }
                }
            }
            Inst::Call { dst, function, args }
        }
        // MZ-Safe memory opcodes: v2 grammar only. A v1 document containing
        // them falls through to the unknown-op rejection below.
        "move" if version >= FORMAT_VERSION_MEMORY => {
            j.eat(b',')?;
            let dst = parse_u32_field(j, "dst")?;
            j.eat(b',')?;
            let src = parse_u32_field(j, "src")?;
            Inst::Move(dst, src)
        }
        "drop" if version >= FORMAT_VERSION_MEMORY => {
            j.eat(b',')?;
            let slot = parse_u32_field(j, "slot")?;
            Inst::Drop(slot)
        }
        "alloc_owned" if version >= FORMAT_VERSION_MEMORY => {
            j.eat(b',')?;
            let dst = parse_u32_field(j, "dst")?;
            j.eat(b',')?;
            j.field("type")?;
            let inner = j.string()?;
            let scalar = match inner.as_str() {
                "Number" => Scalar::Number,
                "Bool" => Scalar::Bool,
                "String" => Scalar::String,
                _ => return Json::err(&format!("unknown alloc_owned inner type '{inner}'")),
            };
            Inst::AllocOwned(dst, scalar)
        }
        // MZ-Safe Phase 2 loan opcodes: v2 grammar only, strict field order.
        "borrow_shared" if version >= FORMAT_VERSION_MEMORY => {
            j.eat(b',')?;
            let dst = parse_u32_field(j, "dst")?;
            j.eat(b',')?;
            let src = parse_u32_field(j, "src")?;
            j.eat(b',')?;
            let region = parse_u32_field(j, "region")?;
            Inst::BorrowShared(dst, src, region)
        }
        "borrow_mut" if version >= FORMAT_VERSION_MEMORY => {
            j.eat(b',')?;
            let dst = parse_u32_field(j, "dst")?;
            j.eat(b',')?;
            let src = parse_u32_field(j, "src")?;
            j.eat(b',')?;
            let region = parse_u32_field(j, "region")?;
            Inst::BorrowMut(dst, src, region)
        }
        "read_ref" if version >= FORMAT_VERSION_MEMORY => {
            j.eat(b',')?;
            let dst = parse_u32_field(j, "dst")?;
            j.eat(b',')?;
            j.field("ref")?;
            let r = parse_u32_field(j, "ref")?;
            Inst::ReadRef(dst, r)
        }
        "end_borrow" if version >= FORMAT_VERSION_MEMORY => {
            j.eat(b',')?;
            j.field("ref")?;
            let r = parse_u32_field(j, "ref")?;
            Inst::EndBorrow(r)
        }
        _ if bin_of_name(&op).is_some() => {
            j.eat(b',')?;
            let dst = parse_u32_field(j, "dst")?;
            j.eat(b',')?;
            let lhs = parse_u32_field(j, "lhs")?;
            j.eat(b',')?;
            let rhs = parse_u32_field(j, "rhs")?;
            Inst::Binary(dst, bin_of_name(&op).unwrap(), lhs, rhs)
        }
        _ => return Json::err(&format!("unknown op '{op}'")),
    };
    j.eat(b'}')?;
    Ok(inst)
}

fn parse_constant(j: &mut Json) -> Result<Constant, String> {
    j.eat(b'{')?;
    // The single key inside a constant object is its tag, e.g. {"int":42}.
    let tag = j.string()?;
    j.eat(b':')?;
    let c = match tag.as_str() {
        "int" => {
            let v = parse_i53(j)?;
            Constant::Int(v)
        }
        "int_str" => {
            let s = j.string()?;
            let v: i64 = s
                .parse()
                .map_err(|_| "MIR002: interchange: bad int_str".to_string())?;
            Constant::Int(v)
        }
        "float_bits" => {
            let s = j.string()?;
            if s.len() != 16 || !s.chars().all(|c| c.is_ascii_hexdigit()) {
                return Json::err("float_bits must be 16 hex digits");
            }
            let bits = u64::from_str_radix(&s, 16)
                .map_err(|_| "MIR002: interchange: bad float_bits".to_string())?;
            Constant::Float(bits)
        }
        "bool" => {
            let b = if j.peek() == Some(b't') {
                j.lit("true")?;
                true
            } else {
                j.lit("false")?;
                false
            };
            Constant::Bool(b)
        }
        "string" => {
            Constant::String(j.u32()?)
        }
        _ => return Json::err(&format!("unknown constant tag '{tag}'")),
    };
    j.eat(b'}')?;
    Ok(c)
}

/// JSON number restricted to the f64-exact integer range.
fn parse_i53(j: &mut Json) -> Result<i64, String> {
    j.ws();
    let start = j.p;
    if j.peek() == Some(b'-') {
        j.p += 1;
    }
    while j.p < j.b.len() && j.b[j.p].is_ascii_digit() {
        j.p += 1;
    }
    if start == j.p {
        return Json::err("expected integer");
    }
    let s = std::str::from_utf8(&j.b[start..j.p]).map_err(|_| "MIR002: bad number".to_string())?;
    let v: i64 = s.parse().map_err(|_| "MIR002: interchange: integer out of range")?;
    if v.unsigned_abs() >= INT_SAFE_LIMIT.unsigned_abs() {
        return Json::err("integer beyond 2^53 must use int_str");
    }
    Ok(v)
}

fn parse_term(j: &mut Json) -> Result<Term, String> {
    j.eat(b'{')?;
    j.field("op")?;
    let op = j.string()?;
    let t = match op.as_str() {
        "return" => {
            j.eat(b',')?;
            let slot = parse_u32_field(j, "slot")?;
            Term::Return(slot)
        }
        "jump" => {
            j.eat(b',')?;
            let block = parse_u32_field(j, "block")?;
            Term::Jump(block)
        }
        "branch" => {
            j.eat(b',')?;
            let cond = parse_u32_field(j, "cond")?;
            j.eat(b',')?;
            let yes = parse_u32_field(j, "yes")?;
            j.eat(b',')?;
            let no = parse_u32_field(j, "no")?;
            Term::Branch { cond, yes, no }
        }
        _ => return Json::err(&format!("unknown term op '{op}'")),
    };
    j.eat(b'}')?;
    Ok(t)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{Block, Function, Scalar};

    fn sample() -> Module {
        Module {
            entry: 0,
            strings: vec!["héllo 🌍".into(), "plain".into()],
            functions: vec![
                Function {
                    name: "main".into(),
                    params: 0,
                    slots: vec![Type::Number, Type::Bool, Type::String, Type::Number],
                    blocks: vec![
                        Block {
                            instructions: vec![
                                Inst::Const(0, Constant::Int(i64::MIN)),
                                Inst::Const(3, Constant::Float(0x4020000000000000)),
                                Inst::Const(2, Constant::String(0)),
                                Inst::Print(2),
                            ],
                            term: Term::Jump(1),
                        },
                        Block {
                            instructions: vec![
                                Inst::Binary(1, Bin::Le, 0, 3),
                                Inst::Not(1, 1),
                            ],
                            term: Term::Branch {
                                cond: 1,
                                yes: 2,
                                no: 2,
                            },
                        },
                        Block {
                            instructions: vec![Inst::Const(0, Constant::Int(42))],
                            term: Term::Return(0),
                        },
                    ],
                },
                Function {
                    name: "add".into(),
                    params: 2,
                    slots: vec![Type::Number, Type::Number, Type::Number],
                    blocks: vec![Block {
                        instructions: vec![Inst::Binary(2, Bin::Add, 0, 1)],
                        term: Term::Return(2),
                    }],
                },
            ],
        }
    }

    #[test]
    fn roundtrip_preserves_everything() {
        let m = sample();
        let text = to_interchange(&m);
        let back = from_interchange(&text).expect("roundtrip must verify");
        assert_eq!(m.entry, back.entry);
        assert_eq!(m.strings, back.strings);
        assert_eq!(m.functions.len(), back.functions.len());
        assert_eq!(m.functions[0].name, back.functions[0].name);
        assert_eq!(m.functions[0].slots, back.functions[0].slots);
        assert_eq!(m.functions[0].blocks, back.functions[0].blocks);
        assert_eq!(m.functions[1].blocks, back.functions[1].blocks);
        // i64::MIN takes the int_str path and must survive exactly.
        if let Inst::Const(_, Constant::Int(v)) = back.functions[0].blocks[0].instructions[0] {
            assert_eq!(v, i64::MIN);
        } else {
            panic!("first instruction lost");
        }
        // Float bits are exact.
        if let Inst::Const(_, Constant::Float(bits)) = back.functions[0].blocks[0].instructions[1] {
            assert_eq!(bits, 0x4020000000000000);
        } else {
            panic!("float constant lost");
        }
    }

    #[test]
    fn deterministic_output() {
        let m = sample();
        assert_eq!(to_interchange(&m), to_interchange(&m));
    }

    #[test]
    fn rejects_truncated() {
        let m = sample();
        let text = to_interchange(&m);
        assert!(from_interchange(&text[..text.len() - 2]).is_err());
    }

    #[test]
    fn rejects_unknown_op() {
        let text = r#"{"format":"mozhi-mir-interchange","version":1,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Number"],"blocks":[{"instructions":[{"op":"selfdestruct","dst":0}],"term":{"op":"return","slot":0}}]}]}"#;
        let e = from_interchange(text).unwrap_err();
        assert!(e.contains("unknown op"), "{e}");
    }

    #[test]
    fn rejects_wrong_version() {
        let text = r#"{"format":"mozhi-mir-interchange","version":99,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Number"],"blocks":[{"instructions":[],"term":{"op":"return","slot":0}}]}]}"#;
        let e = from_interchange(text).unwrap_err();
        assert!(e.contains("unsupported interchange version"), "{e}");
    }

    #[test]
    fn rejects_bad_slot_type() {
        let text = r#"{"format":"mozhi-mir-interchange","version":1,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Float"],"blocks":[{"instructions":[],"term":{"op":"return","slot":0}}]}]}"#;
        let e = from_interchange(text).unwrap_err();
        assert!(e.contains("unknown type"), "{e}");
    }

    #[test]
    fn rejects_verification_failing_input() {
        // Well-formed JSON whose MIR violates initialization rules.
        let text = r#"{"format":"mozhi-mir-interchange","version":1,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Number","Number"],"blocks":[{"instructions":[{"op":"copy","dst":1,"src":0}],"term":{"op":"return","slot":0}}]}]}"#;
        let e = from_interchange(text).unwrap_err();
        assert!(e.contains("read before initialization"), "{e}");
    }

    #[test]
    fn rejects_field_order_tampering() {
        let text = r#"{"version":1,"format":"mozhi-mir-interchange","entry":0,"strings":[],"functions":[]}"#;
        let e = from_interchange(text).unwrap_err();
        assert!(e.contains("expected field 'format'"), "{e}");
    }

    #[test]
    fn unicode_strings_survive() {
        let mut m = sample();
        m.strings.push("தமிழ் → ✅".into());
        m.functions[0].blocks[0].instructions.push(Inst::Const(
            2,
            Constant::String((m.strings.len() - 1) as u32),
        ));
        let back = from_interchange(&to_interchange(&m)).unwrap();
        assert_eq!(back.strings.last().unwrap(), "தமிழ் → ✅");
    }

    /// slots: 0/1 Owned:Number, 2 Number.
    fn memory_sample() -> Module {
        Module {
            entry: 0,
            strings: vec![],
            functions: vec![Function {
                name: "main".into(),
                params: 0,
                slots: vec![
                    Type::Owned(Scalar::Number),
                    Type::Owned(Scalar::Number),
                    Type::Number,
                ],
                blocks: vec![Block {
                    instructions: vec![
                        Inst::AllocOwned(0, Scalar::Number),
                        Inst::Move(1, 0),
                        Inst::Drop(1),
                        Inst::Const(2, Constant::Int(7)),
                    ],
                    term: Term::Return(2),
                }],
            }],
        }
    }

    #[test]
    fn scalar_modules_still_write_version_1() {
        let text = to_interchange(&sample());
        assert!(
            text.starts_with("{\"format\":\"mozhi-mir-interchange\",\"version\":1,"),
            "scalar writer must stay on v1 byte-identically"
        );
    }

    #[test]
    fn memory_modules_write_version_2_and_roundtrip() {
        let m = memory_sample();
        let text = to_interchange(&m);
        assert!(
            text.starts_with("{\"format\":\"mozhi-mir-interchange\",\"version\":2,"),
            "memory writer must use v2: {text}"
        );
        let back = from_interchange(&text).expect("v2 roundtrip must verify");
        assert_eq!(m.functions[0].slots, back.functions[0].slots);
        assert_eq!(m.functions[0].blocks, back.functions[0].blocks);
        assert_eq!(to_interchange(&back), text);
        assert_eq!(to_interchange(&m), to_interchange(&m));
    }

    #[test]
    fn v1_grammar_rejects_memory_ops_and_types() {
        let owned_slot_doc = r#"{"format":"mozhi-mir-interchange","version":1,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Owned:Number","Number"],"blocks":[{"instructions":[{"op":"alloc_owned","dst":0,"type":"Number"}],"term":{"op":"return","slot":1}}]}]}"#;
        let e = from_interchange(owned_slot_doc).unwrap_err();
        assert!(e.contains("unknown type"), "v1 must reject Owned slots: {e}");
        let move_doc = r#"{"format":"mozhi-mir-interchange","version":1,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Number"],"blocks":[{"instructions":[{"op":"move","dst":0,"src":0}],"term":{"op":"return","slot":0}}]}]}"#;
        let e = from_interchange(move_doc).unwrap_err();
        assert!(e.contains("unknown op"), "v1 must reject move: {e}");
    }

    #[test]
    fn v2_accepts_memory_grammar_but_still_verifies() {
        // Grammar-valid v2 whose MIR violates ownership rules: the decoder
        // must re-run the complete verifier and reject (never trust input).
        let bad = r#"{"format":"mozhi-mir-interchange","version":2,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Owned:Number","Owned:Number","Number"],"blocks":[{"instructions":[{"op":"alloc_owned","dst":0,"type":"Number"},{"op":"move","dst":1,"src":0},{"op":"move","dst":1,"src":0},{"op":"const","dst":2,"value":{"int":1}}],"term":{"op":"return","slot":2}}]}]}"#;
        let e = from_interchange(bad).unwrap_err();
        assert!(e.contains("MZS001"), "decode must re-verify: {e}");
    }

    #[test]
    fn v2_rejects_unknown_inner_type_and_nested_owned() {
        let bad_inner = r#"{"format":"mozhi-mir-interchange","version":2,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Owned:Vector"],"blocks":[{"instructions":[{"op":"alloc_owned","dst":0,"type":"Vector"}],"term":{"op":"return","slot":0}}]}]}"#;
        let e = from_interchange(bad_inner).unwrap_err();
        assert!(
            e.contains("unknown type") || e.contains("unknown alloc_owned inner type"),
            "{e}"
        );
        let nested = r#"{"format":"mozhi-mir-interchange","version":2,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Owned:Owned:Number"],"blocks":[{"instructions":[],"term":{"op":"return","slot":0}}]}]}"#;
        assert!(from_interchange(nested).unwrap_err().contains("unknown type"));
    }

    #[test]
    fn v3_is_rejected_by_version_check() {
        let text = r#"{"format":"mozhi-mir-interchange","version":3,"entry":0,"strings":[],"functions":[{"name":"main","params":0,"slots":["Number"],"blocks":[{"instructions":[],"term":{"op":"return","slot":0}}]}]}"#;
        let e = from_interchange(text).unwrap_err();
        assert!(e.contains("unsupported interchange version"), "{e}");
    }
}
