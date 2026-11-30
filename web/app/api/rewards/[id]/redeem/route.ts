import { fail,ok } from "@/lib/api/responses";
import { rewardId } from "@/lib/validation/reward";
import { redeemReward } from "@/lib/services/reward.service";
type Context={params:Promise<{id:string}>};
export async function POST(_request:Request,{params}:Context){try{return ok(await redeemReward(rewardId.parse((await params).id)));}catch(e){return fail(e);}}
