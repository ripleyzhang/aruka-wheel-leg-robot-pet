import { fail,ok } from "@/lib/api/responses";
import { emptyBodySchema,rewardId } from "@/lib/validation/reward";
import { body } from "@/lib/api/responses";
import { redeemReward } from "@/lib/services/reward.service";
type Context={params:Promise<{id:string}>};
export async function POST(request:Request,{params}:Context){try{if(request.body)emptyBodySchema.parse(await body(request));return ok(await redeemReward(rewardId.parse((await params).id)));}catch(e){return fail(e);}}
