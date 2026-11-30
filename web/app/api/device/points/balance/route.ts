import { authenticateDevice } from "@/lib/device/auth";
import { fail,ok } from "@/lib/api/responses";
import { pointsBalance } from "@/lib/services/points.service";
export async function GET(request:Request){try{await authenticateDevice(request);return ok({balance:await pointsBalance()});}catch(e){return fail(e);}}
