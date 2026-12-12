"use client";
import { useMutation,useQuery,useQueryClient } from "@tanstack/react-query";
import { api } from "@/lib/api/client";
import type { Task,TaskCategory } from "@/types/domain";
import { pointsBalanceKey, refreshWhileVisible } from "./query-options";
type TaskFields=Pick<Task,"title"|"category"|"due_date"|"scheduled_date"|"reward_points"|"reminder_time">;
const key=["tasks"];
export function useTasks(){return useQuery({queryKey:key,queryFn:()=>api<Task[]>("/api/tasks"),refetchInterval:refreshWhileVisible});}
export function useTaskActions(){
  const client=useQueryClient();
  const refresh=async()=>{await Promise.all([client.invalidateQueries({queryKey:key}),client.invalidateQueries({queryKey:pointsBalanceKey})]);};
  const save=useMutation({mutationFn:({input,id}:{input:TaskFields;id?:string})=>api<Task>(id?`/api/tasks/${id}`:"/api/tasks",id?"PATCH":"POST",input),onSuccess:refresh});
  const remove=useMutation({mutationFn:(id:string)=>api(`/api/tasks/${id}`,"DELETE"),onSuccess:refresh});
  const start=useMutation({mutationFn:(id:string)=>api<Task>(`/api/tasks/${id}/start`,"POST"),onSuccess:refresh});
  const complete=useMutation({mutationFn:(id:string)=>api<{task:Task;points_balance:number}>(`/api/tasks/${id}/complete`,"POST"),onSuccess:refresh});
  const move=useMutation({mutationFn:(input:{task_id:string;target_category:TaskCategory;before_id:string|null;expected_source_ids:string[];expected_target_ids:string[]})=>api("/api/tasks/reorder","PATCH",input),onSuccess:refresh,onError:()=>{void client.invalidateQueries({queryKey:key});}});
  return {save,remove,start,complete,move};
}
