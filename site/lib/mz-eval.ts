/*
 * mz-eval.ts — an in-browser evaluator for the documented Mozhi
 * interpreter-language subset (full-language profile, 3.11.x semantics).
 *
 * This is NOT the Mozhi runtime. It is a faithful, client-side
 * re-implementation of the documented language subset the site teaches:
 * let/const, fn (with default arguments), if/else if/else, while,
 * C-style and for-in loops, break/continue/return, echo/print (multiple
 * values print space-separated), arrays, maps, strings with methods,
 * the native `math` module, the builtin function table, int64-exact
 * integer arithmetic, truncating integer division, `%g`-style float
 * display and Mozhi's diagnostic shape (error[CODE] with a location).
 *
 * Semantics were verified against the real interpreter
 * (interpreter/build/mozhi 3.11.0): see scripts/mz-eval-parity.test.mjs.
 *
 * What deliberately does NOT run here:
 *   - `import python "..." as ...` and other foreign frontends (MZFR001:
 *     the python frontend converts files with the real CLI on your computer)
 *   - file, socket, http, shell and server builtins (no host access)
 *   - `input()` (no stdin in a browser)
 * Any such construct fails with an honest diagnostic instead of pretending.
 */

/* ---------------------------------------------------------------- values */

export type MzVal =
  | { t: "int"; v: bigint }
  | { t: "float"; v: number }
  | { t: "str"; v: string }
  | { t: "bool"; v: boolean }
  | { t: "null" }
  | { t: "array"; v: MzVal[] }
  | { t: "map"; v: Map<string, MzVal> }
  | {
      t: "fn";
      name: string;
      params: string[];
      defaults: (ASt | null)[];
      body: StBlock;
      env: Env;
    }
  | {
      t: "native";
      name: string;
      arity: [number, number];
      fn: (args: MzVal[]) => MzVal;
    }
  | { t: "module"; name: string; members: Map<string, MzVal> };

export class MzError extends Error {
  code: string;
  title: string;
  reason: string;
  line: number;
  col: number;
  hint?: string;
  constructor(
    code: string,
    title: string,
    reason: string,
    line: number,
    col: number,
  ) {
    super(`${code}: ${reason}`);
    this.code = code;
    this.title = title;
    this.reason = reason;
    this.line = line;
    this.col = col;
  }
  withHint(hint: string): this {
    this.hint = hint;
    return this;
  }
}

/* ---------------------------------------------------------------- lexer */

type Tok = {
  kind: "num" | "str" | "ident" | "kw" | "op" | "nl" | "eof";
  v: string;
  n?: bigint | number;
  line: number;
  col: number;
};

const KEYWORDS = new Set([
  "let",
  "const",
  "fn",
  "if",
  "else",
  "while",
  "for",
  "in",
  "break",
  "continue",
  "return",
  "import",
  "as",
  "true",
  "false",
  "null",
  "and",
  "or",
  "not",
]);

function isDigit(c: string) {
  return c >= "0" && c <= "9";
}
function isIdentStart(c: string) {
  return /[A-Za-z_\u0080-\uffff]/.test(c);
}
function isIdentPart(c: string) {
  return /[A-Za-z0-9_\u0080-\uffff]/.test(c);
}

function lex(src: string): Tok[] {
  const toks: Tok[] = [];
  let i = 0;
  let line = 1;
  let col = 1;
  const push = (t: {
    kind: Tok["kind"];
    v: string;
    n?: bigint | number;
    line?: number;
    col?: number;
  }) => {
    toks.push({ ...t, line: t.line ?? line, col: t.col ?? col });
  };
  const advance = (n = 1) => {
    for (let k = 0; k < n; k++) {
      if (src[i] === "\n") {
        line++;
        col = 1;
      } else {
        col++;
      }
      i++;
    }
  };
  while (i < src.length) {
    const c = src[i];
    if (c === "\n") {
      push({ kind: "nl", v: "\n" });
      advance();
      continue;
    }
    if (c === " " || c === "\t" || c === "\r") {
      advance();
      continue;
    }
    if (c === "#" || (c === "/" && src[i + 1] === "/")) {
      while (i < src.length && src[i] !== "\n") advance();
      continue;
    }
    if (c === "/" && src[i + 1] === "*") {
      advance(2);
      while (i < src.length && !(src[i] === "*" && src[i + 1] === "/"))
        advance();
      advance(2);
      continue;
    }
    if (c === '"') {
      const sl = line;
      const sc = col;
      advance();
      let out = "";
      let closed = false;
      while (i < src.length) {
        const ch = src[i];
        if (ch === '"') {
          advance();
          closed = true;
          break;
        }
        if (ch === "\\") {
          advance();
          const e = src[i];
          if (e === "n") out += "\n";
          else if (e === "t") out += "\t";
          else if (e === "r") out += "\r";
          else if (e === '"') out += '"';
          else if (e === "\\") out += "\\";
          else if (e === "0") out += "\0";
          else {
            throw new MzError(
              "LEX001",
              "illegal character in source",
              `unsupported string escape '\\${e}'`,
              sl,
              sc,
            );
          }
          advance();
          continue;
        }
        out += ch;
        advance();
      }
      if (!closed) {
        throw new MzError(
          "LEX001",
          "illegal character in source",
          "unterminated string literal",
          sl,
          sc,
        );
      }
      push({ kind: "str", v: out });
      continue;
    }
    if (isDigit(c)) {
      const sl = line;
      const sc = col;
      let num = "";
      while (i < src.length && isDigit(src[i])) {
        num += src[i];
        advance();
      }
      let isFloat = false;
      if (src[i] === "." && isDigit(src[i + 1])) {
        isFloat = true;
        num += ".";
        advance();
        while (i < src.length && isDigit(src[i])) {
          num += src[i];
          advance();
        }
      }
      if (isFloat) {
        push({ kind: "num", v: num, n: parseFloat(num), line: sl, col: sc });
      } else {
        push({ kind: "num", v: num, n: BigInt(num), line: sl, col: sc });
      }
      continue;
    }
    if (isIdentStart(c)) {
      const sl = line;
      const sc = col;
      let name = "";
      while (i < src.length && isIdentPart(src[i])) {
        name += src[i];
        advance();
      }
      push({
        kind: KEYWORDS.has(name) ? "kw" : "ident",
        v: name,
        line: sl,
        col: sc,
      });
      continue;
    }
    const two = src.slice(i, i + 2);
    if (two === "**") {
      push({ kind: "op", v: "**" });
      advance(2);
      continue;
    }
    if (["==", "!=", "<=", ">=", "+=", "-=", "*=", "/=", "%="].includes(two)) {
      push({ kind: "op", v: two });
      advance(2);
      continue;
    }
    if ("+-*/%<>=!(){}[],.;:".includes(c)) {
      push({ kind: "op", v: c });
      advance();
      continue;
    }
    throw new MzError(
      "LEX001",
      "illegal character in source",
      `the character '${c}' is not part of the Mozhi language`,
      line,
      col,
    );
  }
  toks.push({ kind: "eof", v: "", line, col });
  return toks;
}

/* ---------------------------------------------------------------- parser */

export type ASt =
  | { k: "int"; v: bigint; line: number; col: number }
  | { k: "float"; v: number; line: number; col: number }
  | { k: "str"; v: string; line: number; col: number }
  | { k: "bool"; v: boolean; line: number; col: number }
  | { k: "null"; line: number; col: number }
  | { k: "var"; name: string; line: number; col: number }
  | { k: "array"; items: ASt[]; line: number; col: number }
  | {
      k: "map";
      entries: { key: string; value: ASt }[];
      line: number;
      col: number;
    }
  | { k: "unary"; op: "-" | "not"; operand: ASt; line: number; col: number }
  | { k: "bin"; op: string; left: ASt; right: ASt; line: number; col: number }
  | { k: "call"; callee: ASt; args: ASt[]; line: number; col: number }
  | { k: "index"; obj: ASt; index: ASt; line: number; col: number }
  | { k: "member"; obj: ASt; name: string; line: number; col: number }
  | { k: "and"; left: ASt; right: ASt; line: number; col: number }
  | { k: "or"; left: ASt; right: ASt; line: number; col: number };

