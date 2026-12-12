"use client";
import { useQuery } from "@tanstack/react-query";
import { api } from "@/lib/api/client";
import { useState } from "react";
import { ArrowDown,ArrowUp,Gift,Plus,Pencil,Trash2,LoaderCircle } from "lucide-react";
import { toast } from "sonner";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { Label } from "@/components/ui/label";
import { Dialog,DialogContent,DialogDescription,DialogFooter,DialogHeader,DialogTitle } from "@/components/ui/dialog";
import { usePointsBalance } from "@/hooks/use-points-balance";
import { useRewardActions,useRewards } from "@/hooks/use-rewards";
import { pointsTransactionsKey, workspaceRefreshMs } from "@/hooks/query-options";
import type { PointsTransaction,Reward } from "@/types/domain";

type Filter="available"|"redeemed"|"all";
const ledgerPageSize = 20;
function RewardEditor({open,onOpenChange,reward,onSave,pending}:{open:boolean;onOpenChange:(open:boolean)=>void;reward?:Reward;onSave:(input:{title:string;points_cost:number})=>Promise<void>;pending:boolean}){
  const [title,setTitle]=useState(reward?.title??""),[cost,setCost]=useState(reward?String(reward.points_cost):""),[error,setError]=useState("");
  const submit=async(event:React.FormEvent<HTMLFormElement>)=>{event.preventDefault();const points_cost=Number(cost);if(!title.trim()){setError("Enter a reward title.");return;}if(!Number.isSafeInteger(points_cost)||points_cost<=0){setError("Points cost must be a positive whole number.");return;}try{await onSave({title:title.trim(),points_cost});onOpenChange(false);}catch(e){setError(e instanceof Error?e.message:"Could not save reward.");}};
  return <Dialog open={open} onOpenChange={onOpenChange}><DialogContent><DialogHeader><DialogTitle>{reward?"Edit reward":"Create reward"}</DialogTitle><DialogDescription>Rewards are saved to the shared classroom database.</DialogDescription></DialogHeader><form onSubmit={submit} className="space-y-4"><div className="space-y-2"><Label htmlFor="reward-title">Title</Label><Input id="reward-title" autoComplete="off" maxLength={200} value={title} onChange={e=>setTitle(e.target.value)} disabled={pending}/></div><div className="space-y-2"><Label htmlFor="reward-cost">Points cost</Label><Input id="reward-cost" type="number" min={1} step={1} value={cost} onChange={e=>setCost(e.target.value)} disabled={pending||reward?.status==="redeemed"}/>{reward?.status==="redeemed"&&<p className="quiet">Redeemed reward cost is locked.</p>}</div>{error&&<p role="alert" className="text-sm text-red-700">{error}</p>}<DialogFooter><Button type="button" variant="outline" disabled={pending} onClick={()=>onOpenChange(false)}>Cancel</Button><Button type="submit" disabled={pending}>{pending&&<LoaderCircle className="animate-spin"/>}{reward?"Save changes":"Create reward"}</Button></DialogFooter></form></DialogContent></Dialog>;
}

