/**
 * mozhi.js — Node.js binding for the Mozhi native runtime (engine ABI 1).
 *
 * Uses koffi (prebuilt FFI) over the tested C host API from
 * bindings/include/mozhi.h. A Runtime loads one verified MZX package
 * (from `mz build --format mzx`) and run() returns the captured stdout.
 *
 * Library discovery: MOZHI_ENGINE_LIB env var, then lib/ inside this
 * package, then the system loader (LD_LIBRARY_PATH).
 *
 * This module is a local binding, not a published npm API; copy it or point
 * package.json at it by path. See bindings/examples/nodejs-app/.
 */
'use strict';

const koffi = require('koffi');
const fs = require('node:fs');
const path = require('node:path');

const ENGINE_LIB_NAME = 'libmozhi_engine.so';
const RUNTIME_ABI = 1;
const MAX_INPUT = 1 << 30; // 1 GiB since 3.16.1 (was 16 MiB); mirrors mzx MAX_FILE

class MozhiError extends Error {}

function findEngine() {
  const env = process.env.MOZHI_ENGINE_LIB;
  if (env && fs.existsSync(env)) return env;
  const sibling = path.join(__dirname, 'lib', ENGINE_LIB_NAME);
  if (fs.existsSync(sibling)) return sibling;
  return ENGINE_LIB_NAME; // system loader resolves it
}

function openLibrary() {
  const lib = koffi.load(findEngine());
  const proto = {
    mz_runtime_abi_version: lib.func('mz_runtime_abi_version', 'uint32', []),
    // char* error is an output buffer: koffi 'out' string gets NUL-terminated text.
    mz_runtime_new: lib.func(
      'mz_runtime_new',
      'void *',
      ['const uint8_t *', 'size_t', koffi.out(koffi.pointer('char')), 'size_t']
    ),
    mz_runtime_run: lib.func(
      'mz_runtime_run',
      'int',
      [
        'void *',
        koffi.out(koffi.pointer('uint8_t')),
        'size_t',
        koffi.out(koffi.pointer('size_t')),
        koffi.out(koffi.pointer('char')),
        'size_t',
      ]
    ),
    mz_runtime_free: lib.func('mz_runtime_free', 'void', ['void *']),
  };
  const abi = proto.mz_runtime_abi_version();
  if (abi !== RUNTIME_ABI) {
    throw new MozhiError(`engine ABI ${abi} != supported ${RUNTIME_ABI}`);
  }
  return proto;
}

class RunResult {
  constructor(output) {
    this.output = output; // string (UTF-8 decoded, lossy)
  }
  toString() {
    return this.output;
  }
}

class Runtime {
  /** handle + lazily bound prototypes */
  constructor(handle, proto) {
    this._handle = handle;
    this._p = proto;
  }

  /** Load a MZX package from bytes. Throws MozhiError on invalid packages. */
  static loadBytes(data) {
    if (data.length > MAX_INPUT) {
      throw new MozhiError('package exceeds the 1 GiB engine limit');
    }
    const proto = openLibrary();
    const bytes = new Uint8Array(data);
    const errBuf = Buffer.alloc(256);
    // koffi takes a Buffer for const uint8_t* via koffi.decode/pointer; use
    // the array copy path for simplicity.
    const handle = proto.mz_runtime_new(
      Array.from(bytes),
      bytes.length,
      errBuf,
      errBuf.length
    );
    if (!handle) {
      throw new MozhiError(
        errBuf.toString('utf8').replace(/\0.*$/, '') || 'load failed'
      );
    }
    return new Runtime(handle, proto);
  }

  /** Load a MZX package from a file path. */
  static loadFile(p) {
    return Runtime.loadBytes(fs.readFileSync(p));
  }

  /** Execute the entrypoint once; resolve with all captured stdout. */
  run() {
    if (!this._handle) throw new MozhiError('runtime is closed');
    const errBuf = Buffer.alloc(256);
    const reqBuf = Buffer.alloc(8); // size_t slot
    // First call sizes the stdout buffer.
    let rc = this._p.mz_runtime_run(this._handle, Buffer.alloc(1), 0, reqBuf, errBuf, errBuf.length);
    const required = Number(reqBuf.readBigUInt64LE ? reqBuf.readBigUInt64LE(0) : reqBuf.readUInt32LE(0));
    if (rc === 2 && required > 0) {
      const outBuf = Buffer.alloc(required);
      rc = this._p.mz_runtime_run(this._handle, outBuf, required, reqBuf, errBuf, errBuf.length);
      if (rc === 0) return new RunResult(outBuf.toString('utf8'));
    } else if (rc === 0) {
      return new RunResult('');
    }
    throw new MozhiError(
      errBuf.toString('utf8').replace(/\0.*$/, '') || `run failed (${rc})`
    );
  }

  close() {
    if (this._handle) {
      this._p.mz_runtime_free(this._handle);
      this._handle = null;
    }
  }
}

module.exports = { Runtime, RunResult, MozhiError, RUNTIME_ABI, libraryPath: findEngine };