export type St =
  | { k: "let"; name: string; value: ASt; line: number; col: number }
  | {
      k: "assign";
      target: ASt;
      op: string;
      value: ASt;
      line: number;
      col: number;
    }
  | {
      k: "if";
      cond: ASt;
      then: StBlock;
      elseIfs: { cond: ASt; body: StBlock }[];
      elseBody: StBlock | null;
      line: number;
      col: number;
    }
  | { k: "while"; cond: ASt; body: StBlock; line: number; col: number }
  | {
      k: "forC";
      init: St | null;
      cond: ASt | null;
      post: St | null;
      body: StBlock;
      line: number;
      col: number;
    }
  | {
      k: "forIn";
      name: string;
      iter: ASt;
      body: StBlock;
      line: number;
      col: number;
    }
  | { k: "break"; line: number; col: number }
  | { k: "continue"; line: number; col: number }
  | { k: "return"; value: ASt | null; line: number; col: number }
  | {
      k: "fn";
      name: string;
      params: string[];
      defaults: (ASt | null)[];
      body: StBlock;
      line: number;
      col: number;
    }
  | { k: "import"; module: string; line: number; col: number }
  | {
      k: "importForeign";
      lang: string;
      path: string;
      alias: string;
      line: number;
      col: number;
    }
  | { k: "expr"; expr: ASt; line: number; col: number };

export type StBlock = St[];

const PREC: Record<string, number> = {
  or: 1,
  and: 2,
  "==": 3,
  "!=": 3,
  "<": 4,
  "<=": 4,
  ">": 4,
  ">=": 4,
  "+": 5,
  "-": 5,
  "*": 6,
  "/": 6,
  "%": 6,
  "**": 8,
};

class Parser {
  toks: Tok[];
  pos = 0;
  constructor(toks: Tok[]) {
    this.toks = toks;
  }
  peek(): Tok {
    return this.toks[this.pos];
  }
  at(kind: Tok["kind"], v?: string): boolean {
    const t = this.peek();
    return t.kind === kind && (v === undefined || t.v === v);
  }
  next(): Tok {
    return this.toks[this.pos++];
  }
  expectOp(v: string): Tok {
    if (!this.at("op", v)) {
      const t = this.peek();
      throw new MzError(
        "PARSE001",
        "unexpected token",
        `Expected '${v}'; found ${describe(t)}`,
        t.line,
        t.col,
      );
    }
    return this.next();
  }
  expectKw(v: string): Tok {
    if (!this.at("kw", v)) {
      const t = this.peek();
      throw new MzError(
        "PARSE001",
        "unexpected token",
        `Expected '${v}'; found ${describe(t)}`,
        t.line,
        t.col,
      );
    }
    return this.next();
  }
  skipNewlines() {
    while (this.at("nl")) this.next();
  }
  skipSep() {
    while (this.at("nl") || this.at("op", ";")) this.next();
  }

  parseProgram(): StBlock {
    const stmts: StBlock = [];
    this.skipSep();
    while (!this.at("eof")) {
      stmts.push(this.parseStatement());
      if (!this.at("eof") && !this.at("op", "}")) {
        if (!this.at("nl") && !this.at("op", ";")) {
          const t = this.peek();
          throw new MzError(
            "PARSE001",
            "unexpected token",
            `unexpected ${describe(t)} after statement`,
            t.line,
            t.col,
          );
        }
        this.skipSep();
      }
    }
    return stmts;
  }

  parseBlock(): StBlock {
    this.expectOp("{");
    const stmts: StBlock = [];
    this.skipSep();
    while (!this.at("op", "}")) {
      if (this.at("eof")) {
        const t = this.peek();
        throw new MzError(
          "PARSE002",
          "unbalanced delimiter",
          "Expected '}' to close block",
          t.line,
          t.col,
        );
      }
      stmts.push(this.parseStatement());
      if (!this.at("op", "}")) this.skipSep();
    }
    this.next();
    return stmts;
  }

  parseStatement(): St {
    const t = this.peek();
    if (t.kind === "kw") {
      switch (t.v) {
        case "let":
        case "const":
          return this.parseLet();
        case "if":
          return this.parseIf();
        case "while":
          return this.parseWhile();
        case "for":
          return this.parseFor();
        case "break": {
          this.next();
          return { k: "break", line: t.line, col: t.col };
        }
        case "continue": {
          this.next();
          return { k: "continue", line: t.line, col: t.col };
        }
        case "return": {
          this.next();
          if (
            this.at("nl") ||
            this.at("op", ";") ||
            this.at("op", "}") ||
            this.at("eof")
          ) {
            return { k: "return", value: null, line: t.line, col: t.col };
          }
          return {
            k: "return",
            value: this.parseExpr(),
            line: t.line,
            col: t.col,
          };
        }
        case "fn": {
          this.next();
          const name = this.expectIdent();
          return this.parseFnRest(name, t.line, t.col);
        }
        case "import":
          return this.parseImport();
        case "true":
        case "false":
        case "null":
        case "not":
          break;
        default:
          throw new MzError(
            "PARSE001",
            "unexpected token",
            `unexpected keyword '${t.v}' at statement start`,
            t.line,
            t.col,
          );
      }
    }
    // assignment or expression statement
    const expr = this.parseExpr();
    const opTok = this.peek();
    if (
      opTok.kind === "op" &&
      (opTok.v === "=" || (opTok.v.endsWith("=") && opTok.v.length === 2))
    ) {
      if (opTok.v === "=" || ["+=", "-=", "*=", "/=", "%="].includes(opTok.v)) {
        if (expr.k !== "var" && expr.k !== "index" && expr.k !== "member") {
          throw new MzError(
            "PARSE004",
            "expected an expression",
            "invalid assignment target",
            opTok.line,
            opTok.col,
          );
        }
        this.next();
        const value = this.parseExpr();
        return {
          k: "assign",
          target: expr,
          op: opTok.v,
          value,
          line: opTok.line,
          col: opTok.col,
        };
      }
    }
    return { k: "expr", expr, line: t.line, col: t.col };
  }

  parseLet(): St {
    const t = this.next(); // let/const
    const name = this.expectIdent();
    this.expectOp("=");
    const value = this.parseExpr();
    return { k: "let", name, value, line: t.line, col: t.col };
  }

  expectIdent(): string {
    const t = this.peek();
    if (t.kind !== "ident") {
      throw new MzError(
        "PARSE001",
        "unexpected token",
        `expected a name; found ${describe(t)}`,
        t.line,
        t.col,
      );
    }
    this.next();
    return t.v;
  }

  parseFnRest(name: string, line: number, col: number): St {
    this.expectOp("(");
    const params: string[] = [];
    const defaults: (ASt | null)[] = [];
    this.skipNewlines();
    while (!this.at("op", ")")) {
      const p = this.expectIdent();
      let def: ASt | null = null;
      if (this.at("op", "=")) {
        this.next();
        def = this.parseExpr();
      }
      params.push(p);
      defaults.push(def);
      if (this.at("op", ",")) {
        this.next();
        this.skipNewlines();
      } else {
        break;
      }
    }
    this.expectOp(")");
    const body = this.parseBlock();
    return { k: "fn", name, params, defaults, body, line, col };
  }

  parseIf(): St {
    const t = this.next(); // if
    const cond = this.parseExpr();
    const then = this.parseBlock();
    const elseIfs: { cond: ASt; body: StBlock }[] = [];
    let elseBody: StBlock | null = null;
    this.skipNewlines();
    while (this.at("kw", "else")) {
      this.next();
      if (this.at("kw", "if")) {
        this.next();
        const c = this.parseExpr();
        const b = this.parseBlock();
        elseIfs.push({ cond: c, body: b });
        this.skipNewlines();
        continue;
      }
      elseBody = this.parseBlock();
      break;
    }
    return { k: "if", cond, then, elseIfs, elseBody, line: t.line, col: t.col };
  }

  parseWhile(): St {
    const t = this.next();
    const paren = this.at("op", "(");
    if (paren) this.next();
    const cond = this.parseExpr();
    if (paren) this.expectOp(")");
    const body = this.parseBlock();
    return { k: "while", cond, body, line: t.line, col: t.col };
  }

  parseFor(): St {
    const t = this.next();
    // for-in: `for name in expr {`
    if (
      this.peek().kind === "ident" &&
      this.toks[this.pos + 1].kind === "kw" &&
      this.toks[this.pos + 1].v === "in"
    ) {
      const name = this.next().v;
      this.next(); // in
      const iter = this.parseExpr();
      const body = this.parseBlock();
      return { k: "forIn", name, iter, body, line: t.line, col: t.col };
    }
    // C-style: `for init; cond; post {`  (init/post may be empty)
    const init = this.at("op", ";") ? null : this.parseSimpleStatement();
    this.expectOp(";");
    this.skipNewlines();
    const cond = this.at("op", ";") ? null : this.parseExpr();
    this.expectOp(";");
    this.skipNewlines();
    const post = this.at("op", "{") ? null : this.parseSimpleStatement();
    const body = this.parseBlock();
    return { k: "forC", init, cond, post, body, line: t.line, col: t.col };
  }

