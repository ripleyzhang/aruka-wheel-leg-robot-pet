import { z } from "zod";
import { authenticateDevice } from "@/lib/device/auth";
import { dbError, fail, ok } from "@/lib/api/responses";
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
    if (error) dbError(error);
    return ok({ task: data });
  } catch (error) {
    return fail(error);
  }
}
