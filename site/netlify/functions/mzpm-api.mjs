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
  // Same shape as the proven-working distribution function: path array +
  // preferStatic (no static files exist under /mzpm/api, so the function
  // always runs).
  path: ["/mzpm/api/*"],
  preferStatic: true,
};

export default mzpmApi;
