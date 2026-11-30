# Phase 3 task API

Aruka is a public classroom demonstration without user authentication. Visitors share the same task board. All routes return `{success:true,data:...}` or `{success:false,error:{code,message}}`, with `Cache-Control: no-store` on successful responses. The secret key stays on the server. Task responses include only the nine fields in `web/types/domain.ts`.

| Method | Path | Input | Response |
| --- | --- | --- | --- |
| GET | `/api/tasks` | none | all non-deleted tasks, deterministic order |
| POST | `/api/tasks` | title, category, optional due/scheduled/reminder, reward_points | created task, 201 |
| GET | `/api/tasks/:id` | UUID path | task or 404 |
| PATCH | `/api/tasks/:id` | title, category, due_date, scheduled_date, reminder_time, reward_points | edited task |
| DELETE | `/api/tasks/:id` | UUID path | `{deleted:true}`; historical ledger retained |
| POST | `/api/tasks/:id/start` | UUID path | active task; previous active task reset |
| POST | `/api/tasks/:id/complete` | UUID path | `{task,points_balance}`; idempotent atomic award |
| PATCH | `/api/tasks/reorder` | see below | `{reordered:true}` |
| GET | `/api/points/balance` | none | `{balance:number}` from ledger RPC |

Reorder body:

```json
{
  "task_id":"00000000-0000-4000-8000-000000000001",
  "target_category":"work",
  "before_id":null,
  "expected_source_ids":["00000000-0000-4000-8000-000000000001"],
  "expected_target_ids":[]
}
```

The expected arrays contain **all** current non-deleted tasks in source and destination categories, including cards hidden by status filtering, ordered by `(sort_order,id)`. `before_id:null` appends. A stale snapshot returns 409 and the client refetches. Manual ordering alone changes stored sort orders. Date and point sorts only change presentation.

Validation rejects unknown keys, invalid UUIDs, impossible calendar dates, datetimes without an offset, empty or overlong titles, negative or non-integer points, and oversized or duplicate reorder arrays. Points are capped at PostgreSQL `int4` maximum 2,147,483,647. Ordinary request bodies are capped at 8 KiB and reorder bodies at 128 KiB. Errors are mapped to 400 validation, 404 not found, 409 conflict, 503 database network unavailable, or 500 internal; raw database messages are not exposed.

The website currently makes no reward or device API requests. Reward cards are labeled preview and cannot redeem; the Robot Monitor remains simulated.