  parseSimpleStatement(): St {
    // like parseStatement but restricted to assignment/expr (used in for-headers)
    const name = this.expectIdent();
    const t = this.peek();
    const aug = ["+=", "-=", "*=", "/=", "%="];
    if (t.kind === "op" && (t.v === "=" || aug.includes(t.v))) {
      this.next();
      const value = this.parseExpr();
      return {
        k: "assign",
        target: { k: "var", name, line: t.line, col: t.col },
        op: t.v,
        value,
        line: t.line,
        col: t.col,
      };
    }
    if (t.kind === "op" && t.v === "(") {
      // expression statement beginning with a call: rewind and parse fully
      this.pos--;
      const expr = this.parseExpr();
      return { k: "expr", expr, line: expr.line, col: expr.col };
    }
    throw new MzError(
      "PARSE001",
      "unexpected token",
      `expected '=' in for header; found ${describe(t)}`,
      t.line,
      t.col,
    );
  }

  parseImport(): St {
    const t = this.next(); // import
    const first = this.peek();
    if (first.kind !== "ident" && first.kind !== "kw") {
      throw new MzError(
        "PARSE001",
        "unexpected token",
        `expected a module or language name after 'import'; found ${describe(first)}`,
        first.line,
        first.col,
      );
    }
    this.next();
    // foreign form: import <lang> "<path>" as <alias>
    if (this.at("str")) {
      const path = this.next().v;
      this.expectKw("as");
      const alias = this.expectIdent();
      return {
        k: "importForeign",
        lang: first.v,
        path,
        alias,
        line: t.line,
        col: t.col,
      };
    }
    if (first.kind === "kw") {
      throw new MzError(
        "IMPORT003",
        "unknown import language",
        `unknown language '${first.v}' in import statement`,
        first.line,
        first.col,
      );
    }
    return { k: "import", module: first.v, line: t.line, col: t.col };
  }

  parseExpr(): ASt {
    return this.parseBinary(0);
  }

  parseBinary(minPrec: number): ASt {
    let left = this.parseUnary();
    for (;;) {
      const t = this.peek();
      if (t.kind === "kw" && (t.v === "and" || t.v === "or")) {
        const prec = PREC[t.v];
        if (prec <= minPrec) break;
        this.next();
        const right = this.parseBinary(prec);
        left =
          t.v === "and"
            ? { k: "and", left, right, line: t.line, col: t.col }
            : { k: "or", left, right, line: t.line, col: t.col };
        continue;
      }
      if (t.kind === "op" && PREC[t.v] !== undefined) {
        const prec = PREC[t.v];
        if (prec <= minPrec) break;
        this.next();
        const right = this.parseBinary(prec);
        left = { k: "bin", op: t.v, left, right, line: t.line, col: t.col };
        continue;
      }
      break;
    }
    return left;
  }

  parseUnary(): ASt {
    const t = this.peek();
    if (t.kind === "op" && t.v === "-") {
      this.next();
      // Power binds looser than unary minus on the left: -2 ** 2 === 4,
      // matching interpreter precedence (verified).
      const operand = this.parseBinary(PREC["**"]);
      return { k: "unary", op: "-", operand, line: t.line, col: t.col };
    }
    if (t.kind === "kw" && t.v === "not") {
      this.next();
      // `not` binds tighter than and/or but looser than comparisons
      // (verified: `not true and false` is false in the interpreter).
      const operand = this.parseBinary(PREC["and"]);
      return { k: "unary", op: "not", operand, line: t.line, col: t.col };
    }
    if (t.kind === "op" && t.v === "+") {
      this.next();
      return this.parseUnary();
    }
    return this.parsePostfix();
  }

  parsePostfix(): ASt {
    let expr = this.parsePrimary();
    for (;;) {
      const t = this.peek();
      if (t.kind === "op" && t.v === "(") {
        this.next();
        const args: ASt[] = [];
        this.skipNewlines();
        while (!this.at("op", ")")) {
          args.push(this.parseExpr());
          this.skipNewlines();
          if (this.at("op", ",")) {
            this.next();
            this.skipNewlines();
          } else {
            break;
          }
        }
        this.expectOp(")");
        expr = { k: "call", callee: expr, args, line: t.line, col: t.col };
        continue;
      }
      if (t.kind === "op" && t.v === "[") {
        this.next();
        const index = this.parseExpr();
        this.expectOp("]");
        expr = { k: "index", obj: expr, index, line: t.line, col: t.col };
        continue;
      }
      if (t.kind === "op" && t.v === ".") {
        this.next();
        const name = this.expectIdent();
        expr = { k: "member", obj: expr, name, line: t.line, col: t.col };
        continue;
      }
      break;
    }
    return expr;
  }

  parsePrimary(): ASt {
    const t = this.peek();
    if (t.kind === "num") {
      this.next();
      return typeof t.n === "bigint"
        ? { k: "int", v: t.n, line: t.line, col: t.col }
        : { k: "float", v: t.n as number, line: t.line, col: t.col };
    }
    if (t.kind === "str") {
      this.next();
      return { k: "str", v: t.v, line: t.line, col: t.col };
    }
    if (t.kind === "kw") {
      if (t.v === "true" || t.v === "false") {
        this.next();
        return { k: "bool", v: t.v === "true", line: t.line, col: t.col };
      }
      if (t.v === "null") {
        this.next();
        return { k: "null", line: t.line, col: t.col };
      }
    }
    if (t.kind === "ident") {
      this.next();
      return { k: "var", name: t.v, line: t.line, col: t.col };
    }
    if (t.kind === "op" && t.v === "(") {
      this.next();
      const e = this.parseExpr();
      this.expectOp(")");
      return e;
    }
    if (t.kind === "op" && t.v === "[") {
      this.next();
      const items: ASt[] = [];
      this.skipNewlines();
      while (!this.at("op", "]")) {
        items.push(this.parseExpr());
        this.skipNewlines();
        if (this.at("op", ",")) {
          this.next();
          this.skipNewlines();
        } else {
          break;
        }
      }
      this.expectOp("]");
      return { k: "array", items, line: t.line, col: t.col };
    }
    if (t.kind === "op" && t.v === "{") {
      this.next();
      const entries: { key: string; value: ASt }[] = [];
      this.skipNewlines();
      while (!this.at("op", "}")) {
        const kt = this.peek();
        let key: string;
        if (
          kt.kind === "ident" ||
          (kt.kind === "kw" && !["true", "false", "null"].includes(kt.v))
        ) {
          this.next();
          key = kt.v;
        } else if (kt.kind === "str") {
          this.next();
          key = kt.v;
        } else {
          throw new MzError(
            "PARSE001",
            "unexpected token",
            `expected a map key; found ${describe(kt)}`,
            kt.line,
            kt.col,
          );
        }
        this.expectOp(":");
        const value = this.parseExpr();
        entries.push({ key, value });
        this.skipNewlines();
        if (this.at("op", ",")) {
          this.next();
          this.skipNewlines();
        } else {
          break;
        }
      }
      this.expectOp("}");
      return { k: "map", entries, line: t.line, col: t.col };
    }
    throw new MzError(
      t.kind === "eof" || t.kind === "nl" ? "PARSE005" : "PARSE001",
      t.kind === "eof" || t.kind === "nl"
        ? "unexpected end of input"
        : "unexpected token",
      t.kind === "eof" || t.kind === "nl"
        ? "expected an expression, but the line ended"
        : `cannot start an expression with ${describe(t)}`,
      t.line,
      t.col,
    );
  }
}

function describe(t: Tok): string {
  switch (t.kind) {
    case "num":
      return `number '${t.v}'`;
    case "str":
      return "string literal";
    case "ident":
      return `identifier '${t.v}'`;
    case "kw":
      return `keyword '${t.v}'`;
    case "op":
      return `'${t.v}'`;
    case "nl":
      return "end of line";
    case "eof":
      return "end of file";
  }
}

/* ------------------------------------------------------------- runtime */

class Env {
  vars = new Map<string, MzVal>();
  parent: Env | null;
  constructor(parent: Env | null = null) {
    this.parent = parent;
  }
  get(name: string): MzVal | undefined {
    let e: Env | null = this;
    while (e) {
      const v = e.vars.get(name);
      if (v !== undefined) return v;
      e = e.parent;
    }
    return undefined;
  }
  has(name: string): boolean {
    return this.get(name) !== undefined;
  }
  setExisting(name: string, v: MzVal): boolean {
    let e: Env | null = this;
    while (e) {
      if (e.vars.has(name)) {
        e.vars.set(name, v);
        return true;
      }
      e = e.parent;
    }
    return false;
  }
  declare(name: string, v: MzVal) {
    this.vars.set(name, v);
  }
}

