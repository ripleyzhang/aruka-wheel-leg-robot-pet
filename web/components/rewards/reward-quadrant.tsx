"use client";
import { Gift } from "lucide-react";
import { mockRewards } from "@/lib/mock";
import { usePointsBalance } from "@/hooks/use-points-balance";
export function RewardQuadrant(){
  const {data,isPending,isError}=usePointsBalance();
  return <section className="panel" style={{borderTop:"3px solid var(--rewards)"}}><div className="mb-5"><div className="flex items-center gap-2"><Gift size={19} className="text-[#967a9b]"/><h2 className="text-lg font-semibold">Rewards · Preview</h2></div><p className="quiet mt-1">{isPending?"Loading points…":isError?"Points unavailable":`${data?.balance} real points available`}</p><p className="quiet mt-1">Reward redemption will be available in the next phase. Examples below are not saved.</p></div>
    <div className="space-y-3">{mockRewards.map(r=><article key={r.id} className="rounded-xl border bg-[#fcfbfa] p-4"><p className="font-medium">{r.title}</p><p className="quiet mt-1">Preview · {r.points_cost} pts</p></article>)}</div>
  </section>;
}
