# Aruka V1 database schema

Aruka V1 is one shared classroom demonstration workspace. The website is public without user access protection. No application table contains a user ID, and no Supabase Auth object is used. The authoritative schema is [`supabase/migrations/20261130001604_aruka_single_workspace_foundation.sql`](../supabase/migrations/20261130001604_aruka_single_workspace_foundation.sql).

| Table | Purpose | Key integrity rules |
| --- | --- | --- |
| `tasks` | Three task quadrants | Nonblank title, nonnegative points/order, completion timestamp consistency, only one live in-progress task, soft deletion |
| `rewards` | One-time wishes | Positive cost, redemption timestamp consistency, soft deletion |
| `reward_transactions` | Shared signed points ledger | Positive task/negative reward entries, one entry per source, append-only |
| `robot_devices` | Robot identity placeholder | Nonblank name; nullable token hash reserved for Phase 5 |
| `robot_telemetry` | Hourly BME688/ToF/IP snapshots | Device and recorded time unique; humidity 0–100; nonnegative distance; finite readings; `inet` IP |
| `robot_events` | Independent runtime log | Nonblank module/type/message, object metadata |
| `robot_commands` | Future device command queue | Object payload/result, basic timestamp consistency |
| `task_reminders` | Future delivery tracking | Same-device command FK, one active reminder per task/device, due-pending index |

Seven enums constrain category, task/reward state, transaction type, log level, command state, and reminder state. Command types and module names remain text for future firmware expansion.

Indexes cover active task uniqueness, category/manual order, task status/dates/reminders, reward order, unique ledger sources, telemetry by device/time, logs by device/severity/module/time, pending commands, and pending reminders. Task and reward triggers update `updated_at` and reject direct completion/redemption or retroactive changes to awarded points/cost. The ledger trigger rejects direct insertion and all updates/deletes. RPCs use a transaction-local guard while making a controlled entry.

`get_points_balance()` sums the ledger; zero-point tasks create no transaction. All three changing RPCs first acquire advisory transaction lock `(84021, 1)`, then row locks. `complete_task` and `redeem_reward` are idempotent. `complete_task` cancels pending reminders; `redeem_reward` rejects insufficient balance without partial writes. The single lock serializes concurrent starts/completions/redemptions; unique indexes provide a second safeguard.

Date-only fields use PostgreSQL `date`; reminder/recording times use `timestamptz`. Telemetry IDs are generated `bigint` values and should be treated as decimal strings at JavaScript boundaries if they exceed the safe integer range. Other IDs are UUIDs. Deleted tasks and rewards remain in place for ledger history; future listings filter `deleted_at is null`.

All eight tables have RLS enabled. There are no `anon` or `authenticated` policies, and their table/sequence/function privileges are revoked. The trusted `service_role` can access the specified objects and four RPCs through server-only code. The server's secret key bypasses RLS and must never enter client bundles or public responses. No view is created.

Phase 3 adds `create_task`, `update_task`, `delete_task`, and `reorder_tasks` in a separate migration. All use the existing advisory transaction lock; reordering compares full expected category orders before atomically moving and renumbering. The new functions grant execution only to `service_role`. Normal application mutations use these functions and the existing completion/start RPCs. The transaction-local guard is defense against accidental direct writes by the trusted role, not a security boundary against an attacker who has obtained the server secret.
