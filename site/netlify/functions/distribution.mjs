import { createService } from "../../server/distribution.mjs";
const service = createService();
export default (request, context) =>
  service.handle(request, { ip: context.ip });
export const config = {
  path: [
    "/api/releases",
    "/api/releases/*",
    "/api/health",
    "/latest.json",
    "/latest/*.bin",
    "/:version/metadata.json",
    "/:version/*.bin",
  ],
  preferStatic: true,
  excludedPath: ["/install/*"],
  rateLimit: {
    windowLimit: 240,
    windowSize: 60,
    aggregateBy: ["ip", "domain"],
  },
};
