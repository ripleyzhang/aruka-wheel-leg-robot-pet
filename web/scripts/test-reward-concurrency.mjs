// Hosted, persistent integration test. This creates real test rows and ledger events.
// Run only with an approved maintenance window and initial balance exactly 50.
const base = process.env.ARUKA_BASE_URL;
if (process.env.ARUKA_ALLOW_PERSISTENT_CONCURRENCY_TEST !== "YES" || process.env.ARUKA_NO_VISITORS !== "YES") {
  throw new Error("Set ARUKA_ALLOW_PERSISTENT_CONCURRENCY_TEST=YES and ARUKA_NO_VISITORS=YES only after approving persistent hosted test data and pausing visitors.");
}
if (!base) throw new Error("Set ARUKA_BASE_URL to the running Aruka application URL.");

async function request(path, method = "GET", body) {
  const response = await fetch(new URL(path, base), {
    method,
    headers: body === undefined ? undefined : { "content-type": "application/json" },
    body: body === undefined ? undefined : JSON.stringify(body),
    cache: "no-store",
  });
  const payload = await response.json();
  return { status: response.status, ...payload };
}
function check(condition, message) { if (!condition) throw new Error(`FAILED: ${message}`); }
async function balance() {
  const result = await request("/api/points/balance");
  check(result.success, "read points balance");
  return result.data.balance;
}
async function transactionRows() {
  const all = [];
  for (let offset = 0; offset <= 10000; offset += 100) {
    const page = await request(`/api/points/transactions?limit=100&offset=${offset}`);
    check(page.success, "read points transaction page");
    all.push(...page.data.items);
    if (!page.data.has_more) return all;
  }
  throw new Error("Transaction history exceeds the API's bounded 10,000 offset; inspect it manually before testing.");
}
async function createReward(title) {
  const result = await request("/api/rewards", "POST", { title, points_cost: 40 });
  check(result.status === 201 && result.success, `create ${title}`);
  return result.data.id;
}
async function deleteOwned(path) {
  const result = await request(path, "DELETE");
  check(result.success, `soft-delete test fixture ${path}`);
}

const startBalance = await balance();
check(startBalance === 50, `initial balance must be 50 (observed ${startBalance})`);
const stamp = new Date().toISOString();
const ownedRewards = [];
let ownedTask;
let completed = false;
try {
  const first = await createReward(`Phase 4 concurrency A ${stamp}`); ownedRewards.push(first);
  const second = await createReward(`Phase 4 concurrency B ${stamp}`); ownedRewards.push(second);
  const pair = await Promise.all([
    request(`/api/rewards/${first}/redeem`, "POST"),
    request(`/api/rewards/${second}/redeem`, "POST"),
  ]);
  const winners = pair.filter(result => result.status === 200 && result.success);
  const losers = pair.filter(result => result.status === 409 && result.error?.code === "INSUFFICIENT_POINTS");
  check(winners.length === 1 && losers.length === 1, "distinct 40-point redemptions: one succeeds and one fails for insufficient points");
  check(await balance() === 10, "balance after distinct concurrent redemptions is 10");
  const firstEntries = (await transactionRows()).filter(row => [first, second].includes(row.reward_id));
  check(firstEntries.length === 1 && firstEntries[0].amount === -40, "one 40-point ledger entry for the distinct-reward race");

  const task = await request("/api/tasks", "POST", { title: `Phase 4 concurrency funding ${stamp}`, category: "coursework", reward_points: 40 });
  check(task.status === 201 && task.success, "create temporary points funding task");
  ownedTask = task.data.id;
  const completion = await request(`/api/tasks/${ownedTask}/complete`, "POST");
  check(completion.success && completion.data.points_balance === 50, "fund the same-reward race to 50 points");
  completed = true;

  const same = await createReward(`Phase 4 same-reward race ${stamp}`); ownedRewards.push(same);
  const repeats = await Promise.all([
    request(`/api/rewards/${same}/redeem`, "POST"),
    request(`/api/rewards/${same}/redeem`, "POST"),
  ]);
  check(repeats.every(result => result.status === 200 && result.success), "same-reward requests return the idempotent result");
  check(await balance() === 10, "same-reward concurrent requests deduct only 40 points once");
  const sameEntries = (await transactionRows()).filter(row => row.reward_id === same);
  check(sameEntries.length === 1 && sameEntries[0].amount === -40, "same reward has exactly one redemption transaction");
  console.log("PASS: independent concurrent redemptions and same-reward idempotency.");
} finally {
  // Soft deletion only. Ledger entries and completed-task history remain by design.
  for (const id of ownedRewards) await deleteOwned(`/api/rewards/${id}`);
  if (ownedTask) await deleteOwned(`/api/tasks/${ownedTask}`);
  if (completed) check(await balance() === 10, "final balance remains 10 after soft-deleting fixtures");
}
