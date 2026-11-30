# Phase 2 implementation report

## Scope and files

Implemented two versioned migrations: the foundation defines eight tables, seven enums, constraints, indexes, triggers, RLS/grants, and four atomic RPCs; the follow-up adds two reminder foreign-key indexes identified by the performance advisor. Added `supabase/config.toml`, `supabase/seed.sql`, `supabase/tests/integrity.sql`, `web/lib/supabase/server.ts`, `web/types/database.ts` (generated from the migrated hosted schema), `web/scripts/check-db.mjs`, `web/scripts/test-db.mjs`, and this report plus `DATABASE_SCHEMA.md` and `BACKEND_ARCHITECTURE.md`. Updated root `.gitignore`, `web/package.json`, lockfile, and the app shell's simulated-data badge. The Phase 1 mock provider and both UI routes remain in place. Firmware was not edited; Phase 3 APIs were not started; no authentication was added.

## Verification status

| Check | Result |
| --- | --- |
| Hosted project inspection | Project `aruka` (`nhhnbiqbgaxgzpkntdwf`) was active, with zero public application tables and zero tracked migrations before deployment. |
| Local migration and SQL integrity tests | Not executed. Docker daemon unavailable; installed CLI fails attempting to write its telemetry file outside the workspace. |
| Concurrent completion/redemption tests | Prepared as `web/scripts/test-db.mjs`; not executed because the disposable local stack is unavailable. Hosted rollback transactions tested sequential idempotency only. |
| Server-side connection | `npm run check:db` attempted against the configured project; direct network access failed in this sandbox. The equivalent `service_role` SQL read and balance RPC succeeded through the connected database tool. The JavaScript client has not been confirmed over HTTP. |
| Generated DB types | `web/types/database.ts` generated from the migrated hosted schema (eight tables, four RPCs); type checking passed. |
| Hosted migration | Approved and applied; migration history versions `20261130001604` and `20261130001837` match the local filenames. Eight tables visible with RLS enabled; no application records or fixture ledger entries remain. |
| Hosted integration tests | Two rollback transactions passed task/reward integrity, start/complete/redeem, duplicate request, ledger amount, zero-point task, reminder cancellation, finite telemetry, IP, JSON, foreign-key and duplicate telemetry checks. Tests left the database empty. |
| Hosted security tests | Catalog inspection found eight RLS flags, zero ownership columns, no `anon` table or RPC grants, and service-role RPC access. Actual `SET ROLE anon` task read returned permission denied. Restricted-key HTTP test remains unexecuted due network access. |
| Hosted advisors | Security: eight intentional “RLS enabled no policy” info notices plus unrelated Supabase Auth password warning. Performance: foreign-key index warnings resolved in second migration; new indexes are unused because the database is empty. |
| Website lint/TypeScript/build | `npm run lint`, `tsc --noEmit`, and `npm run build` passed with Node 20.19.6. Build emitted static `/` and `/robot` routes. |
| Live website regression | Could not run an HTTP/browser test: the sandbox denied local port binding (`EPERM`). Phase 1 components and mock provider were preserved; only the demo badge text changed. |

The migration creates no `auth.users` reference, user ownership fields, extra sensor values, or public RLS policies. It grants data and RPC access to `service_role`, with no `anon` or `authenticated` access. The site is still a public classroom demo; future public website APIs will let visitors manipulate the same shared demonstration state.

## Deployment

The approved migration was applied to the existing `aruka` project. The initial migration and follow-up index migration are additive; neither removes application records. The database is still empty. Rerun `npm run check:db` and the restricted-key HTTP tests in a network-enabled environment. Seed data is optional and requires separate explicit instruction for hosted loading.

## Limitations

The installed CLI could not execute because it attempted to write its telemetry file outside writable roots, so the migration files and configuration were created directly. The local database was unavailable, and fresh-local-database reproducibility and actual concurrent requests remain unverified. Hosted SQL tests passed in rollback transactions. The server-only module has no production callers in Phase 2. The transaction-local guard prevents accidental privileged writes; possession of the server secret remains full trusted access. The physical robot is disconnected, and all displayed readings and task interactions remain simulated.
