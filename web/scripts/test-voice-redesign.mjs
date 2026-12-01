// Run only against a disposable, freshly migrated local Supabase instance.
import { randomBytes, randomUUID } from "node:crypto";
import assert from "node:assert/strict";
import { createClient } from "@supabase/supabase-js";
import { WebSocket } from "undici";

const url = process.env.NEXT_PUBLIC_SUPABASE_URL;
const key = process.env.SUPABASE_SECRET_KEY;
if (!url || !key || !["localhost", "127.0.0.1", "[::1]"].includes(new URL(url).hostname)) {
  throw new Error("Configure a disposable local Supabase URL and server key.");
}
const db = createClient(url, key, {
  auth: { persistSession: false, autoRefreshToken: false, detectSessionInUrl: false },
  realtime: { transport: WebSocket },
});
async function result(request) {
  const { data, error } = await request;
  if (error) throw new Error(`${error.code}: ${error.message}`);
  return data;
}
const rpc = (name, args) => result(db.rpc(name, args));
const categoryOrder = { coursework: 0, daily_life: 1, work: 2 };
const follows = (row, cursor) => categoryOrder[row.category] > categoryOrder[cursor.category]
  || (row.category === cursor.category && (row.sort_order > cursor.sort_order
    || (row.sort_order === cursor.sort_order && row.id.toLowerCase() > cursor.id.toLowerCase())));
async function next(cursor = null) {
  const rows = await result(db.from("tasks").select("id,title,category,sort_order,status")
    .eq("status", "pending").is("deleted_at", null)
    .order("category").order("sort_order").order("id").range(0, 9999));
  return rows.sort((a, b) => categoryOrder[a.category] - categoryOrder[b.category]
    || a.sort_order - b.sort_order || a.id.localeCompare(b.id))
    .find((row) => !cursor || follows(row, cursor)) ?? null;
}
assert.deepEqual(await result(db.from("rewards").select("id").limit(1)), [], "use a fresh fixture database");
assert.equal(await rpc("get_points_balance"), 0);
assert.deepEqual(await result(db.from("tasks").select("id").limit(1)), [], "use a fresh fixture database");
assert.equal(await next(), null);
const device = randomUUID();
await result(db.from("robot_devices").insert({
  id: device, device_name: "Voice integration fixture", device_token_hash: randomBytes(32).toString("hex"),
}));
const redeem = (id) => rpc("voice_redeem_first", { p_device_id: device, p_operation_id: id });
const emptyRequest = randomUUID();
assert.equal((await redeem(emptyRequest)).reward, null);

const tasks = [
  { category: "coursework", sort_order: 4 },
  { category: "coursework", sort_order: 4 },
  { category: "work", sort_order: 0 },
  { category: "daily_life", sort_order: 0 },
  { category: "daily_life", sort_order: 1 },
  { category: "daily_life", sort_order: 2 },
].map((entry, i) => ({ id: randomUUID(), title: `Task ${i}`, ...entry, reward_points: 5 }));
await result(db.from("tasks").insert(tasks));
const orderedTasks = [...tasks].sort((a, b) => categoryOrder[a.category] - categoryOrder[b.category]
  || a.sort_order - b.sort_order
  || (a.id.toLowerCase() < b.id.toLowerCase() ? -1 : a.id.toLowerCase() > b.id.toLowerCase() ? 1 : 0));
let cursor = await next();
assert.equal(cursor.id, orderedTasks[0].id);
// Concurrent Website deletion does not invalidate the captured ordering key.
await rpc("delete_task", { p_id: cursor.id });
for (const expected of orderedTasks.slice(1)) {
  cursor = await next(cursor);
  assert.equal(cursor.id, expected.id);
  assert.equal(cursor.status, "pending");
}
assert.equal(await next(cursor), null);
assert.equal((await next()).id, orderedTasks[1].id);

const id = orderedTasks[1].id;
await Promise.all([
  rpc("complete_task", { task_id: id }),
  rpc("complete_task_with_feedback", { p_task_id: id }),
]);
assert.equal((await result(db.from("reward_transactions").select("id").eq("task_id", id))).length, 1);
assert.equal(await rpc("get_points_balance"), 5);

const expensive = randomUUID(), affordable = randomUUID(), other = randomUUID();
await result(db.from("rewards").insert([
  { id: expensive, title: "Expensive", sort_order: 0, points_cost: 100 },
  { id: affordable, title: "Affordable", sort_order: 1, points_cost: 4 },
  { id: other, title: "Other", sort_order: 2, points_cost: 4 },
]));
assert.equal((await redeem(emptyRequest)).reward, null, "empty outcome is replayed");
assert.equal(await rpc("reorder_rewards", {
  p_expected_ids: [expensive, affordable, other],
  p_ordered_ids: [expensive, other, affordable],
}), true);
await assert.rejects(rpc("reorder_rewards", {
  p_expected_ids: [expensive, affordable, other],
  p_ordered_ids: [affordable, other, expensive],
}), /40001/);
await assert.rejects(rpc("reorder_rewards", {
  p_expected_ids: [expensive, other, affordable],
  p_ordered_ids: [expensive, other, other],
}), /22023/);
const operation = randomUUID();
const [first, duplicate] = await Promise.all([redeem(operation), redeem(operation)]);
assert.equal(first.reward.id, other);
assert.deepEqual(first, duplicate);
assert.equal((await redeem(randomUUID())).reward, null);
assert.equal(await rpc("get_points_balance"), 1);

await rpc("complete_task", { task_id: orderedTasks[2].id });
const [voice, website] = await Promise.all([
  redeem(randomUUID()), rpc("redeem_reward_with_feedback", { p_reward_id: affordable }),
]);
assert.equal(website.reward.id, affordable);
assert.ok(!voice.reward || voice.reward.id === affordable);
assert.equal((await result(db.from("reward_transactions").select("id").eq("reward_id", affordable))).length, 1);
assert.equal(await rpc("get_points_balance"), 2);
const exact = await rpc("create_reward", { p_title: "Exact balance", p_points_cost: 2 });
assert.equal((await redeem(randomUUID())).reward.id, exact.id);
assert.equal(await rpc("get_points_balance"), 0);
assert.equal((await redeem(randomUUID())).reward, null);
console.log("Supabase table-query navigation, idempotent completion, ordered redemption, replay and Website concurrency passed.");
