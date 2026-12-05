// mzpm Cloud registry API — Netlify function wrapper.
// Implementation lives in site/functions-src/mzpm-api.mjs (+ mzpm/* modules)
// and is bundled by Netlify's esbuild (nxmirror-db stays an external module).
//
// `export *` does not forward a default export, and the platform's NADR
// extractor only reads config from the function entry module itself (a
// re-exported config is ignored — routes come up null), so both are
// declared here directly, mirroring netlify/functions/distribution.mjs.
import mzpmApi from "../../functions-src/mzpm-api.mjs";

export const config = {
  path: "/mzpm/api/*",
};

export default mzpmApi;