class ReturnSignal {
  value: MzVal;
  constructor(value: MzVal) {
    this.value = value;
  }
}
class BreakSignal {}
class ContinueSignal {}

const INT_MIN = -(2n ** 63n);
const INT_MAX = 2n ** 63n - 1n;

function makeMathModule(): MzVal {
  const members = new Map<string, MzVal>();
  const nat = (
    name: string,
    arity: [number, number],
    fn: (args: MzVal[]) => MzVal,
  ) => members.set(name, { t: "native", name: `math.${name}`, arity, fn });
  members.set("pi", { t: "float", v: Math.PI });
  members.set("e", { t: "float", v: Math.E });
  members.set("tau", { t: "float", v: Math.PI * 2 });
  nat("sqrt", [1, 1], (a) => {
    const x = Number(num1(a, "math.sqrt"));
    if (x < 0)
      throw new MzError(
        "RUNTIME009",
        "runtime error",
        "math.sqrt: domain error (x must be >= 0)",
        0,
        0,
      );
    return fval(Math.sqrt(x));
  });
  nat("pow", [2, 2], (a) =>
    fval(
      Math.pow(Number(num1(a, "math.pow", 0)), Number(num1(a, "math.pow", 1))),
    ),
  );
  nat("abs", [1, 1], (a) => {
    const x = a[0];
    if (x.t === "int") return ival(x.v < 0n ? -x.v : x.v);
    if (x.t === "float") return fval(Math.abs(x.v));
    throw new MzError(
      "RUNTIME001",
      "type mismatch",
      "math.abs: argument must be a number",
      0,
      0,
    );
  });
  nat("floor", [1, 1], (a) => {
    const x = Number(num1(a, "math.floor"));
    if (x < -2147483648 || x > 2147483647) {
      throw new MzError(
        "RUNTIME009",
        "runtime error",
        "math.floor: overflow",
        0,
        0,
      );
    }
    return ival(BigInt(Math.floor(x)));
  });
  nat("ceil", [1, 1], (a) => {
    const x = Number(num1(a, "math.ceil"));
    if (x < -2147483648 || x > 2147483647) {
      throw new MzError(
        "RUNTIME009",
        "runtime error",
        "math.ceil: overflow",
        0,
        0,
      );
    }
    return ival(BigInt(Math.ceil(x)));
  });
  nat("round", [1, 2], (a) => {
    const first = a[0];
    if (first.t === "int" && a.length === 1) return first;
    const x = Number(num1(a, "math.round", 0));
    if (a.length === 1) return ival(BigInt(halfAway(x)));
    const p = Math.trunc(Number(num1(a, "math.round", 1)));
    if (p < 0 || p > 15) {
      throw new MzError(
        "RUNTIME009",
        "runtime error",
        "math.round: precision must be 0..15",
        0,
        0,
      );
    }
    if (p === 0) return ival(BigInt(halfAway(x)));
    const m = Math.pow(10, p);
    return fval(Math.round(x * m) / m);
  });
  nat("log", [1, 1], (a) => fval(Math.log(Number(num1(a, "math.log")))));
  nat("log10", [1, 1], (a) => fval(Math.log10(Number(num1(a, "math.log10")))));
  for (const f of ["sin", "cos", "tan", "asin", "acos", "atan"] as const) {
    nat(f, [1, 1], (a) => fval(Math[f](Number(num1(a, `math.${f}`)))));
  }
  nat("atan2", [2, 2], (a) =>
    fval(
      Math.atan2(
        Number(num1(a, "math.atan2", 0)),
        Number(num1(a, "math.atan2", 1)),
      ),
    ),
  );
  nat("min", [1, 255], (a) => {
    const vals = flatNums(a, "math.min");
    return numLike(a, Math.min(...vals));
  });
  nat("max", [1, 255], (a) => {
    const vals = flatNums(a, "math.max");
    return numLike(a, Math.max(...vals));
  });
  nat("sum", [1, 1], (a) => {
    const arr = arr1(a, "math.sum");
    let acc = 0n;
    let fsum = 0;
    let sawFloat = false;
    for (const item of arr.v) {
      if (item.t === "int") acc += item.v;
      else if (item.t === "float") {
        sawFloat = true;
        fsum += item.v;
      } else {
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          "math.sum: values must be numbers",
          0,
          0,
        );
      }
    }
    return sawFloat ? fval(fsum + Number(acc)) : ival(acc);
  });
  nat("average", [1, 1], (a) => {
    const arr = arr1(a, "math.average");
    if (arr.v.length === 0) return fval(0);
    let total = 0;
    for (const item of arr.v) {
      if (item.t !== "int" && item.t !== "float") {
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          "math.average: values must be numbers",
          0,
          0,
        );
      }
      total += Number(item.t === "int" ? item.v : item.v);
    }
    return fval(total / arr.v.length);
  });
  nat("safe_div", [2, 2], (a) => {
    const b = Number(num1(a, "math.safe_div", 1));
    if (b === 0) return { t: "null" };
    return fval(Number(num1(a, "math.safe_div", 0)) / Number(b));
  });
  return { t: "module", name: "math", members };
}

function numLike(args: MzVal[], v: number): MzVal {
  const sawFloat = (function scan(a: MzVal[]): boolean {
    return a.some((x) => x.t === "float" || (x.t === "array" && scan(x.v)));
  })(args);
  return sawFloat ? fval(v) : ival(BigInt(Math.trunc(v)));
}

function flatNums(a: MzVal[], who: string): number[] {
  const out: number[] = [];
  for (const x of a) {
    if (x.t === "int" || x.t === "float") out.push(Number(x.v));
    else if (x.t === "array") {
      for (const y of x.v) {
        if (y.t !== "int" && y.t !== "float") {
          throw new MzError(
            "RUNTIME001",
            "type mismatch",
            `${who}: values must be numbers`,
            0,
            0,
          );
        }
        out.push(Number(y.v));
      }
    } else {
      throw new MzError(
        "RUNTIME001",
        "type mismatch",
        `${who}: arguments must be numbers`,
        0,
        0,
      );
    }
  }
  return out;
}

function num1(a: MzVal[], who: string, i = 0): number | bigint {
  const x = a[i];
  if (!x || (x.t !== "int" && x.t !== "float")) {
    throw new MzError(
      "RUNTIME001",
      "type mismatch",
      `${who}: argument must be a number`,
      0,
      0,
    );
  }
  return x.v;
}
function arr1(a: MzVal[], who: string, i = 0) {
  const x = a[i];
  if (!x || x.t !== "array") {
    throw new MzError(
      "RUNTIME001",
      "type mismatch",
      `${who}: expected an array`,
      0,
      0,
    );
  }
  return x;
}
function ival(v: bigint): MzVal {
  return { t: "int", v };
}
/* C round(): halfway cases away from zero (matches Mozhi's round). */
function halfAway(x: number): number {
  return x < 0 ? -Math.floor(-x + 0.5) : Math.floor(x + 0.5);
}
function fval(v: number): MzVal {
  return { t: "float", v };
}
const S = (v: string): MzVal => ({ t: "str", v });

/* %g with 6 significant digits, C printf style (two-digit exponent,
 * exponent form when the decimal exponent is < -4 or >= 6). */
function formatG(v: number): string {
  if (v === 0) return "0";
  const exp = Math.floor(Math.log10(Math.abs(v)));
  if (exp < -4 || exp >= 6) {
    const mant = v / Math.pow(10, exp);
    const m = mant.toPrecision(6).replace(/0+$/, "").replace(/\.$/, "");
    const sign = exp < 0 ? "-" : "+";
    const abs = Math.abs(exp).toString().padStart(2, "0");
    return `${m}e${sign}${abs}`;
  }
  const decimals = Math.max(0, 5 - exp);
  let s = v.toFixed(decimals);
  if (s.includes(".")) s = s.replace(/0+$/, "").replace(/\.$/, "");
  return s;
}

export function display(v: MzVal, depth = 0): string {
  switch (v.t) {
    case "int":
      return v.v.toString();
    case "float":
      if (Number.isNaN(v.v)) return "NaN";
      if (
        Number.isFinite(v.v) &&
        v.v === Math.floor(v.v) &&
        Math.abs(v.v) < 1e15
      ) {
        return v.v.toFixed(1);
      }
      return formatG(v.v);
    case "str":
      return v.v;
    case "bool":
      return v.v ? "true" : "false";
    case "null":
      return "null";
    case "array": {
      if (depth > 8) return "[...]";
      return `[${v.v.map((x) => display(x, depth + 1)).join(", ")}]`;
    }
    case "map": {
      if (depth > 8) return "{...}";
      const parts: string[] = [];
      for (const [k, val] of v.v)
        parts.push(`${k}: ${display(val, depth + 1)}`);
      return `{${parts.join(", ")}}`;
    }
    case "fn":
    case "native":
      return `fn ${v.name}`;
    case "module":
      return `module ${v.name}`;
  }
}

