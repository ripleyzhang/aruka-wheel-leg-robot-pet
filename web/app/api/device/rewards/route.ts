import { authenticateDevice } from "@/lib/device/auth";
import { fail,ok } from "@/lib/api/responses";
import { listRewards } from "@/lib/services/reward.service";
import { pointsBalance } from "@/lib/services/points.service";
export async function GET(request:Request){try{await authenticateDevice(request);const [rewards,balance]=await Promise.all([listRewards(),pointsBalance()]);return ok({rewards,balance});}catch(e){return fail(e);}}
