import { z } from "zod";
import { authenticateDevice } from "@/lib/device/auth";
import { AppError, body, dbError, fail, ok } from "@/lib/api/responses";
import { getDatabase } from "@/lib/supabase/server";

const input = z.strictObject({ operation_id: z.uuid() });

export async function POST(request: Request) {
  try {
    const device = await authenticateDevice(request);
    const { operation_id } = input.parse(await body(request, 256));
    const { data, error } = await getDatabase().rpc("voice_redeem_first", {
      p_device_id: device.id,
      p_operation_id: operation_id,
    });
    if (error?.code === "PGRST202" || error?.code === "42883" || error?.code === "42P01") {
      console.error("Voice redemption schema unavailable", { code: error.code });
      throw new AppError("VOICE_REDEMPTION_NOT_READY", "Voice redemption is not available yet.", 503);
    }
    if (error) dbError(error);
    return ok(data);
  } catch (error) {
    return fail(error);
  }
}
