/**
 * Type definitions for the Mozhi SDK layer (sdk/mozhi-sdk.mjs).
 * Re-exports the runtime types from ../dist/mozhi.d.ts.
 */

export type { Mozhi, Mozhi as default } from '../dist/mozhi.d.ts';
export type {
    RunResult,
    PackageData,
    LoadPackageInput,
    MozhiOptions,
    MozhiInstance,
} from '../dist/mozhi.d.ts';

import type { MozhiOptions, MozhiInstance } from '../dist/mozhi.d.ts';

/** jsDelivr GitHub CDN base (primary distribution repo) with a {version} placeholder. */
export declare const CDN_BASE_TEMPLATE: string;
/** Legacy CDN base (mozhi monorepo source mirror, wasm/ prefix). */
export declare const CDN_BASE_LEGACY: string;
/** Version of the SDK layer (package.json version). */
export declare const RUNTIME_VERSION: string;

export interface CreateFromCDNOptions extends MozhiOptions {
    /** Exact release tag, e.g. "v3.18.2". "latest" is rejected. */
    version: string;
    /** Run the VM in a Web Worker (default false). */
    worker?: boolean;
    /** SRI hash for mozhi.wasm (recommended in production). */
    integrity?: string;
    /** Override the CDN base template (e.g. self-hosted mirror). */
    cdnBase?: string;
}

export interface IntegrityReport {
    ok: boolean;
    expected: string | null;
    actual: string;
}

/**
 * Create a Mozhi instance pinned to an exact published release.
 * Every asset (mozhi.wasm, mozhi.worker.js) comes from the same tag.
 */
export declare function createFromCDN(
    options: CreateFromCDNOptions
): Promise<MozhiInstance & { _cdnBase: string }>;

/**
 * Re-hash a mozhi.wasm binary and compare against the release SHA256SUMS.
 * Requires a secure context (Web Crypto).
 */
export declare function verifyIntegrity(
    binary: ArrayBuffer | Uint8Array,
    opts?: { version?: string; sumsURL?: string }
): Promise<IntegrityReport>;
