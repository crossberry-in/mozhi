/**
 * Type definitions for the Mozhi WebAssembly SDK runtime (dist/mozhi.mjs).
 * @version __MOZHI_WASM_VERSION__
 */

/** Result of one `run()` / `runFile()` call. */
export interface RunResult {
    /** false when the program failed to compile, threw at runtime, or the WASM module trapped. */
    ok: boolean;
    /** Everything `print` / `echo` produced, one line per builtin call. */
    stdout: string;
    /** Compile, runtime, or WASM-trap error message, null on success. */
    error: string | null;
    /**
     * Value returned by the program, unwrapped from JSON when parseable.
     * Mozhi values serialize to JSON (int, float, string, bool, null, array).
     */
    value: string | any | null;
    /** Raw wasm ABI status code (0 = completed run, -1 = WASM trap). */
    exitCode?: number;
    /** Wall time of the run in milliseconds. */
    durationMs?: number | null;
}

/** Runtime diagnostics returned by `diagnostics()` (added in 3.19.0). */
export interface MozhiDiagnostics {
    /** Version reported by the WASM binary itself. */
    version: string;
    /** SDK release this JS layer was stamped with. */
    sdkVersion: string;
    /** true when the VM runs inside a Web Worker. */
    isWorker: boolean;
    /** Linear memory size in bytes / 64 KiB pages (null when unknown). */
    memoryBytes?: number | null;
    memoryPages?: number | null;
    /** Present mozhi ABI exports (mz_run, mz_alloc, …). */
    abiExports?: string[];
}

/** One virtual package for `loadPackage()`. */
export interface PackageData {
    name: string;
    source: string;
}

/** Accepted shapes for `loadPackage()`. */
export type LoadPackageInput =
    | PackageData
    | Array<PackageData>
    | Record<string, string>;

export interface MozhiOptions {
    /**
     * URL of mozhi.wasm. Defaults to `mozhi.wasm` next to mozhi.mjs, which
     * keeps version-pinned CDN directories pinned to the same release.
     */
    wasmURL?: string;
    /** Pre-read WASM binary; skips fetch entirely (tests, self-hosting). */
    wasmBinary?: ArrayBuffer | Uint8Array;
    /** Run the VM inside a Web Worker (default: false). */
    worker?: boolean;
    /** Override the mozhi.worker.js location (default: next to mozhi.mjs). */
    workerURL?: string;
    /** Subresource-Integrity hash for mozhi.wasm, e.g. "sha256-…". */
    integrity?: string;
    /** Fetch timeout for the WASM binary in ms (default: 30000). */
    timeoutMs?: number;
}

export interface MozhiInstance {
    /** e.g. "mozhi-wasm 3.18.2 (mozhi-fast VM)". */
    readonly version: string;
    /** true when the VM runs inside a Web Worker. */
    readonly isWorker: boolean;
    /** Compile and execute a Mozhi program. WASM traps return ok:false (exitCode -1), not exceptions. */
    run(source: string): Promise<RunResult>;
    /** Fetch a .mz file (URL, or filesystem path under Node.js), then compile and execute it. */
    runFile(url: string): Promise<RunResult>;
    /** Register virtual packages so `import x from "name"` resolves. */
    loadPackage(packages: LoadPackageInput): Promise<string[]>;
    /** Drop registered packages and captured output. */
    reset(): Promise<boolean>;
    /** Runtime diagnostics: version, memory size, ABI exports (added in 3.19.0). */
    diagnostics(): Promise<MozhiDiagnostics>;
    /** Terminate the worker (worker mode); no-op on the main thread. */
    dispose(): Promise<void>;
}

/**
 * Entry point of the Mozhi WebAssembly runtime.
 * `Mozhi.create()` never throws synchronously; rejections carry the fetch,
 * MIME or instantiation failure.
 */
declare class Mozhi {
    static create(options?: MozhiOptions): Promise<MozhiInstance>;
    /** SDK release this module was stamped with at build time. */
    static readonly version: string;
}

export { Mozhi };
export default Mozhi;
