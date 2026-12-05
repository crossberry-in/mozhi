// mzpm Cloud registry API — Netlify function wrapper.
// Implementation lives in site/functions-src/mzpm-api.mjs (+ mzpm/* modules)
// and is bundled by Netlify's esbuild (nxmirror-db stays an external module).
//
// Platform notes (both learned the hard way on this site):
//  - `export *` does not forward a default export.
//  - The handler must be a locally-defined function in this entry module:
//    re-exporting an imported binding as `default` registers the function
//    but breaks handler detection (requests fall through to the static 404).
//    This mirrors netlify/functions/distribution.mjs.
//  - The NADR extractor only reads config from the entry module itself.
import mzpmApi from "../../functions-src/mzpm-api.mjs";

export const config = {
  // Same shape as the proven-working distribution function: path array +
  // preferStatic (no static files exist under /mzpm/api, so the function
  // always runs).
  path: ["/mzpm/api/*"],
  preferStatic: true,
};

export default async (request, context) =>
  mzpmApi(request, context);
