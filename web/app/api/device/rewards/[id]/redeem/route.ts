import { authenticateDevice } from "@/lib/device/auth";
import { fail,ok } from "@/lib/api/responses";
import { rewardId } from "@/lib/validation/reward";
import { redeemRewardForDevice } from "@/lib/services/reward.service";
export async function POST(request:Request,{params}:{params:Promise<{id:string}>}){try{await authenticateDevice(request);return ok(await redeemRewardForDevice(rewardId.parse((await params).id)));}catch(e){return fail(e);}}
