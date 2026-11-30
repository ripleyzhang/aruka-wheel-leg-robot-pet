// Destructive fixture test for a disposable LOCAL Supabase stack only.
// Run after migrations: node --env-file=.env.local scripts/test-db.mjs
import { randomUUID } from "node:crypto";
import { createClient } from "@supabase/supabase-js";
import { WebSocket } from "undici";

const url = process.env.NEXT_PUBLIC_SUPABASE_URL;
const secret = process.env.SUPABASE_SECRET_KEY;
const publishable = process.env.NEXT_PUBLIC_SUPABASE_PUBLISHABLE_KEY;
if (!url || !secret || !publishable || !["localhost", "127.0.0.1"].includes(new URL(url).hostname)) {
  throw new Error("Tests require a disposable local Supabase URL and all three configured keys.");
}
const options = { auth: { persistSession: false, autoRefreshToken: false, detectSessionInUrl: false }, realtime: { transport: WebSocket } };
const admin = createClient(url, secret, options);
const anon = createClient(url, publishable, options);
function check(ok, label) { if (!ok) throw new Error(`Failed: ${label}`); }
async function result(promise, label) { const { data, error } = await promise; if (error) throw new Error(`${label}: ${error.code || error.message}`); return data; }
const task = randomUUID();
const [created] = await result(admin.from("tasks").insert({ id:task,title:"Concurrent demo",category:"coursework",sort_order:0,reward_points:40 }).select(), "create task");
check(created.id===task,"task created");
const device = randomUUID(), sampleReward = randomUUID();
await result(admin.from("robot_devices").insert({id:device,device_name:"Fixture device",device_token_hash:"fictional-test-hash"}),"create device");
await result(admin.from("rewards").insert({id:sampleReward,title:"Fixture reward",points_cost:100,sort_order:2}),"create sample reward");
const deniedRead = await anon.from("tasks").select("id").eq("id",task);
check(!!deniedRead.error || deniedRead.data?.length===0,"anon task read denied");
for (const [label, call] of [
  ["task write", () => anon.from("tasks").insert({title:"Intrusion",category:"work",sort_order:0})],
  ["reward read", () => anon.from("rewards").select("id").eq("id",sampleReward)],
  ["ledger write", () => anon.from("reward_transactions").insert({transaction_type:"task_completed",amount:1,task_id:task})],
  ["telemetry write", () => anon.from("robot_telemetry").insert({device_id:randomUUID(),recorded_at:new Date().toISOString()})],
  ["device token read", () => anon.from("robot_devices").select("device_token_hash").eq("id",device)],
  ["complete RPC", () => anon.rpc("complete_task",{task_id:task})],
  ["redeem RPC", () => anon.rpc("redeem_reward",{reward_id:randomUUID()})],
  ["balance RPC", () => anon.rpc("get_points_balance")],
  ["start RPC", () => anon.rpc("start_task",{task_id:task})],
]) {
  const {data,error} = await call();
  check(!!error || (Array.isArray(data) && data.length===0),`anon ${label} denied`);
}

const completions = await Promise.all([admin.rpc("complete_task",{task_id:task}),admin.rpc("complete_task",{task_id:task})]);
check(completions.every(x=>!x.error),"concurrent completion idempotent");
const entries = await result(admin.from("reward_transactions").select("id").eq("task_id",task),"completion ledger");
check(entries.length===1,"one completion transaction");
const first = randomUUID(), second = randomUUID();
await result(admin.from("rewards").insert([
  {id:first,title:"Concurrent reward one",points_cost:30,sort_order:0},
  {id:second,title:"Concurrent reward two",points_cost:30,sort_order:1},
]),"create rewards");
const redemptions = await Promise.all([admin.rpc("redeem_reward",{reward_id:first}),admin.rpc("redeem_reward",{reward_id:second})]);
check(redemptions.filter(x=>!x.error).length===1,"only one concurrent redemption");
const balance = await result(admin.rpc("get_points_balance"),"balance");
check(balance===10,"balance never negative");
console.log("Local anonymous access, concurrent completion, concurrent redemption, and ledger tests passed.");
