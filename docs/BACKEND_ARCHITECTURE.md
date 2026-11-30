# Backend architecture

Browser → public Next.js pages → fixed-purpose Next.js task/points HTTP routes → server-only services and Supabase client → PostgreSQL. The browser has no Supabase client and no direct database credentials. Phase 3 uses database tasks and points; rewards are previews and robot telemetry remains simulated.

The reusable client is [`web/lib/supabase/server.ts`](../web/lib/supabase/server.ts). Its `server-only` import blocks Client Component imports. It reads `NEXT_PUBLIC_SUPABASE_URL` and `SUPABASE_SECRET_KEY` at runtime and disables persistence, refresh, and URL session detection. `NEXT_PUBLIC_SUPABASE_PUBLISHABLE_KEY` is reserved for restricted-role verification. The installed SDK initializes a Realtime transport even without subscriptions, so the server provides Undici's WebSocket implementation for Node 20; no Realtime channel is opened.

Task route handlers validate and bound request bodies, allow only fixed fields and operations, sanitize errors, and never offer an arbitrary SQL/table proxy. Website visitors share the same demonstration state. Database grants and RLS prevent direct browser access to Supabase; they cannot distinguish visitors to a public Next.js endpoint. No login, password, session, cookie, account, or user ownership is used.

The eventual ESP32 integration will use a separate device token and fixed device API. The device token, command polling, ingestion, scheduler, and hardware integration are outside Phase 2. No real Wi-Fi credentials, token, or personal data belongs in seed fixtures.

## Local setup and verification

1. Run a local Supabase stack when Docker and the CLI are available. Apply the versioned migration to a disposable local database. Do not reset the hosted database.
2. For SQL integrity checks run `psql -v ON_ERROR_STOP=1 -f supabase/tests/integrity.sql` against that disposable database. This script uses a transaction and rolls back.
3. Put local Supabase URL, publishable key, and secret key in ignored `web/.env.local`. In `web/`, run `npm run check:db` (read-only), then `npm run test:db` (writes disposable fixtures; refuses non-local URLs).
4. Generated types from the migrated hosted schema are checked in at `web/types/database.ts`; the server client uses `SupabaseClient<Database>`. Regenerate after future schema changes using the installed CLI's `gen types` command and check its help before running it.
5. To load fictional demonstration records explicitly, run `psql -v ON_ERROR_STOP=1 -f supabase/seed.sql` against the chosen database. Repeated IDs and idempotent RPCs avoid duplicate ledger awards; the file never deletes existing data. Automatic CLI seeding is disabled.

The local Docker daemon and CLI must both be operational before steps 1–4. Hosted migration requires a separate target review and explicit approval. Do not load fixtures into the hosted project by default.
