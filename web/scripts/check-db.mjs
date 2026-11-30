// Run: node --env-file=.env.local scripts/check-db.mjs (Node 20.12+).
// This is a local, read-only check; it never exposes an HTTP endpoint or secrets.
import { createClient } from "@supabase/supabase-js";
import { WebSocket } from "undici";

const url = process.env.NEXT_PUBLIC_SUPABASE_URL;
const key = process.env.SUPABASE_SECRET_KEY;
if (!url || !key) {
  console.error("Missing database configuration. Check .env.local (URL and server secret key).");
  process.exitCode = 1;
} else {
  const db = createClient(url, key, {
    auth: { persistSession: false, autoRefreshToken: false, detectSessionInUrl: false },
    realtime: { transport: WebSocket },
  });
  try {
    const { error: schemaError } = await db.from("tasks").select("id").limit(1);
    if (schemaError) throw new Error(schemaError.message.includes("fetch failed")
      ? "Database network connection failed; check network access and project URL."
      : `Schema/permissions unavailable (${schemaError.code || "unknown"}).`);
    const { error: rpcError, data } = await db.rpc("get_points_balance");
    if (rpcError || typeof data !== "number") throw new Error(`Balance RPC unavailable (${rpcError?.code ?? "invalid result"}).`);
    console.log("Server-side database connection, tasks schema, and balance RPC verified.");
  } catch (error) {
    console.error(error instanceof Error ? error.message : "Database check failed.");
    process.exitCode = 1;
  }
}
