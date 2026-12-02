import { authenticateDevice } from "@/lib/device/auth";
import { commandIdSchema } from "@/lib/device/validation";
import { fail,ok } from "@/lib/api/responses";
import { acknowledgeCommand,grantReminderPlayback } from "@/lib/services/device.service";
export async function POST(request:Request,{params}:{params:Promise<{id:string}>}){try{const device=await authenticateDevice(request);const id=commandIdSchema.parse((await params).id);return ok(await (new URL(request.url).searchParams.get("phase")==="start"?grantReminderPlayback(device.id,id):acknowledgeCommand(device.id,id)));}catch(e){return fail(e);}}
