import "server-only";
import { getDatabase } from "@/lib/supabase/server";
import { AppError,dbError } from "@/lib/api/responses";
import type { Database } from "@/types/database";
import type { Reward,PointsTransaction } from "@/types/domain";
import type { RewardInput } from "@/lib/validation/reward";
type Row=Database["public"]["Tables"]["rewards"]["Row"];
type RewardProjection=Pick<Row,"id"|"title"|"points_cost"|"status"|"sort_order">;
function map(row:RewardProjection):Reward{return {id:row.id,title:row.title,points_cost:row.points_cost,status:row.status,sort_order:row.sort_order};}
export async function listRewards():Promise<Reward[]>{
  const {data,error}=await getDatabase().from("rewards").select("id,title,points_cost,status,sort_order,deleted_at").is("deleted_at",null).order("sort_order").order("id");
  if(error)dbError(error);return (data as RewardProjection[]).map(map);
}
export async function getReward(id:string):Promise<Reward>{
  const {data,error}=await getDatabase().from("rewards").select("id,title,points_cost,status,sort_order,deleted_at").eq("id",id).is("deleted_at",null).maybeSingle();
  if(error)dbError(error);if(!data)throw new AppError("NOT_FOUND","Reward not found.",404);return map(data as Row);
}
export async function createReward(input:RewardInput):Promise<Reward>{
  const {data,error}=await getDatabase().rpc("create_reward",{p_title:input.title,p_points_cost:input.points_cost});if(error)dbError(error);return map(data as Row);
}
export async function updateReward(id:string,input:RewardInput):Promise<Reward>{
  const {data,error}=await getDatabase().rpc("update_reward",{p_id:id,p_title:input.title,p_points_cost:input.points_cost});if(error)dbError(error);return map(data as Row);
}
export async function deleteReward(id:string){const {error}=await getDatabase().rpc("delete_reward",{p_id:id});if(error)dbError(error);return {deleted:true};}
export async function redeemReward(id:string):Promise<{reward:Reward;points_balance:number}>{
  const {data,error}=await getDatabase().rpc("redeem_reward_with_feedback",{p_reward_id:id});if(error)dbError(error);
  return redemptionResult(data);
}
export async function redeemRewardForDevice(id:string):Promise<{reward:Reward;points_balance:number}>{
  const {data,error}=await getDatabase().rpc("redeem_reward",{reward_id:id});if(error)dbError(error);
  return redemptionResult(data);
}
function redemptionResult(data:unknown):{reward:Reward;points_balance:number}{
  if(!data||typeof data!=="object"||Array.isArray(data)||!("reward" in data)||!("points_balance" in data))throw new AppError("DATABASE_ERROR","Unexpected redemption result.",500);
  const raw=data.reward;if(!raw||typeof raw!=="object"||!("id" in raw))throw new AppError("DATABASE_ERROR","Unexpected redemption result.",500);
  return {reward:map(raw as Row),points_balance:Number(data.points_balance)};
}
export async function listTransactions(limit:number,offset:number):Promise<{items:PointsTransaction[];limit:number;offset:number;has_more:boolean}>{
  const {data,error}=await getDatabase().from("reward_transactions").select("id,transaction_type,amount,task_id,reward_id,created_at,tasks(title),rewards(title)").order("created_at",{ascending:false}).order("id",{ascending:false}).range(offset,offset+limit);
  if(error)dbError(error);
  const rows=data as unknown as Array<{id:string;transaction_type:PointsTransaction["transaction_type"];amount:number;task_id:string|null;reward_id:string|null;created_at:string;tasks:{title:string}|null;rewards:{title:string}|null}>;
  return {items:rows.slice(0,limit).map(r=>({id:r.id,transaction_type:r.transaction_type,amount:r.amount,task_id:r.task_id,reward_id:r.reward_id,created_at:r.created_at,task_title:r.tasks?.title??null,reward_title:r.rewards?.title??null})),limit,offset,has_more:rows.length>limit};
}

export async function reorderRewards(expectedIds: string[], orderedIds: string[]) {
  const { error } = await getDatabase().rpc("reorder_rewards", {
    p_expected_ids: expectedIds,
    p_ordered_ids: orderedIds,
  });
  if (error?.code === "40001")
    throw new AppError("ORDER_CONFLICT", "Reward order changed. Refresh and retry.", 409);
  if (error) dbError(error);
  return { reordered: true };
}
