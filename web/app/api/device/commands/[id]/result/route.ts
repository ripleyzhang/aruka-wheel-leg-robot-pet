import { authenticateDevice } from "@/lib/device/auth";
import { commandIdSchema,commandResultSchema } from "@/lib/device/validation";
import { body,fail,ok } from "@/lib/api/responses";
import { finishCommand } from "@/lib/services/device.service";
export async function POST(request:Request,{params}:{params:Promise<{id:string}>}){try{const device=await authenticateDevice(request);const value=commandResultSchema.parse(await body(request));return ok(await finishCommand(device.id,commandIdSchema.parse((await params).id),value.status,value.result));}catch(e){return fail(e);}}
