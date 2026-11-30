import { fail,ok } from "@/lib/api/responses";
import { transactionQuerySchema } from "@/lib/validation/reward";
import { listTransactions } from "@/lib/services/reward.service";
import { connection } from "next/server";
export async function GET(request:Request){try{await connection();const params=Object.fromEntries(new URL(request.url).searchParams.entries());const {limit,offset}=transactionQuerySchema.parse(params);return ok(await listTransactions(limit,offset));}catch(e){return fail(e);}}