export function RewardQuadrant(){
  const rewards=useRewards(),balance=usePointsBalance(),actions=useRewardActions();
  const [filter,setFilter]=useState<Filter>("available"),[editing,setEditing]=useState<Reward>(),[editorOpen,setEditorOpen]=useState(false),[editorRevision,setEditorRevision]=useState(0),[error,setError]=useState("");
  const items=(rewards.data??[]).filter(r=>filter==="all"||r.status===filter);
  const available = (rewards.data ?? []).filter(reward => reward.status === "available");
  const [ledgerOpen, setLedgerOpen] = useState(false);
  const [ledgerOffset, setLedgerOffset] = useState(0);
  const ledger = useQuery({
    queryKey: [...pointsTransactionsKey, ledgerOffset],
    queryFn: () => api<{ items: PointsTransaction[]; has_more: boolean }>(
      `/api/points/transactions?limit=${ledgerPageSize}&offset=${ledgerOffset}`,
    ),
    enabled: ledgerOpen,
    refetchInterval: workspaceRefreshMs,
  });
  const move = async (id: string, direction: -1 | 1) => {
    const expectedIds = available.map(reward => reward.id);
    const from = expectedIds.indexOf(id);
    const to = from + direction;
    if (from < 0 || to < 0 || to >= expectedIds.length) return;
    const orderedIds = [...expectedIds];
    [orderedIds[from], orderedIds[to]] = [orderedIds[to], orderedIds[from]];
    setError("");
    try {
      await actions.reorder.mutateAsync({ expected_ids: expectedIds, ordered_ids: orderedIds });
    } catch (error) {
      setError(error instanceof Error ? error.message : "Could not reorder rewards.");
    }
  };
  const availablePoints=balance.isError?undefined:balance.data?.balance;
  const busy=actions.create.isPending||actions.update.isPending||actions.remove.isPending||actions.redeem.isPending||actions.reorder.isPending;
  const save=async(input:{title:string;points_cost:number})=>{setError("");if(editing)await actions.update.mutateAsync({id:editing.id,input});else await actions.create.mutateAsync(input);toast.success(editing?"Reward updated.":"Reward created.");};
  const redeem=async(reward:Reward)=>{if(balance.data===undefined||balance.isError||balance.data.balance<reward.points_cost||reward.status!=="available"||actions.redeem.isPending)return;if(!window.confirm(`Redeem “${reward.title}” for ${reward.points_cost} points?`))return;setError("");try{await actions.redeem.mutateAsync(reward.id);toast.success(`${reward.title} redeemed.`);}catch(e){setError(e instanceof Error?e.message:"Redemption failed.");toast.error(e instanceof Error?e.message:"Redemption failed.");}};
  const edit=(reward?:Reward)=>{setEditing(reward);setEditorRevision(revision=>revision+1);setEditorOpen(true);};
  const remove=async(reward:Reward)=>{if(!window.confirm(`Delete “${reward.title}”? Its existing points history will be kept.`))return;setError("");try{await actions.remove.mutateAsync(reward.id);toast.success("Reward deleted.");}catch(e){setError(e instanceof Error?e.message:"Could not delete reward.");}};
  return <section className="panel" style={{borderTop:"3px solid var(--rewards)"}}>
    <div className="mb-5 flex flex-wrap items-start justify-between gap-3"><div><div className="flex items-center gap-2"><Gift size={19} className="text-[#967a9b]"/><h2 className="text-lg font-semibold">Rewards</h2></div><p className="quiet mt-1">Database-connected · {balance.isPending?"Loading points…":balance.isError||balance.data===undefined?"Points unavailable":`${balance.data.balance} points available`}</p></div><Button size="sm" onClick={()=>edit()} disabled={busy}><Plus/>Add reward</Button></div>
    <div className="mb-4 flex items-center justify-between gap-3"><label className="field w-auto!">Show<select aria-label="Filter rewards" className="field-control" value={filter} onChange={e=>setFilter(e.target.value as Filter)}><option value="available">Available</option><option value="redeemed">Redeemed</option><option value="all">All</option></select></label><span className="quiet text-xs">{items.length} {items.length===1?"reward":"rewards"}</span></div>
    {(error||rewards.isError)&&<div role="alert" className="mb-3 rounded-lg bg-red-50 p-3 text-sm text-red-700">{error||`Rewards unavailable. ${rewards.error?.message??"Try again."}`} {rewards.isError&&<Button size="xs" variant="outline" onClick={()=>void rewards.refetch()}>Retry</Button>}</div>}
    {balance.isError&&<p role="alert" className="mb-3 text-sm text-red-700">Points balance unavailable; redemption is disabled. <Button size="xs" variant="outline" onClick={()=>void balance.refetch()}>Retry</Button></p>}
    {rewards.isPending?<p className="quiet py-8 text-center">Loading rewards…</p>:!rewards.isError&&<div className="space-y-3">{items.length?items.map(reward=>{const affordable=availablePoints!==undefined&&availablePoints>=reward.points_cost;const remaining=availablePoints===undefined?null:Math.max(0,reward.points_cost-availablePoints);return <article key={reward.id} className="rounded-xl border bg-[#fcfbfa] p-4"><div className="flex items-start justify-between gap-2"><div className="min-w-0"><p className="break-words font-medium">{reward.title}</p><p className="quiet mt-1">{reward.points_cost} pts · {reward.status==="redeemed"?"Redeemed":availablePoints===undefined?"Balance unavailable":affordable?"Affordable":`${remaining} more points needed`}</p></div><div className="flex shrink-0 gap-1">{filter === "available" && <>
      <Button size="icon-xs" variant="ghost" aria-label={`Move ${reward.title} up`} disabled={busy || available[0]?.id === reward.id} onClick={() => void move(reward.id, -1)}><ArrowUp/></Button>
      <Button size="icon-xs" variant="ghost" aria-label={`Move ${reward.title} down`} disabled={busy || available.at(-1)?.id === reward.id} onClick={() => void move(reward.id, 1)}><ArrowDown/></Button>
      </>}<Button size="icon-xs" variant="ghost" aria-label={`Edit ${reward.title}`} disabled={busy} onClick={()=>edit(reward)}><Pencil/></Button><Button size="icon-xs" variant="ghost" aria-label={`Delete ${reward.title}`} disabled={busy} onClick={()=>void remove(reward)}><Trash2/></Button></div></div>{reward.status==="available"&&<Button className="mt-3 w-full" size="sm" variant="outline" disabled={!affordable||availablePoints===undefined||busy} onClick={()=>void redeem(reward)}>{actions.redeem.isPending?"Redeeming…":affordable?"Redeem reward":availablePoints===undefined?"Balance unavailable":`Need ${remaining} more points`}</Button>}</article>}):<p className="quiet rounded-xl border border-dashed p-6 text-center">No {filter==="all"?"":filter+" "}rewards yet.</p>}</div>}
    <Button className="mt-4" variant="outline" size="sm" aria-expanded={ledgerOpen} onClick={() => setLedgerOpen(open => !open)}>Points history</Button>
    {ledgerOpen && <div className="mt-3 space-y-2">
      {ledger.isError ? <p role="alert">Points history unavailable.</p> : ledger.isPending ? <p>Loading history…</p> :
        ledger.data.items.length ? <ul className="space-y-1">{ledger.data.items.map(entry => <li key={entry.id}>
          {entry.amount > 0 ? "+" : ""}{entry.amount} pts · {entry.task_title ?? entry.reward_title ?? (entry.amount > 0 ? "Task completed" : "Reward redeemed")}
          <time className="quiet ml-2" dateTime={entry.created_at}>{new Date(entry.created_at).toLocaleString()}</time>
        </li>)}</ul> : <p>No points transactions.</p>}
      <div className="flex gap-2">
        <Button size="sm" variant="outline" disabled={ledgerOffset === 0} onClick={() => setLedgerOffset(offset => offset - ledgerPageSize)}>Newer</Button>
        <Button size="sm" variant="outline" disabled={!ledger.data?.has_more} onClick={() => setLedgerOffset(offset => offset + ledgerPageSize)}>Older</Button>
      </div>
    </div>}
    <RewardEditor key={`${editing?.id??"new"}:${editorRevision}`} open={editorOpen} onOpenChange={setEditorOpen} reward={editing} onSave={save} pending={actions.create.isPending||actions.update.isPending}/>
  </section>;
}
