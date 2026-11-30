import { authenticateDevice } from "@/lib/device/auth";
import { eventsSchema } from "@/lib/device/validation";
import { body,fail,ok } from "@/lib/api/responses";
import { saveEvents } from "@/lib/services/device.service";
export async function POST(request:Request){try{const device=await authenticateDevice(request);const payload=eventsSchema.parse(await body(request,65536));return ok(await saveEvents(device.id,payload.events));}catch(e){return fail(e);}}
