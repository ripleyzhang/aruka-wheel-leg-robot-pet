import { body,fail,ok } from "@/lib/api/responses";
import { createTaskSchema } from "@/lib/validation/task";
import * as tasks from "@/lib/services/task.service";
import { connection } from "next/server";
export async function GET(){try{await connection();return ok(await tasks.listTasks());}catch(e){return fail(e);}}
export async function POST(request:Request){try{return ok(await tasks.createTask(createTaskSchema.parse(await body(request))),201);}catch(e){return fail(e);}}
