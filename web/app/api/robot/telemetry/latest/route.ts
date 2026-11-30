import { connection } from "next/server";
import { fail,ok } from "@/lib/api/responses";
import { latestTelemetry } from "@/lib/services/device.service";
export async function GET(){try{await connection();return ok(await latestTelemetry());}catch(e){return fail(e);}}
