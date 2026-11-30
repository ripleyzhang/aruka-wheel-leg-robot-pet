import { authenticateDevice } from "@/lib/device/auth";
import { fail,ok } from "@/lib/api/responses";
import { listTasks } from "@/lib/services/task.service";
export async function GET(request:Request){try{await authenticateDevice(request);const tasks=await listTasks();return ok({active:tasks.find(t=>t.status==="in_progress")??null,pending:tasks.filter(t=>t.status==="pending")});}catch(e){return fail(e);}}
