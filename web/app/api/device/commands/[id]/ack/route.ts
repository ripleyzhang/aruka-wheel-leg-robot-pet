import { authenticateDevice } from "@/lib/device/auth";
import { commandIdSchema } from "@/lib/device/validation";
import { fail,ok } from "@/lib/api/responses";
import { acknowledgeCommand } from "@/lib/services/device.service";
export async function POST(request:Request,{params}:{params:Promise<{id:string}>}){try{const device=await authenticateDevice(request);return ok(await acknowledgeCommand(device.id,commandIdSchema.parse((await params).id)));}catch(e){return fail(e);}}
