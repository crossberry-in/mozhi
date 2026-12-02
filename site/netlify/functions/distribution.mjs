import { createService } from "../../server/distribution.mjs";
const service = createService();
export default (request, context) =>
  service.handle(request, { ip: context.ip });
export const config = {
  path: [
    "/api/releases",
    "/api/releases/*",
    "/api/health",
    "/api/database/health",
    "/apt/*",
    "/api/apt/*",
    "/latest.json",
    "/latest/*.bin",
    "/latest/*.tar.gz",
    "/:version/metadata.json",
    "/:version/*.bin",
    "/:version/*.tar.gz",
  ],
  preferStatic: true,
  excludedPath: ["/install/*"],
  rateLimit: {
    windowLimit: 240,
    windowSize: 60,
    aggregateBy: ["ip", "domain"],
  },
};
