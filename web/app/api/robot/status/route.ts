import { connection } from "next/server";
import { fail,ok } from "@/lib/api/responses";
import { robotStatus } from "@/lib/services/device.service";
export async function GET(){try{await connection();return ok(await robotStatus());}catch(e){return fail(e);}}
