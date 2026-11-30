import { body,fail,ok } from "@/lib/api/responses";
import { createRewardSchema,emptyQuerySchema } from "@/lib/validation/reward";
import * as rewards from "@/lib/services/reward.service";
import { connection } from "next/server";

export async function GET(request:Request){try{await connection();emptyQuerySchema.parse(Object.fromEntries(new URL(request.url).searchParams.entries()));return ok(await rewards.listRewards());}catch(e){return fail(e);}}
export async function POST(request:Request){try{return ok(await rewards.createReward(createRewardSchema.parse(await body(request))),201);}catch(e){return fail(e);}}
