export const workspaceRefreshMs = 15_000;
export const pointsBalanceKey = ["points", "balance"] as const;
export const pointsTransactionsKey = ["points", "transactions"] as const;

export function refreshWhileVisible() {
  return typeof document !== "undefined" && document.visibilityState === "visible" ? workspaceRefreshMs : false;
}
