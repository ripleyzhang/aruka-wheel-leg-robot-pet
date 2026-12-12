"use client";
import { useQuery } from "@tanstack/react-query";
import { api } from "@/lib/api/client";
import { pointsBalanceKey, refreshWhileVisible } from "./query-options";

export function usePointsBalance() {
  return useQuery({
    queryKey: pointsBalanceKey,
    queryFn: () => api<{ balance: number }>("/api/points/balance"),
    refetchInterval: refreshWhileVisible,
  });
}
