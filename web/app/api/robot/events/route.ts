import { connection } from "next/server";
import { z } from "zod";
import { fail,ok } from "@/lib/api/responses";
import { listRobotEvents } from "@/lib/services/device.service";
const querySchema=z.strictObject({level:z.enum(["DEBUG","INFO","WARN","ERROR"]).optional(),module:z.enum(["system","network","behavior","expression","voice","sensor","task","reward"]).optional(),limit:z.coerce.number().int().min(1).max(100).default(50),offset:z.coerce.number().int().min(0).max(10000).default(0)});
export async function GET(request:Request){try{await connection();const query=querySchema.parse(Object.fromEntries(new URL(request.url).searchParams));return ok(await listRobotEvents(query));}catch(e){return fail(e);}}
