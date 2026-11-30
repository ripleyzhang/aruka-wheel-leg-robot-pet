import { authenticateDevice } from "@/lib/device/auth";
import { telemetrySchema } from "@/lib/device/validation";
import { body,fail,ok } from "@/lib/api/responses";
import { saveTelemetry } from "@/lib/services/device.service";
export async function POST(request:Request){try{const device=await authenticateDevice(request);return ok(await saveTelemetry(device.id,telemetrySchema.parse(await body(request,8192))));}catch(e){return fail(e);}}
