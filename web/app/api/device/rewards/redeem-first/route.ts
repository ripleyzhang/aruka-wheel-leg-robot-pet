import { z } from "zod";
import { authenticateDevice } from "@/lib/device/auth";
import { AppError, body, dbError, fail, ok } from "@/lib/api/responses";
import { getDatabase } from "@/lib/supabase/server";

const input = z.strictObject({ operation_id: z.uuid() });

export async function POST(request: Request) {
  let operationId: string | undefined;
  let stage = "authenticate";
  try {
    const device = await authenticateDevice(request);
    stage = "validate";
    const { operation_id } = input.parse(await body(request, 256));
    operationId = operation_id;
    stage = "rpc";
    const metadata = { operationId, revision: process.env.VERCEL_GIT_COMMIT_SHA?.slice(0, 12) };
    console.info("voice_redemption.request", metadata);
    const { data, error } = await getDatabase().rpc("voice_redeem_first", {
      p_device_id: device.id,
      p_operation_id: operation_id,
    });
    if (error) console.error("voice_redemption.rpc_error", { ...metadata, code: error.code });
    if (error?.code === "PGRST202" || error?.code === "42883" || error?.code === "42P01") {
      throw new AppError("VOICE_REDEMPTION_NOT_READY", "Voice redemption is not available yet.", 503);
    }
    if (error) dbError(error);
    console.info("voice_redemption.result", { ...metadata, hasReward: Boolean(
      data && typeof data === "object" && !Array.isArray(data) && data.reward
    ) });
    return ok(data);
  } catch (error) {
    const response = fail(error);
    console.warn("voice_redemption.response_error", { operationId, stage, status: response.status });
    return response;
  }
}
