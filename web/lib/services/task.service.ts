import "server-only";
import { getDatabase } from "@/lib/supabase/server";
import { AppError, dbError } from "@/lib/api/responses";
import { isTenMinuteReminderTime, reminderTimeError } from "@/lib/reminder-time";
import type { Task } from "@/types/domain";
import type { Database } from "@/types/database";
import type { TaskInput, TaskUpdate, ReorderInput } from "@/lib/validation/task";

type Row = Database["public"]["Tables"]["tasks"]["Row"];
const columns="id,title,category,due_date,scheduled_date,reward_points,reminder_time,sort_order,status";
function map(row:Pick<Row,keyof Task>):Task {return {id:row.id,title:row.title,category:row.category,due_date:row.due_date,scheduled_date:row.scheduled_date,reward_points:row.reward_points,reminder_time:row.reminder_time,sort_order:row.sort_order,status:row.status};}
function rowResult(data:unknown):Task {if(!data||typeof data!=="object"||!("id" in data)) throw new AppError("DATABASE_ERROR","Unexpected database result.",500);return map(data as Row);}

export type TaskCursor = Pick<Task, "category" | "sort_order" | "id">;
export type DeviceTask = Pick<Task, "id" | "title" | "category" | "sort_order" | "status">;
const categories = ["coursework", "daily_life", "work"] as const;

export async function getNextPendingTask(cursor: TaskCursor | null): Promise<DeviceTask | null> {
  const start = cursor ? categories.indexOf(cursor.category) : 0;
  for (const category of categories.slice(start)) {
    let query = getDatabase().from("tasks").select("id,title,category,sort_order,status")
      .eq("category", category).eq("status", "pending").is("deleted_at", null);
    if (cursor?.category === category) {
      query = query.or(`sort_order.gt.${cursor.sort_order},and(sort_order.eq.${cursor.sort_order},id.gt.${cursor.id})`);
    }
    const { data, error } = await query.order("sort_order").order("id").limit(1).maybeSingle();
    if (error) dbError(error);
    if (data) return data;
  }
  return null;
}

export async function listTasks(): Promise<Task[]> {
  const result: Task[] = [];
  for (const category of categories) {
    for (let offset = 0; ; offset += 1000) {
      const { data, error } = await getDatabase().from("tasks").select(columns)
        .eq("category", category).is("deleted_at", null)
        .order("sort_order").order("id").range(offset, offset + 999);
      if (error) dbError(error);
      const rows = data ?? [];
      result.push(...rows.map(map));
      if (result.length > 11000)
        throw new AppError("LIMIT_EXCEEDED", "Too many tasks for this classroom board.", 500);
      if (rows.length < 1000) break;
    }
  }
  return result;
}
export async function getTask(id:string):Promise<Task> {
  const {data,error}=await getDatabase().from("tasks").select(columns).eq("id",id).is("deleted_at",null).maybeSingle();
  if(error)dbError(error); if(!data)throw new AppError("NOT_FOUND","Task not found.",404);
  return map(data as Row);
}
function rejectInvalidReminderTime() {
  throw new AppError("INVALID_REMINDER_TIME",reminderTimeError,400);
}

export async function createTask(input:TaskInput):Promise<Task> {
  if(input.reminder_time && !isTenMinuteReminderTime(input.reminder_time)) rejectInvalidReminderTime();
  // Generated RPC types mark nullable SQL arguments as string; PostgreSQL accepts null here.
  const args={p_title:input.title,p_category:input.category,p_due_date:input.due_date??null,p_scheduled_date:input.scheduled_date??null,p_reward_points:input.reward_points,p_reminder_time:input.reminder_time??null} as unknown as Database["public"]["Functions"]["create_task"]["Args"];
  const {data,error}=await getDatabase().rpc("create_task",args);if(error)dbError(error);
  return rowResult(data);
}
export async function updateTask(id:string,input:TaskUpdate):Promise<Task> {
  if(input.reminder_time && !isTenMinuteReminderTime(input.reminder_time)){
    const {data,error}=await getDatabase().from("tasks").select("reminder_time").eq("id",id).maybeSingle();
    if(error)dbError(error);
    if(!data?.reminder_time || isTenMinuteReminderTime(data.reminder_time) ||
      Date.parse(data.reminder_time)!==Date.parse(input.reminder_time)) rejectInvalidReminderTime();
  }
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