function typeofName(v: MzVal): string {
  switch (v.t) {
    case "int":
      return "int";
    case "float":
      return "float";
    case "str":
      return "string";
    case "bool":
      return "boolean";
    case "null":
      return "null";
    case "array":
      return "array";
    case "map":
      return "map";
    case "fn":
    case "native":
      return "function";
    case "module":
      return "module";
  }
}

function truthy(v: MzVal): boolean {
  // Mozhi conditions require booleans (verified: non-boolean conditions error).
  if (v.t !== "bool") {
    throw new MzError(
      "RUNTIME001",
      "type mismatch",
      "condition must be a boolean",
      0,
      0,
    );
  }
  return v.v;
}

/* ------------------------------------------------------------ evaluator */

export type RunResult = {
  output: string[];
  truncated: boolean;
  error: null | {
    code: string;
    title: string;
    reason: string;
    line: number;
    col: number;
    hint?: string;
  };
  durationMs: number;
  steps: number;
};

export type RunOptions = {
  maxSteps?: number;
  maxOutput?: number;
};

const DEFAULT_MAX_STEPS = 4_000_000;
const DEFAULT_MAX_OUTPUT = 400;

const FOREIGN_LANGS = new Set([
  "python",
  "javascript",
  "typescript",
  "c",
  "cpp",
  "rust",
  "go",
  "java",
  "kotlin",
  "swift",
  "zig",
  "lua",
  "ruby",
  "php",
  "csharp",
]);

