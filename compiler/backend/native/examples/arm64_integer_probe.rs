//! Test-only fixture exporter for independent AArch64 instruction emulation.
//! No runtime feature/ABI switch. Build this example in before/after trees to
//! compare code layout; execution on actual ARM64 is still required separately.
use mozhi_backend_native::{emit, Imports, Target};
use mozhi_mir::{Bin, Block, Function, Inst, Term, Type};
use std::{fs, path::PathBuf};
fn main() {
    let out = PathBuf::from(std::env::args_os().nth(1).expect("fresh output directory"));
    fs::create_dir(&out).expect("refuse to overwrite fixtures");
    let imports = Imports {
        binary: std::array::from_fn(|i| 0x200000 + i * 0x100),
        truthy: 0x201000,
        not: 0x201100,
        neg: 0x201200,
        print: 0x201300,
        call: 0x201400,
        tick: 0x201500,
    };
    for op in [
        Bin::Add,
        Bin::Sub,
        Bin::Mul,
        Bin::Div,
        Bin::Rem,
        Bin::Eq,
        Bin::Ne,
        Bin::Lt,
        Bin::Le,
        Bin::Gt,
        Bin::Ge,
    ] {
        let comparison = (op as usize) >= Bin::Eq as usize;
        for (name, a, b, dst) in if comparison {
            vec![("distinct", 0, 1, 3), ("same_input", 0, 0, 3)]
        } else {
            vec![
                ("distinct", 0, 1, 2),
                ("left", 0, 1, 0),
                ("right", 0, 1, 1),
                ("all", 0, 0, 0),
            ]
        } {
            let mut instructions = vec![Inst::Binary(dst, op, a, b)];
            if comparison {
                instructions.push(Inst::Print(dst));
            }
            let f = Function {
                name: "probe".into(),
                params: 2,
                slots: vec![Type::Number, Type::Number, Type::Number, Type::Bool],
                blocks: vec![Block {
                    instructions,
                    term: Term::Return(if comparison { 0 } else { dst }),
                }],
            };
            fs::write(
                out.join(format!("{op:?}-{name}.bin")),
                emit(&f, &imports, Target::LinuxArm64).unwrap(),
            )
            .unwrap();
        }
    }
}
