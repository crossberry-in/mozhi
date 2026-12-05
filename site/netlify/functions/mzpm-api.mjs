// mzpm Cloud registry API — Netlify function wrapper.
// Implementation lives in site/functions-src/mzpm-api.mjs (+ mzpm/* modules)
// and is bundled by Netlify's esbuild (nxmirror-db stays an external module).
//
// Platform notes (all learned empirically on this site, see deploy history):
//  - `export *` does not forward a default export — re-export explicitly.
//  - A `config` export DEFINED IN THE ENTRY makes the platform route the
//    function through NADR — and that registration silently 404s for this
//    function (even the direct /.netlify/functions URL stops working).
//    A re-exported config is ignored by the NADR extractor, which keeps
//    the legacy function URL alive; netlify.toml redirects (official
//    /.netlify/functions form) then provide the /mzpm/api/* mounting.
import mzpmApi, { config } from "../../functions-src/mzpm-api.mjs";

export { config };
export default mzpmApi;