export function runMozhi(source: string, opts: RunOptions = {}): RunResult {
  const started = performance.now();
  const output: string[] = [];
  const maxOutput = opts.maxOutput ?? DEFAULT_MAX_OUTPUT;
  let truncated = false;
  let steps = 0;
  const maxSteps = opts.maxSteps ?? DEFAULT_MAX_STEPS;

  const tick = (line = 0, col = 0) => {
    steps++;
    if (steps > maxSteps) {
      throw new MzError(
        "RUNTIME009",
        "runtime limit",
        "execution limit reached (too many steps) — the real CLI applies the same fuel protections",
        line,
        col,
      );
    }
  };

  let global: Env;
  const modules = new Map<string, MzVal>();

  function makeGlobals(): Env {
    const env = new Env(null);
    const nat = (
      name: string,
      arity: [number, number],
      fn: (args: MzVal[]) => MzVal,
    ) => env.declare(name, { t: "native", name, arity, fn });

    const echoFn = (args: MzVal[]): MzVal => {
      if (output.length >= maxOutput) {
        truncated = true;
        throw new MzError(
          "RUNTIME009",
          "output limit",
          `output limit reached (${maxOutput} lines) — the real CLI applies the same output protections`,
          0,
          0,
        );
      }
      output.push(args.map((a) => display(a)).join(" "));
      return { t: "null" };
    };
    env.declare("echo", {
      t: "native",
      name: "echo",
      arity: [0, 64],
      fn: echoFn,
    });
    env.declare("print", {
      t: "native",
      name: "print",
      arity: [0, 64],
      fn: echoFn,
    });

    nat("len", [1, 1], (a) => {
      const x = a[0];
      if (x.t === "str") return ival(BigInt(x.v.length));
      if (x.t === "array") return ival(BigInt(x.v.length));
      throw new MzError(
        "RUNTIME009",
        "runtime error",
        "Argument must be array or string",
        0,
        0,
      );
    });
    nat("typeof", [1, 1], (a) => S(typeofName(a[0])));
    nat("int", [1, 1], (a) => {
      const x = a[0];
      if (x.t === "int") return x;
      if (x.t === "float") return ival(BigInt(Math.trunc(x.v)));
      if (x.t === "str") {
        const t = x.v.trim();
        if (/^[+-]?\d+$/.test(t)) return ival(BigInt(t));
        const f = Number(t);
        if (!Number.isNaN(f) && Number.isFinite(f))
          return ival(BigInt(Math.trunc(f)));
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          `int(): cannot convert '${x.v}'`,
          0,
          0,
        );
      }
      throw new MzError(
        "RUNTIME001",
        "type mismatch",
        "int(): argument must be a number or string",
        0,
        0,
      );
    });
    nat("float", [1, 1], (a) => {
      const x = a[0];
      if (x.t === "float") return x;
      if (x.t === "int") return fval(Number(x.v));
      if (x.t === "str") {
        const f = Number(x.v.trim());
        if (!Number.isNaN(f)) return fval(f);
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          `float(): cannot convert '${x.v}'`,
          0,
          0,
        );
      }
      throw new MzError(
        "RUNTIME001",
        "type mismatch",
        "float(): argument must be a number or string",
        0,
        0,
      );
    });
    nat("string", [1, 1], (a) => S(display(a[0])));
    nat("char", [1, 1], (a) => {
      const x = a[0];
      if (x.t !== "int")
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          "char(): expected an int code point",
          0,
          0,
        );
      try {
        return S(String.fromCodePoint(Number(x.v)));
      } catch {
        throw new MzError(
          "RUNTIME009",
          "runtime error",
          "char(): code point out of range",
          0,
          0,
        );
      }
    });
    nat("ord", [1, 1], (a) => {
      const x = a[0];
      if (x.t !== "str" || x.v.length !== 1) {
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          "ord(): expected a one-character string",
          0,
          0,
        );
      }
      return ival(BigInt(x.v.codePointAt(0) as number));
    });
    nat("push", [2, 2], (a) => {
      const arr = a[0];
      if (arr.t !== "array") {
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          "push(): expected an array",
          0,
          0,
        );
      }
      arr.v.push(a[1]);
      return arr;
    });
    nat("pop", [1, 1], (a) => {
      const arr = a[0];
      if (arr.t !== "array") {
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          "pop(): expected an array",
          0,
          0,
        );
      }
      return arr.v.length ? (arr.v.pop() as MzVal) : { t: "null" };
    });
    nat("join", [2, 2], (a) => {
      const arr = a[0];
      if (arr.t !== "array") {
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          "join(): expected an array",
          0,
          0,
        );
      }
      const sep = a[1];
      if (sep.t !== "str") {
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          "join(): separator must be a string",
          0,
          0,
        );
      }
      return S(arr.v.map((x) => display(x)).join(sep.v));
    });
    nat("slice", [2, 3], (a) => {
      const x = a[0];
      if (x.t !== "str") {
        throw new MzError(
          "RUNTIME009",
          "runtime error",
          "slice: first argument must be a string",
          0,
          0,
        );
      }
      const start = Number(num1(a, "slice", 1));
      const end = a.length === 3 ? Number(num1(a, "slice", 2)) : x.v.length;
      return S(x.v.slice(start, end));
    });
    nat("index", [2, 2], (a) => {
      const x = a[0];
      const needle = a[1];
      if (x.t !== "str" || needle.t !== "str") {
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          "index(): expected two strings",
          0,
          0,
        );
      }
      return ival(BigInt(x.v.indexOf(needle.v)));
    });
    const oneNum = (a: MzVal[], who: string, i = 0): number => {
      const x = a[i];
      if (!x || (x.t !== "int" && x.t !== "float")) {
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          `${who}: argument must be a number`,
          0,
          0,
        );
      }
      return Number(x.v);
    };
    nat("sqrt", [1, 1], (a) => fval(Math.sqrt(oneNum(a, "sqrt"))));
    nat("abs", [1, 1], (a) => {
      const x = a[0];
      if (x.t === "int") return ival(x.v < 0n ? -x.v : x.v);
      if (x.t === "float") return fval(Math.abs(x.v));
      throw new MzError(
        "RUNTIME001",
        "type mismatch",
        "abs: argument must be a number",
        0,
        0,
      );
    });
    nat("floor", [1, 1], (a) => ival(BigInt(Math.floor(oneNum(a, "floor")))));
    nat("ceil", [1, 1], (a) => ival(BigInt(Math.ceil(oneNum(a, "ceil")))));
    nat("round", [1, 1], (a) => {
      const x = a[0];
      if (x.t === "int") return x;
      return ival(BigInt(halfAway(oneNum(a, "round"))));
    });
    nat("min", [1, 64], (a) => {
      const vals = flatNums(a, "min");
      return numLike(a, Math.min(...vals));
    });
    nat("max", [1, 64], (a) => {
      const vals = flatNums(a, "max");
      return numLike(a, Math.max(...vals));
    });
    nat("clamp", [3, 3], (a) => {
      const x = oneNum(a, "clamp");
      const lo = oneNum(a, "clamp", 1);
      const hi = oneNum(a, "clamp", 2);
      return numLike(a, Math.min(Math.max(x, lo), hi));
    });
    for (const f of ["sin", "cos", "tan", "asin", "acos", "atan"] as const) {
      nat(f, [1, 1], (a) => fval(Math[f](oneNum(a, f))));
    }
    nat("pow", [2, 2], (a) =>
      fval(Math.pow(oneNum(a, "pow"), oneNum(a, "pow", 1))),
    );
    nat("exp", [1, 1], (a) => fval(Math.exp(oneNum(a, "exp"))));
    const logFn = (a: MzVal[]): MzVal => fval(Math.log(oneNum(a, "log")));
    nat("log", [1, 1], logFn);
    nat("ln", [1, 1], logFn);
    nat("assert", [1, 1], (a) => {
      if (!truthy(a[0])) {
        throw new MzError(
          "RUNTIME009",
          "assertion failed",
          "assert(): condition was false",
          0,
          0,
        );
      }
      return { t: "null" };
    });
    nat("assert_eq", [2, 2], (a) => {
      if (
        display(a[0]) !== display(a[1]) ||
        typeofName(a[0]) !== typeofName(a[1])
      ) {
        throw new MzError(
          "RUNTIME009",
          "assertion failed",
          `assert_eq(): ${display(a[0])} != ${display(a[1])}`,
          0,
          0,
        );
      }
      return { t: "null" };
    });
    nat("fail", [0, 1], (a) => {
      throw new MzError(
        "RUNTIME009",
        "runtime error",
        a[0] ? display(a[0]) : "fail()",
        0,
        0,
      );
    });
    for (const name of [
      "input",
      "read_file",
      "write_file",
      "http_get",
      "run",
      "shell",
      "sleep",
      "env",
    ]) {
      nat(name, [0, 8], () => {
        throw new MzError(
          "MZBROWSER1",
          "not available here",
          `${name}() touches the host computer — it only works in the real Mozhi CLI, never in this browser`,
          0,
          0,
        );
      });
    }
    return env;
  }

  function callValue(
    fn: MzVal,
    args: MzVal[],
    line: number,
    col: number,
  ): MzVal {
    if (fn.t === "native") {
      if (args.length < fn.arity[0] || args.length > fn.arity[1]) {
        throw new MzError(
          "RUNTIME009",
          "runtime error",
          `${fn.name}(): expected ${fn.arity[0] === fn.arity[1] ? fn.arity[0] : `${fn.arity[0]}-${fn.arity[1]}`} argument(s), got ${args.length}`,
          line,
          col,
        );
      }
      tick(line, col);
      return fn.fn(args);
    }
    if (fn.t !== "fn") {
      throw new MzError(
        "RUNTIME004",
        "undefined function",
        `'${display(fn)}' is not a function`,
        line,
        col,
      );
    }
    if (
      args.length > fn.params.length ||
      args.length <
        fn.params.filter((_, idx) => fn.defaults[idx] === null).length
    ) {
      throw new MzError(
        "RUNTIME009",
        "runtime error",
        `${fn.name}() expected ${fn.params.length} argument(s), got ${args.length}`,
        line,
        col,
      );
    }
    const local = new Env(fn.env);
    fn.params.forEach((p, idx) => {
      const v = args[idx] ?? evalExpr(fn.defaults[idx] as ASt, local);
      local.declare(p, v);
    });
    try {
      execBlock(fn.body, local);
    } catch (e) {
      if (e instanceof ReturnSignal) return e.value;
      throw e;
    }
    return { t: "null" };
  }

  function getMethod(
    obj: MzVal,
    name: string,
    line: number,
    col: number,
  ): MzVal {
    if (obj.t === "module") {
      const m = obj.members.get(name);
      if (!m) {
        throw new MzError(
          "RUNTIME004",
          "undefined member",
          `module '${obj.name}' has no member '${name}'`,
          line,
          col,
        );
      }
      return m;
    }
    if (obj.t === "map") {
      // A map key shadows a method name (verified against the interpreter),
      // but `.len()` still works on maps that have no such key.
      const v = obj.v.get(name);
      if (v !== undefined) return v;
      if (name === "len") {
        return {
          t: "native",
          name: "len",
          arity: [0, 0],
          fn: () => ival(BigInt(obj.v.size)),
        };
      }
      return { t: "null" };
    }
    const strMethods: Record<
      string,
      {
        arity: [number, number];
        make: (o: Extract<MzVal, { t: "str" }>) => (args: MzVal[]) => MzVal;
      }
    > = {
      upper: { arity: [0, 0], make: (o) => () => S(o.v.toUpperCase()) },
      lower: { arity: [0, 0], make: (o) => () => S(o.v.toLowerCase()) },
      trim: { arity: [0, 0], make: (o) => () => S(o.v.trim()) },
      contains: {
        arity: [1, 1],
        make: (o) => (a) => {
          const n = a[0];
          if (n.t !== "str")
            throw new MzError(
              "RUNTIME001",
              "type mismatch",
              "contains(): expected a string",
              line,
              col,
            );
          return { t: "bool", v: o.v.includes(n.v) };
        },
      },
      replace: {
        arity: [2, 2],
        make: (o) => (a) => {
          const f = a[0];
          const r = a[1];
          if (f.t !== "str" || r.t !== "str") {
            throw new MzError(
              "RUNTIME001",
              "type mismatch",
              "replace(): expected two strings",
              line,
              col,
            );
          }
          return S(o.v.split(f.v).join(r.v));
        },
      },
      split: {
        arity: [1, 1],
        make: (o) => (a) => {
          const s = a[0];
          if (s.t !== "str")
            throw new MzError(
              "RUNTIME001",
              "type mismatch",
              "split(): expected a string",
              line,
              col,
            );
          return { t: "array", v: o.v.split(s.v).map(S) };
        },
      },
      slice: {
        arity: [1, 2],
        make: (o) => (a) => {
          const start = Number(num1(a, "slice", 0));
          const end = a.length > 1 ? Number(num1(a, "slice", 1)) : o.v.length;
          return S(o.v.slice(start, end));
        },
      },
      index: {
        arity: [1, 1],
        make: (o) => (a) => {
          const n = a[0];
          if (n.t !== "str")
            throw new MzError(
              "RUNTIME001",
              "type mismatch",
              "index(): expected a string",
              line,
              col,
            );
          return ival(BigInt(o.v.indexOf(n.v)));
        },
      },
      len: { arity: [0, 0], make: (o) => () => ival(BigInt(o.v.length)) },
    };
    const sm = strMethods[name];
    if (sm && obj.t === "str") {
      return { t: "native", name, arity: sm.arity, fn: sm.make(obj) };
    }
    if (obj.t === "array") {
      if (name === "len")
        return {
          t: "native",
          name: "len",
          arity: [0, 0],
          fn: () => ival(BigInt(obj.v.length)),
        };
      if (name === "push") {
        return {
          t: "native",
          name: "push",
          arity: [1, 1],
          fn: (a) => {
            obj.v.push(a[0]);
            return { t: "null" };
          },
        };
      }
      if (name === "pop") {
        return {
          t: "native",
          name: "pop",
          arity: [0, 0],
          fn: () => (obj.v.length ? (obj.v.pop() as MzVal) : { t: "null" }),
        };
      }
    }
    throw new MzError(
      "RUNTIME004",
      "undefined method",
      `'${typeofName(obj)}' has no method '${name}'`,
      line,
      col,
    );
  }

  function indexValue(
    obj: MzVal,
    idx: MzVal,
    line: number,
    col: number,
  ): MzVal {
    if (obj.t === "map") {
      if (idx.t !== "str") {
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          "map keys must be strings",
          line,
          col,
        );
      }
      return obj.v.get(idx.v) ?? { t: "null" };
    }
    if (obj.t === "array" || obj.t === "str") {
      if (idx.t !== "int") {
        throw new MzError(
          "RUNTIME001",
          "type mismatch",
          "index must be an integer",
          line,
          col,
        );
      }
      const i = Number(idx.v);
      const n = obj.t === "array" ? obj.v.length : obj.v.length;
      if (i < 0 || i >= n) {
        throw new MzError(
          "RUNTIME003",
          "index out of range",
          "Index out of bounds",
          line,
          col,
        );
      }
      return obj.t === "array" ? obj.v[i] : S(obj.v[i]);
    }
    throw new MzError(
      "RUNTIME003",
      "index out of range",
      `${typeofName(obj)} is not indexable`,
      line,
      col,
    );
  }

  function assignTo(target: ASt, value: MzVal, env: Env, root: St) {
    if (target.k === "var") {
      if (!env.setExisting(target.name, value)) {
        env.declare(target.name, value);
      }
      return;
    }
    if (target.k === "index") {
      const obj = evalExpr(target.obj, env);
      const idx = evalExpr(target.index, env);
      if (obj.t === "map") {
        if (idx.t !== "str") {
          throw new MzError(
            "RUNTIME001",
            "type mismatch",
            "map keys must be strings",
            target.line,
            target.col,
          );
        }
        obj.v.set(idx.v, value);
        return;
      }
      if (obj.t === "array") {
        if (idx.t !== "int") {
          throw new MzError(
            "RUNTIME001",
            "type mismatch",
            "index must be an integer",
            target.line,
            target.col,
          );
        }
        const i = Number(idx.v);
        if (i < 0 || i > obj.v.length) {
          throw new MzError(
            "RUNTIME003",
            "index out of range",
            "Index out of bounds",
            target.line,
            target.col,
          );
        }
        obj.v[i] = value;
        return;
      }
      throw new MzError(
        "RUNTIME003",
        "index out of range",
        `${typeofName(obj)} is not indexable`,
        target.line,
        target.col,
      );
    }
    if (target.k === "member") {
      const obj = evalExpr(target.obj, env);
      if (obj.t === "map") {
        obj.v.set(target.name, value);
        return;
      }
      throw new MzError(
        "RUNTIME004",
        "undefined method",
        `cannot assign member '${target.name}' on ${typeofName(obj)}`,
        target.line,
        target.col,
      );
    }
    throw new MzError(
      "PARSE004",
      "expected an expression",
      "invalid assignment target",
      root.line,
      root.col,
    );
  }

  function binOp(
    op: string,
    l: MzVal,
    r: MzVal,
    line: number,
    col: number,
  ): MzVal {
    if (op === "==") return { t: "bool", v: equals(l, r) };
    if (op === "!=") return { t: "bool", v: !equals(l, r) };
    if (["<", "<=", ">", ">="].includes(op)) {
      if (
        (l.t === "int" || l.t === "float") &&
        (r.t === "int" || r.t === "float")
      ) {
        const a = Number(l.v);
        const b = Number(r.v);
        return {
          t: "bool",
          v:
            op === "<"
              ? a < b
              : op === "<="
                ? a <= b
                : op === ">"
                  ? a > b
                  : a >= b,
        };
      }
      if (l.t === "str" && r.t === "str") {
        return {
          t: "bool",
          v:
            op === "<"
              ? l.v < r.v
              : op === "<="
                ? l.v <= r.v
                : op === ">"
                  ? l.v > r.v
                  : l.v >= r.v,
        };
      }
      throw new MzError(
        "RUNTIME001",
        "type mismatch",
        "comparison needs two numbers or two strings",
        line,
        col,
      );
    }
    if (op === "+") {
      if (l.t === "str" && r.t === "str") return S(l.v + r.v);
      if (
        (l.t === "int" || l.t === "float") &&
        (r.t === "int" || r.t === "float")
      )
        return arith("+", l, r, line, col);
      throw new MzError(
        "RUNTIME001",
        "type mismatch",
        "Cannot perform arithmetic on non-numbers",
        line,
        col,
      );
    }
    if (["-", "*", "/", "%", "**"].includes(op)) {
      return arith(op, l, r, line, col);
    }
    throw new MzError(
      "RUNTIME009",
      "runtime error",
      `unknown operator '${op}'`,
      line,
      col,
    );
  }

  function equals(l: MzVal, r: MzVal): boolean {
    if (
      (l.t === "int" || l.t === "float") &&
      (r.t === "int" || r.t === "float")
    ) {
      return Number(l.v) === Number(r.v);
    }
    if (l.t !== r.t) return false;
    switch (l.t) {
      case "str":
        return l.v === (r as { v: string }).v;
      case "bool":
        return l.v === (r as { v: boolean }).v;
      case "null":
        return true;
      case "array":
        return (
          l.v.length === (r as { v: MzVal[] }).v.length &&
          l.v.every((x, i) => equals(x, (r as { v: MzVal[] }).v[i]))
        );
      case "map": {
        const rm = (r as { v: Map<string, MzVal> }).v;
        if (l.v.size !== rm.size) return false;
        for (const [k, v] of l.v) {
          const rv = rm.get(k);
          if (!rv || !equals(v, rv)) return false;
        }
        return true;
      }
      default:
        return false;
    }
  }

  function arith(
    op: string,
    l: MzVal,
    r: MzVal,
    line: number,
    col: number,
  ): MzVal {
    const ln = l.t === "int" || l.t === "float";
    const rn = r.t === "int" || r.t === "float";
    if (!ln || !rn) {
      throw new MzError(
        "RUNTIME001",
        "type mismatch",
        "Cannot perform arithmetic on non-numbers",
        line,
        col,
      );
    }
    const bothInt = l.t === "int" && r.t === "int";
    if (op === "**") {
      // 64-bit int overflow promotes to float (verified: 2 ** 63 -> 9.22337e+18)
      if (bothInt) {
        const exp = r.v;
        if (exp >= 0n && exp < 64n) {
          const base = l.v;
          const neg = base < 0n && exp % 2n === 1n;
          let p = (neg ? -base : base) ** exp;
          if (neg) p = -p;
          if (p <= INT_MAX && p >= INT_MIN) return ival(p);
          return fval(Number(l.v) ** Number(r.v));
        }
        return fval(Number(l.v) ** Number(r.v));
      }
      return fval(Number(l.v) ** Number(r.v));
    }
    if (bothInt) {
      const a = l.v;
      const b = r.v;
      switch (op) {
        case "+": {
          const s = a + b;
          if (s > INT_MAX || s < INT_MIN) return fval(Number(a) + Number(b));
          return ival(s);
        }
        case "-": {
          const d = a - b;
          if (d > INT_MAX || d < INT_MIN) return fval(Number(a) - Number(b));
          return ival(d);
        }
        case "*": {
          const m = a * b;
          if (m > INT_MAX || m < INT_MIN) return fval(Number(a) * Number(b));
          return ival(m);
        }
        case "/": {
          if (b === 0n)
            throw new MzError(
              "RUNTIME002",
              "division by zero",
              "Division by zero",
              line,
              col,
            );
          return ival(a / b); // BigInt division truncates toward zero, matching C
        }
        case "%": {
          if (b === 0n)
            throw new MzError(
              "RUNTIME002",
              "division by zero",
              "Division by zero",
              line,
              col,
            );
          return ival(a % b); // C-style remainder
        }
      }
    }
    const a = Number(l.v);
    const b = Number(r.v);
    switch (op) {
      case "+":
        return fval(a + b);
      case "-":
        return fval(a - b);
      case "*":
        return fval(a * b);
      case "/": {
        if (b === 0)
          throw new MzError(
            "RUNTIME002",
            "division by zero",
            "Division by zero",
            line,
            col,
          );
        return fval(a / b);
      }
      case "%": {
        if (b === 0)
          throw new MzError(
            "RUNTIME002",
            "division by zero",
            "Division by zero",
            line,
            col,
          );
        return fval(a % b);
      }
    }
    throw new MzError(
      "RUNTIME009",
      "runtime error",
      `unknown operator '${op}'`,
      line,
      col,
    );
  }

  function evalExpr(e: ASt, env: Env): MzVal {
    tick(e.line, e.col);
    switch (e.k) {
      case "int":
        return ival(e.v);
      case "float":
        return fval(e.v);
      case "str":
        return S(e.v);
      case "bool":
        return { t: "bool", v: e.v };
      case "null":
        return { t: "null" };
      case "var": {
        const v = env.get(e.name);
        if (v === undefined) {
          throw new MzError(
            "NAME001",
            "undefined variable",
            `Undefined variable: ${e.name}`,
            e.line,
            e.col,
          ).withHint(`declare it first, e.g. 'let ${e.name} = ...'`);
        }
        return v;
      }
      case "array":
        return { t: "array", v: e.items.map((x) => evalExpr(x, env)) };
      case "map": {
        const m = new Map<string, MzVal>();
        for (const en of e.entries) m.set(en.key, evalExpr(en.value, env));
        return { t: "map", v: m };
      }
      case "unary":
        if (e.op === "not") {
          const v = evalExpr(e.operand, env);
          if (v.t !== "bool") {
            throw new MzError(
              "RUNTIME001",
              "type mismatch",
              "Cannot apply 'not' to non-boolean",
              e.line,
              e.col,
            );
          }
          return { t: "bool", v: !v.v };
        }
        {
          const v = evalExpr(e.operand, env);
          if (v.t === "int")
            return ival(-v.v <= INT_MAX && -v.v >= INT_MIN ? -v.v : v.v);
          if (v.t === "float") return fval(-v.v);
          throw new MzError(
            "RUNTIME001",
            "type mismatch",
            "unary '-' needs a number",
            e.line,
            e.col,
          );
        }
      case "and": {
        const l = evalExpr(e.left, env);
        if (l.t !== "bool") {
          throw new MzError(
            "RUNTIME001",
            "type mismatch",
            "'and' needs booleans",
            e.line,
            e.col,
          );
        }
        if (!l.v) return { t: "bool", v: false };
        const r = evalExpr(e.right, env);
        if (r.t !== "bool") {
          throw new MzError(
            "RUNTIME001",
            "type mismatch",
            "'and' needs booleans",
            e.line,
            e.col,
          );
        }
        return r;
      }
      case "or": {
        const l = evalExpr(e.left, env);
        if (l.t !== "bool") {
          throw new MzError(
            "RUNTIME001",
            "type mismatch",
            "'or' needs booleans",
            e.line,
            e.col,
          );
        }
        if (l.v) return { t: "bool", v: true };
        const r = evalExpr(e.right, env);
        if (r.t !== "bool") {
          throw new MzError(
            "RUNTIME001",
            "type mismatch",
            "'or' needs booleans",
            e.line,
            e.col,
          );
        }
        return r;
      }
      case "bin":
        return binOp(
          e.op,
          evalExpr(e.left, env),
          evalExpr(e.right, env),
          e.line,
          e.col,
        );
      case "call": {
        if (e.callee.k === "member") {
          const obj = evalExpr(e.callee.obj, env);
          const m = getMethod(obj, e.callee.name, e.line, e.col);
          const args = e.args.map((a) => evalExpr(a, env));
          return callValue(m, args, e.line, e.col);
        }
        const fn = evalExpr(e.callee, env);
        const args = e.args.map((a) => evalExpr(a, env));
        return callValue(fn, args, e.line, e.col);
      }
      case "index":
        return indexValue(
          evalExpr(e.obj, env),
          evalExpr(e.index, env),
          e.line,
          e.col,
        );
      case "member": {
        const obj = evalExpr(e.obj, env);
        return getMethod(obj, e.name, e.line, e.col);
      }
    }
  }

  function augApply(
    op: string,
    old: MzVal,
    value: MzVal,
    line: number,
    col: number,
  ): MzVal {
    if (op === "=") return value;
    const sym = op[0]; // + - * / %
    if (op === "%=") return binOp("%", old, value, line, col);
    return binOp(sym, old, value, line, col);
  }

  function execBlock(stmts: StBlock, env: Env) {
    for (const st of stmts) execStmt(st, env);
  }

  function execStmt(st: St, env: Env) {
    tick(st.line, st.col);
    switch (st.k) {
      case "let":
        env.declare(st.name, evalExpr(st.value, env));
        return;
      case "assign": {
        if (st.op === "=") {
          assignTo(st.target, evalExpr(st.value, env), env, st);
          return;
        }
        // augmented assignment reads the old value first (and errors on
        // undeclared names, matching the interpreter)
        const old = evalExpr(st.target, env);
        const value = augApply(
          st.op,
          old,
          evalExpr(st.value, env),
          st.line,
          st.col,
        );
        assignTo(st.target, value, env, st);
        return;
      }
      case "if": {
        if (truthy(evalExpr(st.cond, env))) {
          execBlock(st.then, env);
          return;
        }
        for (const ei of st.elseIfs) {
          if (truthy(evalExpr(ei.cond, env))) {
            execBlock(ei.body, env);
            return;
          }
        }
        if (st.elseBody) execBlock(st.elseBody, env);
        return;
      }
      case "while": {
        for (;;) {
          tick(st.line, st.col);
          if (!truthy(evalExpr(st.cond, env))) break;
          try {
            execBlock(st.body, env);
          } catch (e) {
            if (e instanceof BreakSignal) break;
            if (e instanceof ContinueSignal) continue;
            throw e;
          }
        }
        return;
      }
      case "forC": {
        if (st.init) execStmt(st.init, env);
        for (;;) {
          tick(st.line, st.col);
          if (st.cond && !truthy(evalExpr(st.cond, env))) break;
          try {
            execBlock(st.body, env);
          } catch (e) {
            if (e instanceof BreakSignal) break;
            if (e instanceof ContinueSignal) {
              /* fall through to post */
            } else {
              throw e;
            }
          }
          if (st.post) execStmt(st.post, env);
        }
        return;
      }
      case "forIn": {
        const it = evalExpr(st.iter, env);
        if (it.t !== "array" && it.t !== "map") {
          throw new MzError(
            "RUNTIME001",
            "type mismatch",
            "for-in iterates arrays and maps (map keys), not " + typeofName(it),
            st.line,
            st.col,
          );
        }
        const items: MzVal[] =
          it.t === "array" ? it.v : [...it.v.keys()].map(S);
        for (const item of items) {
          tick(st.line, st.col);
          env.declare(st.name, item);
          try {
            execBlock(st.body, env);
          } catch (e) {
            if (e instanceof BreakSignal) break;
            if (e instanceof ContinueSignal) continue;
            throw e;
          }
        }
        return;
      }
      case "break":
        throw new BreakSignal();
      case "continue":
        throw new ContinueSignal();
      case "return":
        throw new ReturnSignal(
          st.value ? evalExpr(st.value, env) : { t: "null" },
        );
      case "fn":
        env.declare(st.name, {
          t: "fn",
          name: st.name,
          params: st.params,
          defaults: st.defaults,
          body: st.body,
          env,
        });
        return;
      case "import": {
        if (st.module === "math") {
          if (!modules.has("math")) modules.set("math", makeMathModule());
          env.declare(st.module, modules.get("math") as MzVal);
          return;
        }
        if (modules.has(st.module)) {
          env.declare(st.module, modules.get(st.module) as MzVal);
          return;
        }
        throw new MzError(
          "MZBROWSER1",
          "module not available here",
          `module '${st.module}' is not available in this browser evaluator — the real CLI ships more native modules`,
          st.line,
          st.col,
        );
      }
      case "importForeign": {
        if (!FOREIGN_LANGS.has(st.lang)) {
          throw new MzError(
            "IMPORT003",
            "unknown import language",
            `unknown language '${st.lang}' in import statement`,
            st.line,
            st.col,
          );
        }
        throw new MzError(
          "MZFR001",
          "language frontend not available here",
          `the ${st.lang} frontend runs on the real Mozhi CLI (mz import "${st.path}" --to mz) — conversion needs your computer, not a browser tab`,
          st.line,
          st.col,
        ).withHint("see the Import guide: /docs/import/");
      }
      case "expr":
        evalExpr(st.expr, env);
        return;
    }
  }

  try {
    const toks = lex(source);
    const program = new Parser(toks).parseProgram();
    global = makeGlobals();
    execBlock(program, global);
  } catch (e) {
    if (e instanceof MzError) {
      return {
        output,
        truncated,
        error: {
          code: e.code,
          title: e.title,
          reason: e.reason,
          line: e.line,
          col: e.col,
          hint: e.hint,
        },
        durationMs: Math.max(0, Math.round(performance.now() - started)),
        steps,
      };
    }
    if (
      e instanceof BreakSignal ||
      e instanceof ContinueSignal ||
      e instanceof ReturnSignal
    ) {
      // A break/continue/return outside a loop or function: the real CLI
      // reports a parse error. Match that.
      return {
        output,
        truncated,
        error: {
          code: "PARSE001",
          title: "unexpected token",
          reason: "'break', 'continue' or 'return' outside a loop or function",
          line: 0,
          col: 0,
        },
        durationMs: Math.max(0, Math.round(performance.now() - started)),
        steps,
      };
    }
    return {
      output,
      truncated,
      error: {
        code: "MZBROWSER1",
        title: "evaluator error",
        reason: e instanceof Error ? e.message : String(e),
        line: 0,
        col: 0,
      },
      durationMs: Math.max(0, Math.round(performance.now() - started)),
      steps,
    };
  }
  return {
    output,
    truncated,
    error: null,
    durationMs: Math.max(0, Math.round(performance.now() - started)),
    steps,
  };
}
