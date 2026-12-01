import { z } from "zod";
import { authenticateDevice } from "@/lib/device/auth";
import { fail, ok } from "@/lib/api/responses";
import { getNextPendingTask } from "@/lib/services/task.service";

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
    return ok({ task: await getNextPendingTask(after) });
  } catch (error) {
    return fail(error);
  }
}
