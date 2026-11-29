"use client";
import { useState } from "react";
import { Gift, Pencil, Plus, Trash2 } from "lucide-react";
import { Button } from "@/components/ui/button";
import { Dialog, DialogContent, DialogHeader, DialogTitle } from "@/components/ui/dialog";
import { useMockApp } from "@/context/mock-app";
import type { Reward } from "@/types/domain";

export function RewardQuadrant() {
  const { rewards, points, saveReward, deleteReward, redeemReward } = useMockApp();
  const [editing, setEditing] = useState<Reward | null>(null);
  const [open, setOpen] = useState(false);
  const [title, setTitle] = useState(""); const [cost, setCost] = useState("1");
  const [showRedeemed, setShowRedeemed] = useState(false);
  const begin = (reward?: Reward) => { setEditing(reward ?? null); setTitle(reward?.title ?? ""); setCost(String(reward?.points_cost ?? 1)); setOpen(true); };
  const visible = rewards.filter(r => showRedeemed || r.status === "available").sort((a,b)=>a.sort_order-b.sort_order);
  return <section className="panel" style={{ borderTop: "3px solid var(--rewards)" }}><div className="mb-5 flex items-start justify-between gap-3"><div><div className="flex items-center gap-2"><Gift size={19} className="text-[#967a9b]"/><h2 className="text-lg font-semibold">Rewards</h2></div><p className="quiet mt-1">{points} points available</p></div><Button size="sm" variant="outline" onClick={()=>begin()}><Plus/> Add reward</Button></div>
    <label className="mb-4 flex items-center gap-2 text-xs text-muted-foreground"><input type="checkbox" checked={showRedeemed} onChange={e=>setShowRedeemed(e.target.checked)}/>Show redeemed</label>
    <div className="space-y-3">{visible.length ? visible.map(r => <article key={r.id} className="rounded-xl border bg-[#fcfbfa] p-4"><div className="flex flex-wrap items-start justify-between gap-2"><div className="min-w-0"><p className={`font-medium ${r.status === "redeemed" ? "text-muted-foreground line-through" : ""}`}>{r.title}</p><p className="quiet mt-1">{r.status === "redeemed" ? "Redeemed" : points >= r.points_cost ? "Ready to redeem" : `${r.points_cost-points} points to go`}</p></div><span className="text-sm font-semibold">{r.points_cost} pts</span></div>
      <div role="progressbar" aria-label={`Progress toward ${r.title}`} aria-valuenow={Math.min(points,r.points_cost)} aria-valuemin={0} aria-valuemax={r.points_cost} className="mt-3 h-1.5 rounded-full bg-[#eee9ee]"><div className="h-full rounded-full bg-[#b59abb]" style={{ width:`${r.status === "redeemed" ? 100 : Math.min(100,points/r.points_cost*100)}%` }}/></div>
      <div className="mt-3 flex items-center gap-1"><Button size="sm" disabled={r.status === "redeemed" || points < r.points_cost} onClick={()=>redeemReward(r.id)}>Redeem</Button><Button size="icon-sm" variant="ghost" aria-label={`Edit ${r.title}`} onClick={()=>begin(r)}><Pencil/></Button><Button size="icon-sm" variant="ghost" aria-label={`Delete ${r.title}`} onClick={()=>{if(window.confirm(`Delete ${r.title}?`)) deleteReward(r.id);}}><Trash2/></Button></div></article>) : <p className="quiet rounded-xl border border-dashed p-6 text-center">No rewards here yet.</p>}</div>
    <Dialog open={open} onOpenChange={setOpen}><DialogContent><DialogHeader><DialogTitle>{editing ? "Edit reward" : "Add reward"}</DialogTitle></DialogHeader><form className="space-y-4" onSubmit={e=>{e.preventDefault();if(!title.trim()||! /^[1-9]\d*$/.test(cost))return;saveReward({title:title.trim(),points_cost:Number(cost)},editing?.id);setOpen(false);}}><label className="field">Title<input className="field-control" required value={title} onChange={e=>setTitle(e.target.value)}/></label><label className="field">Points cost<input className="field-control" type="number" min="1" step="1" value={cost} onChange={e=>setCost(e.target.value)}/></label><div className="flex justify-end gap-2"><Button type="button" variant="outline" onClick={()=>setOpen(false)}>Cancel</Button><Button type="submit" disabled={!title.trim() || !/^[1-9]\d*$/.test(cost)}>Save reward</Button></div></form></DialogContent></Dialog>
  </section>;
}
