import { fail,ok } from "@/lib/api/responses";
import { pointsBalance } from "@/lib/services/points.service";
import { connection } from "next/server";
export async function GET(){try{await connection();return ok({balance:await pointsBalance()});}catch(e){return fail(e);}}
