import { authenticateDevice } from "@/lib/device/auth";
import { fail,ok } from "@/lib/api/responses";
import { taskId } from "@/lib/validation/task";
import { startTaskForDevice } from "@/lib/services/task.service";
export async function POST(request:Request,{params}:{params:Promise<{id:string}>}){try{await authenticateDevice(request);return ok(await startTaskForDevice(taskId.parse((await params).id)));}catch(e){return fail(e);}}
