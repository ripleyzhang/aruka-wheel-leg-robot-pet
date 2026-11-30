import { fail,ok } from "@/lib/api/responses";
import { taskId } from "@/lib/validation/task";
import { startTask } from "@/lib/services/task.service";
export async function POST(_request:Request,{params}:{params:Promise<{id:string}>}){try{return ok(await startTask(taskId.parse((await params).id)));}catch(e){return fail(e);}}
