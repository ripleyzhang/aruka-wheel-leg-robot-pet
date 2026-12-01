import { z } from "zod";
import { body, fail, ok } from "@/lib/api/responses";
import { reorderRewards } from "@/lib/services/reward.service";

const reorder = z.strictObject({
  expected_ids: z.array(z.uuid()).min(2),
  ordered_ids: z.array(z.uuid()).min(2),
});

export async function POST(request: Request) {
  try {
    const { expected_ids, ordered_ids } = reorder.parse(await body(request, 128 * 1024));
    return ok(await reorderRewards(expected_ids, ordered_ids));
  } catch (error) {
    return fail(error);
  }
}
