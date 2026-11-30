import { body,fail,ok } from "@/lib/api/responses";
import { rewardId,updateRewardSchema } from "@/lib/validation/reward";
import * as rewards from "@/lib/services/reward.service";
import { connection } from "next/server";
type Context={params:Promise<{id:string}>};
export async function GET(_request:Request,{params}:Context){try{await connection();return ok(await rewards.getReward(rewardId.parse((await params).id)));}catch(e){return fail(e);}}
export async function PATCH(request:Request,{params}:Context){try{return ok(await rewards.updateReward(rewardId.parse((await params).id),updateRewardSchema.parse(await body(request))));}catch(e){return fail(e);}}
export async function DELETE(_request:Request,{params}:Context){try{return ok(await rewards.deleteReward(rewardId.parse((await params).id)));}catch(e){return fail(e);}}
