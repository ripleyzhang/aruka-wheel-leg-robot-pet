import { authenticateDevice } from "@/lib/device/auth";
import { eventsSchema } from "@/lib/device/validation";
import { body, fail, ok } from "@/lib/api/responses";
import { saveEvents, saveMonitorSnapshot } from "@/lib/services/device.service";

export async function POST(request: Request) {
  const receivedAt = new Date().toISOString();
  try {
    const device = await authenticateDevice(request);
    const payload = eventsSchema.parse(await body(request, 65536));
    const saved = payload.events.length ? await saveEvents(device.id, payload.events) : {accepted: 0, duplicates: 0};
    if ("snapshot" in payload) {
      await saveMonitorSnapshot(device.id, payload.snapshot, receivedAt);
    }
    return ok(saved);
  } catch (error) {
    return fail(error);
  }
}
