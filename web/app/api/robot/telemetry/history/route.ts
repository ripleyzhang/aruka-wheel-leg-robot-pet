import { connection } from "next/server";
import { z } from "zod";
import { fail,ok } from "@/lib/api/responses";
import { telemetryHistory } from "@/lib/services/device.service";
const querySchema=z.strictObject({range:z.enum(["24h","7d"]).default("24h")});
export async function GET(request:Request){try{await connection();const query=querySchema.parse(Object.fromEntries(new URL(request.url).searchParams));const hours=query.range==="24h"?24:168;return ok({range:query.range,items:await telemetryHistory(hours)});}catch(e){return fail(e);}}
