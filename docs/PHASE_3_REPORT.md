# Phase 3 implementation report

## Implementation

Database-backed task service and points service, fixed Next.js API routes, strict input validation, TanStack Query hooks with focus/reconnect refetch and visible-page 15-second polling, loading/error/retry/pending UI, real ledger balance, persistent manual ordering, cross-category moves, and compare-and-swap protection against stale reorders. Phase 1 layout remains. The old mock task provider and unused mock task components were removed. Rewards are clearly labeled static previews with redemption disabled; Robot Monitor is still simulated. No login, browser Supabase client, reward API, device API, or firmware change.

Migration: `supabase/migrations/20261130010409_task_management_operations.sql` adds four server-only task RPCs. It does not modify either Phase 2 migration. New task fields, ordering and soft deletion are atomic under the existing global advisory lock. Completed-task points cannot be edited. The points balance remains the sum of the ledger.

## Verification and deployment

The existing hosted project `aruka` (`nhhnbiqbgaxgzpkntdwf`) had zero tasks and zero ledger entries at inspection. With user approval, Phase 3 migration version `20261130010409` was deployed after Phase 2 versions `20261130001604` and `20261130001837`. `web/types/database.ts` was regenerated from the migrated schema; its nullable SQL RPC arguments are marked nonnullable by type generation, so the service casts those argument objects at that boundary while still using typed RPC names and results.

`npm run lint`, `tsc --noEmit`, and `npm run build` all passed again after type regeneration using Node 20.19.6. Build emits dynamic task and points API routes plus `/` and `/robot`. `supabase/tests/phase3_rollback.sql` passed on the hosted database, covering create, edit, reorder, cross-category move, stale conflict, completion, zero-point completion, soft delete and ledger preservation. All fixture rows were rolled back; a subsequent read confirmed 0 tasks, 0 ledger entries and balance 0. `anon` has no create/reorder RPC execution grant, while `service_role` does. API and browser interaction tests cannot run against localhost in the current sandbox because port binding is denied, and direct HTTP access to hosted Supabase is blocked. Real concurrent HTTP completion remains untested; no persistent fixtures were created. Website code was not committed, pushed or deployed.

## Hosted test procedure after approval

1. The migration, generated types, grants and rollback SQL checks are complete. The performance advisor reports only unused indexes while the database is empty.
2. For real simultaneous completion requests, obtain a separate opt-in for persistent fictional fixtures; the append-only ledger prevents ordinary hard cleanup. Do not reset or truncate the database.
3. On the user's Mac, run `cd web && npm run dev` and verify create, edit, move, complete, refresh persistence, empty/error states, reward preview, and robot simulation. No local Supabase instance is needed.

## Current limitations

This public classroom site has no visitor access control. Reward redemption remains disabled. Robot data remains simulated. Live API/browser and concurrent HTTP validation require a network-enabled environment; SQL rollback checks do not prove HTTP behavior.
