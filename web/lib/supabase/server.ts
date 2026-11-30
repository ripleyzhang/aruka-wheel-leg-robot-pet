import "server-only";
import { createClient, type SupabaseClient } from "@supabase/supabase-js";
import { WebSocket } from "undici";
import type { Database } from "@/types/database";

let client: SupabaseClient<Database> | undefined;

/** Trusted server code only. Never pass this client or its key into a Client Component. */
export function getDatabase(): SupabaseClient<Database> {
  const url = process.env.NEXT_PUBLIC_SUPABASE_URL;
  const key = process.env.SUPABASE_SECRET_KEY;
  if (!url || !key) throw new Error("Database configuration is incomplete: check server environment variables.");
  if (!client) {
    client = createClient<Database>(url, key, {
      auth: { persistSession: false, autoRefreshToken: false, detectSessionInUrl: false },
      realtime: { transport: WebSocket as unknown as typeof globalThis.WebSocket }, // SDK constructs Realtime even though Phase 2 never subscribes.
    });
  }
  return client;
}
