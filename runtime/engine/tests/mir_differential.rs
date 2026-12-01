//! Test-only independent integer oracle. This is NOT an execution fallback.
//! Generate valid mutable-slot MIR directly, bypassing the source frontend, then
//! compare serialized/O0/O1 native execution with the bounded reference result.
use mozhi_engine::{Engine, Limits, Value};
use mozhi_mir::{Bin, Block, Constant, Function, Inst, Module, Term, Type};

struct Rng(u64);
impl Rng {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0
    }
}

#[test]
fn seeded_mutable_slot_mir_matches_independent_integer_oracle() {
    for seed in 1..=128u64 {
        let mut rng = Rng(seed);
        let initial = (rng.next() % 1999) as i64 - 999;
        let rounds = 1 + (rng.next() % 16) as i64;
        let mut value = initial;
        let mut body = vec![];
        // Slots: value=0, counter=1, bound=2, divisor=3, constant=4,
        // one=5, predicate=6. Deliberate destination/source aliases.
        let mut operations = vec![];
        for _ in 0..24 {
            let c = (rng.next() % 19 + 1) as i64;
            let op = match rng.next() % 5 {
                0 => Bin::Add,
                1 => Bin::Sub,
                2 => Bin::Mul,
                3 => Bin::Div,
                _ => Bin::Rem,
            };
            body.extend([
                Inst::Const(4, Constant::Int(c)),
                Inst::Binary(0, op, 0, 4),
                Inst::Binary(0, Bin::Rem, 0, 3),
            ]);
            operations.push((op, c));
        }
        for _ in 0..rounds {
            for &(op, c) in &operations {
                // Independent checked domain: |value|<1009 before each
                // operation, c<=19, so no i64 overflow or zero division.
                value = match op {
                    Bin::Add => value + c,
                    Bin::Sub => value - c,
                    Bin::Mul => value * c,
                    Bin::Div => value / c,
                    Bin::Rem => value % c,
                    _ => unreachable!(),
                } % 1009;
            }
        }
        body.push(Inst::Binary(1, Bin::Add, 1, 5));
        let mut slots = vec![Type::Number; 6];
        slots.push(Type::Bool);
        let module = Module {
            entry: 0,
            strings: vec![],
            functions: vec![Function {
                name: format!("seed_{seed}"),
                params: 0,
                slots,
                blocks: vec![
                    Block {
                        instructions: vec![
                            Inst::Const(0, Constant::Int(initial)),
                            Inst::Const(1, Constant::Int(0)),
                            Inst::Const(2, Constant::Int(rounds)),
                            Inst::Const(3, Constant::Int(1009)),
                            Inst::Const(5, Constant::Int(1)),
                        ],
                        term: Term::Jump(1),
                    },
                    Block {
                        instructions: vec![Inst::Binary(6, Bin::Lt, 1, 2)],
                        term: Term::Branch {
                            cond: 6,
                            yes: 2,
                            no: 3,
                        },
                    },
                    Block {
                        instructions: body,
                        term: Term::Jump(1),
                    },
                    Block {
                        instructions: vec![Inst::Print(0)],
                        term: Term::Return(0),
                    },
                ],
            }],
        };
        module.verify().unwrap();
        let bytes = mozhi_mzx::encode(&module).unwrap();
        let mut optimized = mozhi_mzx::decode(&bytes).unwrap();
        mozhi_optimizer::local_constants_and_cfg(&mut optimized).unwrap();
        for (name, m) in [("O0", module), ("O1", optimized)] {
            let engine = Engine::new(m).unwrap();
            for run in 0..2 {
                let result = engine.run(Limits::default()).unwrap();
                assert_eq!(
                    result.value,
                    Value::int(value),
                    "seed={seed} {name} run={run}"
                );
                assert_eq!(
                    result.output,
                    format!("{value}\n").as_bytes(),
                    "seed={seed} {name}"
                );
            }
            assert_eq!(engine.stats()[0].compilations, 1, "seed={seed} {name}");
        }
    }
}

#[test]
fn native_arithmetic_aliases_overflow_and_float_guards_match_checked_helpers() {
    // The independent small-integer oracle above tests semantics. This test
    // specifically tests machine-code selection/guards against the prior helper
    // path, including slow-path operands that must not have been overwritten.
    let values = [
        Constant::Int(i64::MIN),
        Constant::Int(i64::MAX),
        Constant::Int(-3037000500),
        Constant::Int(-2),
        Constant::Int(-1),
        Constant::Int(0),
        Constant::Int(1),
        Constant::Int(2),
        Constant::Int(3037000499),
        Constant::Int(3037000500),
        Constant::Int(9007199254740993),
        Constant::Float((-0.0f64).to_bits()),
        Constant::Float(1.5f64.to_bits()),
        Constant::Float((-1.5f64).to_bits()),
        Constant::Float(f64::INFINITY.to_bits()),
        Constant::Float(f64::NEG_INFINITY.to_bits()),
        Constant::Float(f64::NAN.to_bits()),
    ];
    let value = |c: &Constant| match c {
        Constant::Int(n) => Value::int(*n),
        Constant::Float(n) => Value::float(f64::from_bits(*n)),
        _ => unreachable!(),
    };
    for a in &values {
        for b in &values {
            for op in [Bin::Add, Bin::Sub, Bin::Mul, Bin::Div, Bin::Rem] {
                for (dst, rhs) in [(0, 1), (1, 1), (2, 1), (0, 0)] {
                    let expected =
                        mozhi_engine::arithmetic(op, value(a), value(if rhs == 0 { a } else { b }));
                    let module = Module {
                        entry: 0,
                        strings: vec![],
                        functions: vec![Function {
                            name: "aliases".into(),
                            params: 0,
                            slots: vec![Type::Number; 3],
                            blocks: vec![Block {
                                instructions: vec![
                                    Inst::Const(0, a.clone()),
                                    Inst::Const(1, b.clone()),
                                    Inst::Binary(dst, op, 0, rhs),
                                ],
                                term: Term::Return(dst),
                            }],
                        }],
                    };
                    let engine = Engine::new(module).unwrap();
                    let result = engine.run(Limits::default()).map(|r| r.value);
                    assert_eq!(result, expected, "a={a:?} b={b:?} op={op:?} dst={dst}");
                }
            }
        }
    }
}

