import { body,fail,ok } from "@/lib/api/responses";
import { taskId,updateTaskSchema } from "@/lib/validation/task";
import * as tasks from "@/lib/services/task.service";
import { connection } from "next/server";
type Context={params:Promise<{id:string}>};
export async function GET(_request:Request,{params}:Context){try{await connection();return ok(await tasks.getTask(taskId.parse((await params).id)));}catch(e){return fail(e);}}
export async function PATCH(request:Request,{params}:Context){try{return ok(await tasks.updateTask(taskId.parse((await params).id),updateTaskSchema.parse(await body(request))));}catch(e){return fail(e);}}
export async function DELETE(_request:Request,{params}:Context){try{return ok(await tasks.deleteTask(taskId.parse((await params).id)));}catch(e){return fail(e);}}
