//! First deterministic pass, not an -O3 optimizer. Always verifies before/after.
use mozhi_mir::*;
use std::time::Instant;
#[derive(Debug)]
pub struct Report {
    pub name: &'static str,
    pub blocks_before: usize,
    pub blocks_after: usize,
    pub instructions_before: usize,
    pub instructions_after: usize,
    pub elapsed_ns: u128,
}
fn counts(m: &Module) -> (usize, usize) {
    (
        m.functions.iter().map(|f| f.blocks.len()).sum(),
        m.functions
            .iter()
            .flat_map(|f| &f.blocks)
            .map(|b| b.instructions.len())
            .sum(),
    )
}
/// Local constant copies/truthiness, constant branches and unreachable CFG pruning.
/// Does not fold arithmetic or remove potentially failing operations. No facts
/// propagate across block boundaries, avoiding unsound loop/alias assumptions.
pub fn local_constants_and_cfg(m: &mut Module) -> Result<Report, String> {
    m.verify()?;
    let before = counts(m);
    let start = Instant::now();
    for f in &mut m.functions {
        for b in &mut f.blocks {
            let mut facts: Vec<Option<Constant>> = vec![None; f.slots.len()];
            for i in &mut b.instructions {
                let value = match i {
                    Inst::Const(_, c) => Some(c.clone()),
                    Inst::Copy(_, s) => facts[*s as usize].clone(),
                    Inst::Truthy(_, s) => facts[*s as usize].as_ref().map(|c| {
                        Constant::Bool(match c {
                            Constant::Int(n) => *n != 0,
                            Constant::Float(n) => f64::from_bits(*n) != 0.0,
                            Constant::Bool(n) => *n,
                            Constant::String(s) => !m.strings[*s as usize].is_empty(),
                        })
                    }),
                    Inst::Not(_, s) => match facts[*s as usize] {
                        Some(Constant::Bool(n)) => Some(Constant::Bool(!n)),
                        _ => None,
                    },
                    _ => None,
                };
                if let Some(dst) = i.dst() {
                    facts[dst as usize] = value.clone();
                    if let Some(c) = value {
                        *i = Inst::Const(dst, c);
                    }
                }
            }
            if let Term::Branch { cond, yes, no } = b.term {
                if let Some(Constant::Bool(value)) = facts[cond as usize] {
                    b.term = Term::Jump(if value { yes } else { no });
                }
            }
        }
        let mut live = vec![false; f.blocks.len()];
        let mut queue = vec![0];
        while let Some(n) = queue.pop() {
            if live[n] {
                continue;
            }
            live[n] = true;
            queue.extend(f.blocks[n].term.edges().into_iter().map(|b| b as usize));
        }
        let mut ids = vec![0; live.len()];
        let mut count = 0;
        for (i, yes) in live.iter().enumerate() {
            if *yes {
                ids[i] = count;
                count += 1;
            }
        }
        f.blocks = f
            .blocks
            .drain(..)
            .enumerate()
            .filter_map(|(i, mut b)| {
                if !live[i] {
                    return None;
                }
                b.term = match b.term {
                    Term::Jump(n) => Term::Jump(ids[n as usize]),
                    Term::Branch { cond, yes, no } => Term::Branch {
                        cond,
                        yes: ids[yes as usize],
                        no: ids[no as usize],
                    },
                    x => x,
                };
                Some(b)
            })
            .collect();
    }
    m.verify()?;
    let after = counts(m);
    Ok(Report {
        name: "local-constants-and-cfg",
        blocks_before: before.0,
        blocks_after: after.0,
        instructions_before: before.1,
        instructions_after: after.1,
        elapsed_ns: start.elapsed().as_nanos(),
    })
}
#[cfg(test)]
mod tests {
    use super::*;
    fn sample() -> Module {
        Module {
            entry: 0,
            strings: vec![],
            functions: vec![Function {
                name: "entry".into(),
                params: 0,
                slots: vec![Type::Number, Type::Bool],
                blocks: vec![
                    Block {
                        instructions: vec![
                            Inst::Const(0, Constant::Int(1)),
                            Inst::Const(1, Constant::Bool(true)),
                        ],
                        term: Term::Branch {
                            cond: 1,
                            yes: 1,
                            no: 2,
                        },
                    },
                    Block {
                        instructions: vec![],
                        term: Term::Return(0),
                    },
                    Block {
                        instructions: vec![Inst::Binary(0, Bin::Div, 0, 0)],
                        term: Term::Return(0),
                    },
                ],
            }],
        }
    }
    #[test]
    fn deterministic_and_removes_only_unreachable_blocks() {
        let mut a = sample();
        let mut b = a.clone();
        let r = local_constants_and_cfg(&mut a).unwrap();
        local_constants_and_cfg(&mut b).unwrap();
        assert_eq!(a, b);
        assert_eq!(r.blocks_before, 3);
        assert_eq!(r.blocks_after, 2);
    }
    #[test]
    fn never_removes_potentially_failing_arithmetic() {
        let mut a = sample();
        a.functions[0].blocks[0]
            .instructions
            .push(Inst::Binary(0, Bin::Div, 0, 0));
        local_constants_and_cfg(&mut a).unwrap();
        assert!(a.functions[0].blocks[0]
            .instructions
            .iter()
            .any(|i| matches!(i, Inst::Binary(_, Bin::Div, ..))));
    }
    #[test]
    fn rejects_invalid_input_before_modifying_it() {
        let mut a = sample();
        a.functions[0].blocks[0].instructions.clear();
        let before = a.clone();
        assert!(local_constants_and_cfg(&mut a).is_err());
        assert_eq!(a, before);
    }
    #[test]
    fn memory_modules_pass_through_without_folding() {
        // MZ-Safe Phase 1: the optimizer must not touch memory operations and
        // must leave them verifiable. Move is never folded like Copy (an Owned
        // slot can never hold a constant), so a straight pass-through is both
        // sound and sufficient until Phase 6 lowering exists.
        let mut m = Module {
            entry: 0,
            strings: vec![],
            functions: vec![Function {
                name: "entry".into(),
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
                        Inst::Const(2, Constant::Int(1)),
                    ],
                    term: Term::Return(2),
                }],
            }],
        };
        local_constants_and_cfg(&mut m).unwrap();
        assert!(m.functions[0].blocks[0]
            .instructions
            .iter()
            .any(|i| matches!(i, Inst::Move(..))));
        assert_eq!(m.functions[0].blocks[0].instructions.len(), 4);
        assert!(m.verify().is_ok());
        assert!(m.is_memory_bearing());
    }
}
