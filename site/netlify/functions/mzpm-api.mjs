// mzpm Cloud registry API — Netlify function wrapper.
// Implementation lives in site/functions-src/mzpm-api.mjs (+ mzpm/* modules)
// and is bundled by Netlify's esbuild (nxmirror-db stays an external module).
// `export *` does not forward a default export, so re-export explicitly.
import mzpmApi, { config } from "../../functions-src/mzpm-api.mjs";

export { config };
export default mzpmApi;
