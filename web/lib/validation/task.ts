import { z } from "zod";

export const taskCategorySchema = z.enum(["coursework", "work", "daily_life"]);
const uuid = z.uuid();
const date = z.union([z.null(), z.iso.date().refine(value => {
  const parsed = new Date(`${value}T00:00:00Z`);
  return !Number.isNaN(parsed.getTime()) && parsed.toISOString().slice(0,10) === value;
}, "Invalid calendar date")]);
const reminder = z.union([z.null(), z.iso.datetime({offset:true})]);
const fields = {
  title:z.string().trim().min(1).max(200), category:taskCategorySchema,
  due_date:date, scheduled_date:date, reward_points:z.number().int().min(0).max(2147483647),
  reminder_time:reminder,
};
export const taskId = uuid;
export const createTaskSchema = z.strictObject({
  ...fields, due_date:date.optional(), scheduled_date:date.optional(), reminder_time:reminder.optional(),
});
export const updateTaskSchema = z.strictObject(fields);
export const reorderTaskSchema = z.strictObject({
  task_id:uuid, target_category:taskCategorySchema, before_id:uuid.nullable(),
  expected_source_ids:z.array(uuid).max(1000), expected_target_ids:z.array(uuid).max(1000),
}).refine(v=>new Set(v.expected_source_ids).size===v.expected_source_ids.length
  && new Set(v.expected_target_ids).size===v.expected_target_ids.length, "Duplicate task IDs");
export type TaskInput = z.infer<typeof createTaskSchema>;
export type TaskUpdate = z.infer<typeof updateTaskSchema>;
export type ReorderInput = z.infer<typeof reorderTaskSchema>;
