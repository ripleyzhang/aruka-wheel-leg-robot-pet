"use client";
import { useMutation,useQuery,useQueryClient } from "@tanstack/react-query";
import { api } from "@/lib/api/client";
import type { Reward } from "@/types/domain";
import { pointsBalanceKey, pointsTransactionsKey, refreshWhileVisible } from "./query-options";
type RewardFields=Pick<Reward,"title"|"points_cost">;
const key=["rewards"];
export function useRewards(){return useQuery({queryKey:key,queryFn:()=>api<Reward[]>("/api/rewards"),refetchInterval:refreshWhileVisible});}
export function useRewardActions(){
  const client=useQueryClient();
  const refreshRewards=()=>client.invalidateQueries({queryKey:key});
  const create=useMutation({mutationFn:(input:RewardFields)=>api<Reward>("/api/rewards","POST",input),onSuccess:refreshRewards});
  const update=useMutation({mutationFn:({id,input}:{id:string;input:RewardFields})=>api<Reward>(`/api/rewards/${id}`,"PATCH",input),onSuccess:refreshRewards});
  const remove=useMutation({mutationFn:(id:string)=>api(`/api/rewards/${id}`,"DELETE"),onSuccess:refreshRewards});
  const redeem=useMutation({
    mutationFn:(id:string)=>api<{reward:Reward;points_balance:number}>(`/api/rewards/${id}/redeem`,"POST"),
    onSuccess:async()=>{
      await Promise.all([
        refreshRewards(),
        client.invalidateQueries({queryKey:pointsBalanceKey}),
        client.invalidateQueries({queryKey:pointsTransactionsKey}),
      ]);
    },
  });
  const reorder = useMutation({
    mutationFn: (input: { expected_ids: string[]; ordered_ids: string[] }) =>
      api<{ reordered: boolean }>("/api/rewards/reorder", "POST", input),
    onSettled: refreshRewards,
  });
  return {create,update,remove,redeem,reorder};
}
