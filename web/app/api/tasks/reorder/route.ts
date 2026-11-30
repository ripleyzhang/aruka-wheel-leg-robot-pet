import { body,fail,ok } from "@/lib/api/responses";
import { reorderTaskSchema } from "@/lib/validation/task";
import { reorderTasks } from "@/lib/services/task.service";
export async function PATCH(request:Request){try{return ok(await reorderTasks(reorderTaskSchema.parse(await body(request,131072))));}catch(e){return fail(e);}}
