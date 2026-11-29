"use client";
import { useState } from "react";
import { format } from "date-fns";
import { DndContext, KeyboardSensor, PointerSensor, useDroppable, useSensor, useSensors, type DragEndEvent } from "@dnd-kit/core";
import { SortableContext, sortableKeyboardCoordinates, useSortable, verticalListSortingStrategy } from "@dnd-kit/sortable";
import { CSS } from "@dnd-kit/utilities";
import { BookOpen, BriefcaseBusiness, CalendarDays, Check, Clock3, GripVertical, House, Pencil, Play, Plus, Trash2, ArrowUp, ArrowDown, MoreHorizontal } from "lucide-react";
import { Button } from "@/components/ui/button";
import { DropdownMenu, DropdownMenuContent, DropdownMenuItem, DropdownMenuTrigger } from "@/components/ui/dropdown-menu";
import { useMockApp } from "@/context/mock-app";
import { dateTime, shortDate } from "@/lib/format";
import type { Task, TaskCategory } from "@/types/domain";
import { TaskDialog } from "./task-dialog";
import { RewardQuadrant } from "@/components/rewards/reward-quadrant";

type Sort = "manual" | "due_date" | "scheduled_date" | "reward_points";
type Filter = "pending" | "completed" | "all";
const categories = [
  { id: "coursework", title: "Coursework", Icon: BookOpen, color: "var(--coursework)" },
  { id: "work", title: "Work", Icon: BriefcaseBusiness, color: "var(--work)" },
  { id: "daily_life", title: "Daily Life", Icon: House, color: "var(--daily-life)" },
] as const;
function sorted(tasks: Task[], sort: Sort) {
  return [...tasks].sort((a,b) => sort === "reward_points" ? b.reward_points-a.reward_points || a.sort_order-b.sort_order : sort === "manual" ? a.sort_order-b.sort_order : (a[sort] ?? "9999").localeCompare(b[sort] ?? "9999") || a.sort_order-b.sort_order);
}

function TaskItem({ task, manual, onEdit, onMove }: { task: Task; manual: boolean; onEdit: (t:Task)=>void; onMove:(id:string,category:TaskCategory,beforeId?:string)=>void }) {
  const { startTask, completeTask, deleteTask, tasks } = useMockApp();
  const { attributes, listeners, setNodeRef, transform, transition, isDragging } = useSortable({ id:task.id, disabled: !manual });
  const neighbors = tasks.filter(t=>t.category===task.category).sort((a,b)=>a.sort_order-b.sort_order);
  const position = neighbors.findIndex(t=>t.id===task.id);
  const overdue = task.status !== "completed" && !!task.due_date && task.due_date < format(new Date(), "yyyy-MM-dd");
  return <article ref={setNodeRef} style={{ transform:CSS.Transform.toString(transform), transition, opacity:isDragging?.5:1 }} className="min-w-0 rounded-xl border bg-[#fcfbfa] p-3.5">
    <div className="flex items-start gap-2.5"><input aria-label={`Complete ${task.title}`} type="checkbox" checked={task.status === "completed"} disabled={task.status === "completed"} onChange={()=>completeTask(task.id)} className="mt-1 size-4 accent-[#89aa97]"/>
      <div className="min-w-0 flex-1"><p className={`break-words text-sm font-medium ${task.status === "completed" ? "text-muted-foreground line-through" : ""}`}>{task.title}</p><div className="mt-2 flex flex-wrap gap-x-3 gap-y-1 text-xs text-muted-foreground">
        {task.due_date && <span className={overdue ? "text-[#a46548]" : ""}>Due {shortDate(task.due_date)}{overdue && " · overdue"}</span>}
        {task.scheduled_date && <span><CalendarDays size={12} className="mr-1 inline"/>Scheduled {shortDate(task.scheduled_date)}</span>}
        {task.reminder_time && <span title={`Reminder ${dateTime(task.reminder_time)}`}><Clock3 size={12} className="mr-1 inline"/>Reminder {dateTime(task.reminder_time)}</span>}
        <span className="font-medium">+{task.reward_points} pts</span>{task.status === "in_progress" && <span className="text-[#725878]">In progress</span>}
      </div></div>
      {manual && <button type="button" aria-label={`Drag ${task.title}`} className="cursor-grab touch-none rounded p-1 text-muted-foreground" {...attributes} {...listeners}><GripVertical size={16}/></button>}
    </div>
    <div className="mt-3 flex flex-wrap items-center gap-1 pl-6">
      {task.status === "pending" && <Button size="xs" variant="outline" onClick={()=>startTask(task.id)}><Play/> Start</Button>}
      {task.status !== "completed" && <Button size="xs" variant="outline" onClick={()=>completeTask(task.id)}><Check/> Complete</Button>}
      <DropdownMenu><DropdownMenuTrigger render={<Button size="icon-xs" variant="ghost" aria-label={`Actions for ${task.title}`}/>}><MoreHorizontal/></DropdownMenuTrigger><DropdownMenuContent align="start"><DropdownMenuItem onClick={()=>onEdit(task)}><Pencil/>Edit task</DropdownMenuItem><DropdownMenuItem variant="destructive" onClick={()=>{if(window.confirm(`Delete ${task.title}?`))deleteTask(task.id);}}><Trash2/>Delete task</DropdownMenuItem></DropdownMenuContent></DropdownMenu>
      {manual && <><Button size="icon-xs" variant="ghost" aria-label={`Move ${task.title} up`} disabled={position<=0} onClick={()=>onMove(task.id,task.category,neighbors[position-1].id)}><ArrowUp/></Button><Button size="icon-xs" variant="ghost" aria-label={`Move ${task.title} down`} disabled={position>=neighbors.length-1} onClick={()=>onMove(task.id,task.category,neighbors[position+2]?.id)}><ArrowDown/></Button></>}
      <label className="ml-auto text-xs text-muted-foreground">Move to <select aria-label={`Move ${task.title} to category`} className="rounded border bg-white px-1 py-0.5" value={task.category} onChange={e=>onMove(task.id,e.target.value as TaskCategory)}>{categories.map(c=><option key={c.id} value={c.id}>{c.title}</option>)}</select></label>
    </div>
  </article>;
}

