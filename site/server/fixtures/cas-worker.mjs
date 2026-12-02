// Test-only independent SDK worker against the local HTTP/SQLite fixture.
import { parentPort, workerData } from "node:worker_threads";
import { once } from "node:events";
import NxDB from "nxmirror-db";
const db = await NxDB.connect({
  databaseId: workerData.databaseId,
  password: workerData.password,
  apiBase: workerData.apiBase,
  retries: 0,
  timeoutMs: 3000,
});
const go = once(parentPort, "message");
parentPort.postMessage("ready");
await go;
const result = await db.query(
  "UPDATE mozhi_distribution_probes_v2 SET revision=revision+1,owner=? WHERE id=? AND revision=0 RETURNING id,revision,owner",
  [workerData.owner, workerData.id],
);
parentPort.postMessage(result);
parentPort.close();
