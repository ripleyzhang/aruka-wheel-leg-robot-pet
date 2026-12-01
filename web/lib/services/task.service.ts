import "server-only";
import { getDatabase } from "@/lib/supabase/server";
import { AppError, dbError } from "@/lib/api/responses";
import type { Task } from "@/types/domain";
import type { Database } from "@/types/database";
import type { TaskInput, TaskUpdate, ReorderInput } from "@/lib/validation/task";

type Row = Database["public"]["Tables"]["tasks"]["Row"];
const columns="id,title,category,due_date,scheduled_date,reward_points,reminder_time,sort_order,status";
function map(row:Row):Task {return {id:row.id,title:row.title,category:row.category,due_date:row.due_date,scheduled_date:row.scheduled_date,reward_points:row.reward_points,reminder_time:row.reminder_time,sort_order:row.sort_order,status:row.status};}
function rowResult(data:unknown):Task {if(!data||typeof data!=="object"||!("id" in data)) throw new AppError("DATABASE_ERROR","Unexpected database result.",500);return map(data as Row);}

export type TaskCursor = Pick<Task, "category" | "sort_order" | "id">;
export type DeviceTask = Pick<Task, "id" | "title" | "category" | "sort_order" | "status">;
const categoryOrder: Record<Task["category"], number> = {
  coursework: 0,
  work: 1,
  daily_life: 2,
};
function followsCursor(row: Pick<Row, "category" | "sort_order" | "id">, cursor: TaskCursor): boolean {
  const categoryDifference = categoryOrder[row.category] - categoryOrder[cursor.category];
  if (categoryDifference !== 0) return categoryDifference > 0;
  if (row.sort_order !== cursor.sort_order) return row.sort_order > cursor.sort_order;
  return row.id.toLowerCase() > cursor.id.toLowerCase();
}

/** Read the next ordered pending row directly; this route does not depend on a database RPC. */
export async function getNextPendingTask(cursor: TaskCursor | null): Promise<DeviceTask | null> {
  for (let offset = 0; offset <= 10000; offset += 1000) {
    const { data, error } = await getDatabase()
      .from("tasks")
      .select("id,title,category,sort_order,status")
      .eq("status", "pending")
      .is("deleted_at", null)
      .order("category")
      .order("sort_order")
      .order("id")
      .range(offset, offset + 999);
    if (error) dbError(error);
    const rows = (data ?? []) as Array<Pick<Row, "id" | "title" | "category" | "sort_order" | "status">>;
    const next = rows.find((row) => !cursor || followsCursor(row, cursor));
    if (next) return next;
    if (rows.length < 1000) return null;
  }
  throw new AppError("LIMIT_EXCEEDED", "Too many tasks for this classroom board.", 500);
}

export async function listTasks():Promise<Task[]> {
  const result:Task[]=[];
  for(let offset=0;offset<=10000;offset+=1000){
    const {data,error}=await getDatabase().from("tasks").select(columns).is("deleted_at",null).order("category").order("sort_order").order("id").range(offset,offset+999);
    if(error)dbError(error);
    result.push(...(data as Row[]).map(map));
    if((data?.length??0)<1000)return result;
  }
  throw new AppError("LIMIT_EXCEEDED","Too many tasks for this classroom board.",500);
}
export async function getTask(id:string):Promise<Task> {
  const {data,error}=await getDatabase().from("tasks").select(columns).eq("id",id).is("deleted_at",null).maybeSingle();
  if(error)dbError(error); if(!data)throw new AppError("NOT_FOUND","Task not found.",404);
  return map(data as Row);
}
export async function createTask(input:TaskInput):Promise<Task> {
  // Generated RPC types mark nullable SQL arguments as string; PostgreSQL accepts null here.
  const args={p_title:input.title,p_category:input.category,p_due_date:input.due_date??null,p_scheduled_date:input.scheduled_date??null,p_reward_points:input.reward_points,p_reminder_time:input.reminder_time??null} as unknown as Database["public"]["Functions"]["create_task"]["Args"];
  const {data,error}=await getDatabase().rpc("create_task",args);if(error)dbError(error);
  return rowResult(data);
}
export async function updateTask(id:string,input:TaskUpdate):Promise<Task> {
  const args={p_id:id,p_title:input.title,p_category:input.category,p_due_date:input.due_date,p_scheduled_date:input.scheduled_date,p_reward_points:input.reward_points,p_reminder_time:input.reminder_time} as unknown as Database["public"]["Functions"]["update_task"]["Args"];
  const {data,error}=await getDatabase().rpc("update_task",args);if(error)dbError(error);
  return rowResult(data);
}
export async function deleteTask(id:string) {const {error}=await getDatabase().rpc("delete_task",{p_id:id});if(error)dbError(error);return {deleted:true};}
export async function reorderTasks(input:ReorderInput) {
  const args={p_task_id:input.task_id,p_target_category:input.target_category,p_before_id:input.before_id,p_expected_source_ids:input.expected_source_ids,p_expected_target_ids:input.expected_target_ids} as unknown as Database["public"]["Functions"]["reorder_tasks"]["Args"];
  const {error}=await getDatabase().rpc("reorder_tasks",args);if(error)dbError(error);return {reordered:true};
}
export async function startTask(id:string):Promise<Task> {
  const {data,error}=await getDatabase().rpc("start_task_with_feedback",{p_task_id:id});if(error)dbError(error);
  return map(data as Row);
}
export async function startTaskForDevice(id:string):Promise<Task> {
  const {data,error}=await getDatabase().rpc("start_task",{task_id:id});if(error)dbError(error);
  return map(data as Row);
}
export async function completeTask(id:string):Promise<{task:Task;points_balance:number}> {
  const {data,error}=await getDatabase().rpc("complete_task_with_feedback",{p_task_id:id});if(error)dbError(error);
  if(!data||typeof data!=="object"||Array.isArray(data)||!("task" in data)||!("points_balance" in data)) throw new AppError("DATABASE_ERROR","Unexpected completion result.",500);
  return {task:rowResult(data.task),points_balance:Number(data.points_balance)};
}
export async function completeTaskForDevice(id:string):Promise<{task:Task;points_balance:number}> {
  const {data,error}=await getDatabase().rpc("complete_task",{task_id:id});if(error)dbError(error);
  if(!data||typeof data!=="object"||Array.isArray(data)||!("task" in data)||!("points_balance" in data))throw new AppError("DATABASE_ERROR","Unexpected completion result.",500);
  return {task:rowResult(data.task),points_balance:Number(data.points_balance)};
}