#[test]
fn native_signed_comparisons_boundaries_and_mixed_numbers_match_helpers() {
    let values = [
        Value::int(i64::MIN),
        Value::int(i64::MAX),
        Value::int(-2),
        Value::int(-1),
        Value::int(0),
        Value::int(1),
        Value::int(2),
        Value::int(9007199254740993),
        Value::float(9007199254740992.0),
        Value::float(-0.0),
        Value::float(-1.5),
        Value::float(1.5),
        Value::float(f64::INFINITY),
        Value::float(f64::NEG_INFINITY),
        Value::float(f64::NAN),
    ];
    for a in values {
        for b in values {
            let constant = |v: Value| {
                if v.tag == 0 {
                    Constant::Int(v.bits as i64)
                } else {
                    Constant::Float(v.bits)
                }
            };
            let mut instructions = vec![Inst::Const(0, constant(a)), Inst::Const(1, constant(b))];
            let mut expected = String::new();
            for op in [Bin::Eq, Bin::Ne, Bin::Lt, Bin::Le, Bin::Gt, Bin::Ge] {
                for rhs in [0, 1] {
                    let value =
                        mozhi_engine::arithmetic(op, a, if rhs == 0 { a } else { b }).unwrap();
                    expected.push_str(if value.bits == 0 { "false\n" } else { "true\n" });
                    instructions.extend([Inst::Binary(2, op, 0, rhs), Inst::Print(2)]);
                }
            }
            let module = Module {
                entry: 0,
                strings: vec![],
                functions: vec![Function {
                    name: "comparisons".into(),
                    params: 0,
                    slots: vec![Type::Number, Type::Number, Type::Bool],
                    blocks: vec![Block {
                        instructions,
                        term: Term::Return(0),
                    }],
                }],
            };
            let engine = Engine::new(module).unwrap();
            for _ in 0..2 {
                // reuse published code as well as first execution
                let r = engine.run(Limits::default()).unwrap();
                assert_eq!(r.output, expected.as_bytes(), "a={a:?}, b={b:?}");
                assert_eq!(r.blocks, 1);
            }
            assert!(engine
                .run(Limits {
                    fuel: 0,
                    ..Limits::default()
                })
                .is_err());
            assert!(engine
                .run(Limits {
                    allow_output: false,
                    ..Limits::default()
                })
                .is_err());
        }
    }
}

#[test]
fn boolean_truthiness_aliases_and_numeric_string_fallbacks_are_exact() {
    for constant in [
        Constant::Bool(false), Constant::Bool(true),
        Constant::Int(0), Constant::Int(-1),
        Constant::Float((-0.0f64).to_bits()),
        Constant::Float(f64::NAN.to_bits()),
        Constant::String(0), Constant::String(1),
    ] {
        let expected = match constant {
            Constant::Bool(v) => v,
            Constant::Int(v) => v != 0,
            Constant::Float(bits) => f64::from_bits(bits) != 0.0,
            Constant::String(v) => v != 0,
        };
        for alias in [false, true] {
            if alias && constant.ty() != Type::Bool { continue; }
            let dst = if alias { 0 } else { 1 };
            let module = Module {
                entry: 0, strings: vec!["".into(), "தமிழ்".into()],
                functions: vec![Function {
                    name: "truthiness".into(), params: 0,
                    slots: vec![constant.ty(), Type::Bool, Type::Number],
                    blocks: vec![Block {
                        instructions: vec![Inst::Const(0, constant.clone()),
                            Inst::Truthy(dst, 0), Inst::Print(dst),
                            Inst::Not(1, dst), Inst::Print(1),
                            Inst::Const(2, Constant::Int(42))],
                        term: Term::Return(2),
                    }],
                }],
            };
            let bytes = mozhi_mzx::encode(&module).unwrap();
            let mut optimized = mozhi_mzx::decode(&bytes).unwrap();
            mozhi_optimizer::local_constants_and_cfg(&mut optimized).unwrap();
            for m in [module, optimized] {
                let engine = Engine::new(m).unwrap();
                for _ in 0..2 {
                    let result = engine.run(Limits::default()).unwrap();
                    assert_eq!(result.output, format!("{expected}\n{}\n", !expected).as_bytes());
                    assert_eq!(result.value, Value::int(42));
                    assert_eq!(result.blocks, 1);
                }
                assert!(engine.run(Limits { fuel: 0, ..Limits::default() }).is_err());
                assert!(engine.run(Limits { allow_output: false, ..Limits::default() }).is_err());
            }
        }
    }
}
