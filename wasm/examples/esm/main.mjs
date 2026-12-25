/**
 * Mozhi WASM SDK — ES module CDN usage (no build tools).
 *
 * The import is pinned to an exact release tag; assets resolve relative to
 * the imported module, so mozhi.wasm comes from the same release.
 * Serve over http(s) (ES modules do not load from file://):
 *   python3 -m http.server 8080   → http://localhost:8080/examples/esm/
 */
import { Mozhi } from "https://cdn.jsdelivr.net/gh/crossberry-in/mozhi@v3.18.2/wasm/dist/mozhi.mjs";

const mz = await Mozhi.create();

const result = await mz.run(`
    print("Hello from Mozhi WASM!")
    let n = 6 * 7
    print("The answer is", n)
`);

console.log(result.stdout);
if (!result.ok) {
    console.error(result.error);
}
