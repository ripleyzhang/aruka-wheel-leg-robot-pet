import { authenticateDevice } from "@/lib/device/auth";
import { fail,ok } from "@/lib/api/responses";
import { deviceCommands } from "@/lib/services/device.service";
export async function GET(request:Request){try{const device=await authenticateDevice(request);return ok({commands:await deviceCommands(device.id,new URL(request.url).searchParams.get("kind")==="reminders"),poll_after_seconds:60});}catch(e){return fail(e);}}
