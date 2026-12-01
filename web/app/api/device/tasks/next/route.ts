import { z } from "zod";
import { authenticateDevice } from "@/lib/device/auth";
import { AppError, dbError, fail, ok } from "@/lib/api/responses";
import { getDatabase } from "@/lib/supabase/server";

const cursor = z.strictObject({
  category: z.enum(["coursework", "work", "daily_life"]),
  sort_order: z.coerce.number().int().min(-2147483648).max(2147483647),
  id: z.uuid(),
});

export async function GET(request: Request) {
  try {
    await authenticateDevice(request);
    const params = new URL(request.url).searchParams;
    const after = params.size ? cursor.parse(Object.fromEntries(params)) : null;
    const { data, error } = await getDatabase().rpc("voice_next_task", {
      p_category: after?.category ?? null,
      p_sort_order: after?.sort_order ?? null,
      p_id: after?.id ?? null,
    });
    if (error) {
      console.error("voice_navigation.rpc_error", {
        code: error.code,
        hasCursor: after !== null,
        revision: process.env.VERCEL_GIT_COMMIT_SHA?.slice(0, 12),
      });
      if (error.code === "PGRST202" || error.code === "42883")
        throw new AppError("VOICE_NAVIGATION_NOT_READY", "Voice navigation is not available yet.", 503);
      dbError(error);
    }
    return ok({ task: data });
  } catch (error) {
    return fail(error);
  }
}