function TaskQuadrant({ category, sort, filter, onAdd, onEdit }: { category:typeof categories[number]; sort:Sort; filter:Filter; onAdd:(c:TaskCategory)=>void; onEdit:(t:Task)=>void }) {
  const { tasks, moveTask } = useMockApp();
  const { setNodeRef, isOver } = useDroppable({ id:`category:${category.id}`, disabled:sort!=="manual" });
  const all = tasks.filter(t=>t.category===category.id);
  const visible = sorted(all.filter(t=>filter==="all" || (filter==="pending" ? t.status!=="completed" : t.status==="completed")),sort);
  return <section ref={setNodeRef} className={`panel ${isOver?"ring-2 ring-[#b59abb]":""}`} style={{ borderTop:`3px solid ${category.color}` }}><div className="mb-5 flex items-start justify-between gap-3"><div><div className="flex items-center gap-2"><category.Icon size={19} style={{color:category.color}}/><h2 className="text-lg font-semibold">{category.title}</h2></div><p className="quiet mt-1">{all.length} {all.length===1?"task":"tasks"}</p></div><Button size="sm" variant="outline" onClick={()=>onAdd(category.id)}><Plus/> Add task</Button></div>
    <SortableContext items={visible.map(t=>t.id)} strategy={verticalListSortingStrategy}><div className="space-y-3">{visible.length ? visible.map(t=><TaskItem key={t.id} task={t} manual={sort==="manual"} onEdit={onEdit} onMove={moveTask}/>) : <p className="quiet rounded-xl border border-dashed p-6 text-center">No tasks here yet.</p>}</div></SortableContext>
  </section>;
}

export function TaskBoard() {
  const { tasks, points, moveTask } = useMockApp();
  const [sort,setSort] = useState<Sort>("manual"); const [filter,setFilter] = useState<Filter>("pending");
  const [dialog,setDialog] = useState(false); const [category,setCategory] = useState<TaskCategory>("coursework"); const [editing,setEditing] = useState<Task>();
  const sensors = useSensors(useSensor(PointerSensor,{activationConstraint:{distance:5}}),useSensor(KeyboardSensor,{coordinateGetter:sortableKeyboardCoordinates}));
  const onDragEnd = ({ active, over }:DragEndEvent) => { if(!over || active.id===over.id) return; const target=tasks.find(t=>t.id===over.id); if(target)moveTask(String(active.id),target.category,target.id); else if(String(over.id).startsWith("category:"))moveTask(String(active.id),String(over.id).slice(9) as TaskCategory); };
  const add = (c:TaskCategory) => {setCategory(c);setEditing(undefined);setDialog(true);};
  return <><div className="mb-7 flex flex-wrap items-end justify-between gap-4"><div><p className="mb-2 text-xs font-semibold uppercase tracking-[.2em] text-[#967a9b]">Your space</p><h1 className="text-3xl font-semibold tracking-tight">Task Board</h1><p className="quiet mt-2">{format(new Date(),"EEEE, MMMM d, yyyy")} · {tasks.filter(t=>t.status!=="completed").length} pending tasks</p></div><div className="flex items-center gap-3"><span className="rounded-xl border bg-white px-4 py-2 text-sm"><strong>{points}</strong> points available</span><Button onClick={()=>add("coursework")}><Plus/> Add task</Button></div></div>
    <div className="mb-5 flex flex-wrap gap-4"><label className="field w-auto!">Show<select className="field-control" value={filter} onChange={e=>setFilter(e.target.value as Filter)}><option value="pending">Pending</option><option value="completed">Completed</option><option value="all">All</option></select></label><label className="field w-auto!">Sort by<select className="field-control" value={sort} onChange={e=>setSort(e.target.value as Sort)}><option value="manual">Manual order</option><option value="due_date">Due date</option><option value="scheduled_date">Scheduled date</option><option value="reward_points">Reward points</option></select></label></div>
    <DndContext sensors={sensors} onDragEnd={onDragEnd}><div className="grid items-start gap-5 md:grid-cols-2">{categories.map(c=><TaskQuadrant key={c.id} category={c} sort={sort} filter={filter} onAdd={add} onEdit={t=>{setCategory(t.category);setEditing(t);setDialog(true);}}/>)}<RewardQuadrant/></div></DndContext>
    {dialog && <TaskDialog open={dialog} onOpenChange={setDialog} task={editing} category={category}/>}
  </>;
}
